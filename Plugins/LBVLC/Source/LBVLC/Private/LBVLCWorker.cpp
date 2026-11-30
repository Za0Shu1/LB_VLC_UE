#include "LBVLCWorker.h"

#include "HAL/Event.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/RunnableThread.h"
#include "LBVLCDiagnostics.h"
#include "LBVLCNative.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

namespace
{
	constexpr uint32 MaxDimension = 4096;
	constexpr uint64 MaxPixels = 2304ull * 1296;

	struct FLBVLCVideoFormat
	{
		FLBVLCChannel& Channel;
		uint64 Generation = 0;
		uint8* Pixels = nullptr;
		uint32 Width = 0;
		uint32 Height = 0;
		uint32 Pitch = 0;
		float AspectRatio = 1.0f;
		SIZE_T Bytes = 0;

		~FLBVLCVideoFormat()
		{
			FMemory::Free(Pixels);
			--LBVLCDiagnostics::DecodeBuffers;
			LBVLCDiagnostics::CpuFrameBytes -= int64(Bytes);
		}
	};

	unsigned SetupVideo(void** Opaque, char* Chroma, unsigned* Width, unsigned* Height,
		unsigned* Pitch, unsigned* Lines)
	{
		FLBVLCChannel& Channel = *static_cast<FLBVLCChannel*>(*Opaque);
		if (!Channel.AcceptsFrames())
		{
			return 0;
		}
		if (Channel.VisibleWidth && Channel.VisibleHeight)
		{
			*Width = Channel.VisibleWidth;
			*Height = Channel.VisibleHeight;
		}
		if (*Width == 0 || *Height == 0 || *Width > MaxDimension || *Height > MaxDimension
			|| uint64(*Width) * *Height > MaxPixels)
		{
			Channel.Report(ELBVLCState::Error, ELBVLCError::UnsupportedVideo, TEXT("视频尺寸超出 LBVLC 的首版限制。"));
			return 0;
		}

		FMemory::Memcpy(Chroma, "RGBA", 4);
		*Pitch = Align(*Width * 4u, 32u);
		*Lines = Align(*Height, 32u);
		auto* Format = new FLBVLCVideoFormat{Channel, Channel.SetFormat()};
		Format->Width = *Width;
		Format->Height = *Height;
		Format->Pitch = *Pitch;
		Format->AspectRatio = float(*Width) / *Height * Channel.PixelAspectRatio;
		Format->Bytes = SIZE_T(*Pitch) * *Lines;
		Format->Pixels = static_cast<uint8*>(FMemory::Malloc(Format->Bytes, 32));
		FMemory::Memzero(Format->Pixels, Format->Bytes);
		++LBVLCDiagnostics::DecodeBuffers;
		LBVLCDiagnostics::CpuFrameBytes += int64(Format->Bytes);
		*Opaque = Format;
		return 1;
	}

	void CleanupVideo(void* Opaque)
	{
		delete static_cast<FLBVLCVideoFormat*>(Opaque);
	}

	void* LockVideo(void* Opaque, void** Planes)
	{
		auto* Format = static_cast<FLBVLCVideoFormat*>(Opaque);
		Planes[0] = Format->Pixels;
		return Format;
	}

	void DisplayVideo(void* Opaque, void* Picture)
	{
		auto& Format = *static_cast<FLBVLCVideoFormat*>(Opaque);
		Format.Channel.Publish(Format.Generation, Format.Pixels, Format.Width, Format.Height, Format.Pitch, Format.AspectRatio);
	}

	constexpr libvlc_event_e PlayerEvents[] = {
		libvlc_MediaPlayerPlaying, libvlc_MediaPlayerPaused,
		libvlc_MediaPlayerEndReached, libvlc_MediaPlayerEncounteredError
	};

	void OnVLCEvent(const libvlc_event_t* Event, void* Opaque)
	{
		auto& Channel = *static_cast<FLBVLCChannel*>(Opaque);
		switch (Event->type)
		{
		case libvlc_MediaPlayerPlaying:
			Channel.Report(ELBVLCState::Playing);
			break;
		case libvlc_MediaPlayerPaused:
			Channel.Report(ELBVLCState::Paused);
			break;
		case libvlc_MediaPlayerEndReached:
			if (Channel.HasPresentedFrame())
			{
				Channel.Report(ELBVLCState::Ended);
			}
			else
			{
				Channel.Report(ELBVLCState::Error, ELBVLCError::UnsupportedVideo, TEXT("媒体没有可播放的视频帧。"));
			}
			break;
		case libvlc_MediaPlayerEncounteredError:
			Channel.Report(ELBVLCState::Error, ELBVLCError::PlaybackFailed, TEXT("LibVLC 无法播放该文件。"));
			break;
		}
	}

	class FLBVLCSession
	{
	public:
		FLBVLCSession(FLBVLCNative& InNative, FLBVLCChannel& InChannel)
			: Native(InNative), Channel(InChannel)
		{
			++LBVLCDiagnostics::Sessions;
		}

		~FLBVLCSession()
		{
			if (Player)
			{
				for (int32 Index = 0; Index < AttachedEvents; ++Index)
				{
					Native.libvlc_event_detach(Events, PlayerEvents[Index], OnVLCEvent, &Channel);
				}
				if (bPlayRequested)
				{
					Native.libvlc_media_player_stop(Player);
				}
				Native.libvlc_media_player_release(Player);
			}
			--LBVLCDiagnostics::Sessions;
		}

		bool Start(libvlc_instance_t* Instance, const FString& Path)
		{
			TRACE_CPUPROFILER_EVENT_SCOPE(LBVLC_Open);

			FString NativePath = Path;
			// LibVLC 3.0.20 的 Windows 路径转换要求原生分隔符。
			FPaths::MakePlatformFilename(NativePath);
			libvlc_media_t* Media = Native.libvlc_media_new_path(Instance, TCHAR_TO_UTF8(*NativePath));
			if (Media)
			{
				ReadVideoGeometry(Media);
				if (Channel.AcceptsFrames())
				{
					Player = Native.libvlc_media_player_new_from_media(Media);
				}
				Native.libvlc_media_release(Media);
			}
			if (!Player)
			{
				return Fail();
			}

			Events = Native.libvlc_media_player_event_manager(Player);
			for (libvlc_event_e Event : PlayerEvents)
			{
				if (!Events || Native.libvlc_event_attach(Events, Event, OnVLCEvent, &Channel) != 0)
				{
					return Fail();
				}
				++AttachedEvents;
			}
			Native.libvlc_video_set_callbacks(Player, LockVideo, nullptr, DisplayVideo, &Channel);
			Native.libvlc_video_set_format_callbacks(Player, SetupVideo, CleanupVideo);

			if (!Channel.AcceptsFrames())
			{
				return false;
			}
			bPlayRequested = true;
			return Native.libvlc_media_player_play(Player) == 0 || Fail();
		}

		void Pause(bool bPause)
		{
			Native.libvlc_media_player_set_pause(Player, bPause ? 1 : 0);
		}

	private:
		void ReadVideoGeometry(libvlc_media_t* Media)
		{
			if (Native.libvlc_media_parse_with_options(Media, libvlc_media_parse_local, 1500) != 0)
			{
				return;
			}
			const double Deadline = FPlatformTime::Seconds() + 1.6;
			auto Status = Native.libvlc_media_get_parsed_status(Media);
			while (Status == 0 && Channel.AcceptsFrames() && FPlatformTime::Seconds() < Deadline)
			{
				FPlatformProcess::Sleep(0.005f);
				Status = Native.libvlc_media_get_parsed_status(Media);
			}
			if (Status == 0)
			{
				Native.libvlc_media_parse_stop(Media);
			}
			if (Status != libvlc_media_parsed_status_done)
			{
				return;
			}

			libvlc_media_track_t** Tracks = nullptr;
			const unsigned Count = Native.libvlc_media_tracks_get(Media, &Tracks);
			for (unsigned Index = 0; Index < Count; ++Index)
			{
				const libvlc_media_track_t* Track = Tracks[Index];
				if (!Track || Track->i_type != libvlc_track_video || !Track->video)
				{
					continue;
				}
				const libvlc_video_track_t& Video = *Track->video;
				const bool bRotated = Video.i_orientation >= libvlc_video_orient_left_top;
				Channel.VisibleWidth = bRotated ? Video.i_height : Video.i_width;
				Channel.VisibleHeight = bRotated ? Video.i_width : Video.i_height;
				if (Video.i_sar_num && Video.i_sar_den)
				{
					const float Ratio = float(Video.i_sar_num) / Video.i_sar_den;
					Channel.PixelAspectRatio = bRotated ? 1.0f / Ratio : Ratio;
				}
				break;
			}
			if (Tracks)
			{
				Native.libvlc_media_tracks_release(Tracks, Count);
			}
		}

		bool Fail()
		{
			Channel.Report(ELBVLCState::Error, ELBVLCError::PlaybackFailed, TEXT("LibVLC 无法创建或启动播放器。"));
			return false;
		}

		FLBVLCNative& Native;
		FLBVLCChannel& Channel;
		libvlc_media_player_t* Player = nullptr;
		libvlc_event_manager_t* Events = nullptr;
		int32 AttachedEvents = 0;
		bool bPlayRequested = false;
	};
}

FLBVLCFrame::FLBVLCFrame()
{
	++LBVLCDiagnostics::FrameSlots;
}

FLBVLCFrame::~FLBVLCFrame()
{
	LBVLCDiagnostics::CpuFrameBytes -= int64(Pixels.GetAllocatedSize());
	--LBVLCDiagnostics::FrameSlots;
}

void FLBVLCFrame::Resize(int32 NumBytes)
{
	const int64 Before = Pixels.GetAllocatedSize();
	Pixels.SetNumUninitialized(NumBytes, false);
	LBVLCDiagnostics::CpuFrameBytes += int64(Pixels.GetAllocatedSize()) - Before;
}

FLBVLCStatus FLBVLCChannel::ReadStatus()
{
	FScopeLock Lock(&Mutex);
	return Status;
}

void FLBVLCChannel::Report(ELBVLCState State, ELBVLCError Error, FString Message)
{
	FScopeLock Lock(&Mutex);
	if (!bAccepting.Load() || Status.State == ELBVLCState::Ended || Status.State == ELBVLCState::Error)
	{
		return;
	}

	Status = {State, Error, MoveTemp(Message)};
	if (State == ELBVLCState::Ended || State == ELBVLCState::Error)
	{
		bAccepting.Store(false);
	}
}

void FLBVLCChannel::Cancel()
{
	FScopeLock Lock(&Mutex);
	bAccepting.Store(false);
	Latest = INDEX_NONE;
}

uint64 FLBVLCChannel::SetFormat()
{
	FScopeLock Lock(&Mutex);
	Latest = INDEX_NONE;
	return ++CurrentFormat;
}

void FLBVLCChannel::Publish(uint64 Format, const uint8* Source, uint32 Width, uint32 Height, uint32 Pitch, float AspectRatio)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(LBVLC_PublishFrame);
	if (!AcceptsFrames())
	{
		return;
	}
	++LBVLCDiagnostics::PresentedFrames;

	TSharedPtr<FLBVLCFrame, ESPMode::ThreadSafe> Slot;
	int32 SlotIndex = INDEX_NONE;
	{
		FScopeLock Lock(&Mutex);
		if (Format != CurrentFormat)
		{
			return;
		}

		for (int32 Index = 0; Index < UE_ARRAY_COUNT(Frames); ++Index)
		{
			auto& Candidate = Frames[Index];
			if (!Candidate || Candidate.IsUnique())
			{
				if (!Candidate)
				{
					Candidate = MakeShared<FLBVLCFrame, ESPMode::ThreadSafe>();
				}
				Slot = Candidate;
				SlotIndex = Index;
				if (Latest == Index)
				{
					Latest = INDEX_NONE;
				}
				break;
			}
		}
	}

	if (!Slot)
	{
		return;
	}
	Slot->Width = Width;
	Slot->Height = Height;
	Slot->Pitch = Pitch;
	Slot->AspectRatio = AspectRatio;
	Slot->Resize(Pitch * Height);
	FMemory::Memcpy(Slot->Pixels.GetData(), Source, Slot->Pixels.Num());

	FScopeLock Lock(&Mutex);
	if (bAccepting.Load() && Format == CurrentFormat)
	{
		Latest = SlotIndex;
		bPresented.Store(true);
	}
}

TSharedPtr<FLBVLCFrame, ESPMode::ThreadSafe> FLBVLCChannel::TakeFrame()
{
	FScopeLock Lock(&Mutex);
	if (Latest == INDEX_NONE)
	{
		return nullptr;
	}
	const auto Result = Frames[Latest];
	Latest = INDEX_NONE;
	return Result;
}

FLBVLCWorker::FLBVLCWorker(FLBVLCNative& InNative)
	: Native(InNative), Wake(FPlatformProcess::GetSynchEventFromPool(false))
{
}

FLBVLCWorker::~FLBVLCWorker()
{
	check(!Thread);
	FPlatformProcess::ReturnSynchEventToPool(Wake);
}

bool FLBVLCWorker::Start()
{
	Thread = FRunnableThread::Create(this, TEXT("LBVLC Control"));
	return Thread != nullptr;
}

uint64 FLBVLCWorker::Open(FString Path, TSharedPtr<FLBVLCChannel, ESPMode::ThreadSafe> Channel)
{
	FScopeLock Lock(&Mutex);
	if (Desired.bExit)
	{
		return 0;
	}
	Desired.Path = MoveTemp(Path);
	Desired.Channel = MoveTemp(Channel);
	Desired.bPaused = false;
	Wake->Trigger();
	return ++Desired.Revision;
}

uint64 FLBVLCWorker::Close()
{
	FScopeLock Lock(&Mutex);
	Desired.Channel.Reset();
	Desired.Path.Reset();
	Wake->Trigger();
	return ++Desired.Revision;
}

void FLBVLCWorker::Pause(bool bPaused)
{
	FScopeLock Lock(&Mutex);
	Desired.bPaused = bPaused;
	Wake->Trigger();
}

void FLBVLCWorker::RequestExit()
{
	FScopeLock Lock(&Mutex);
	if (Desired.Channel)
	{
		Desired.Channel->Cancel();
	}
	Desired.Channel.Reset();
	Desired.Path.Reset();
	Desired.bExit = true;
	Wake->Trigger();
}

void FLBVLCWorker::Join()
{
	if (Thread)
	{
		Thread->WaitForCompletion();
		delete Thread;
		Thread = nullptr;
	}
}

uint32 FLBVLCWorker::Run()
{
	{
		TSharedPtr<FLBVLCChannel, ESPMode::ThreadSafe> ActiveChannel;
		TUniquePtr<FLBVLCSession> Session;
		bool bPaused = false;
		double FirstFrameDeadline = 0.0;

		while (true)
		{
			FRequest Next;
			{
				FScopeLock Lock(&Mutex);
				Next = Desired;
			}
			if (Next.bExit)
			{
				break;
			}

			if (Next.Revision != AppliedRevision.Load())
			{
				Session.Reset();
				ActiveChannel = MoveTemp(Next.Channel);
				bPaused = false;

				if (ActiveChannel && ActiveChannel->AcceptsFrames())
				{
					FString Error;
					if (!FPlatformFileManager::Get().GetPlatformFile().FileExists(*Next.Path))
					{
						ActiveChannel->Report(ELBVLCState::Error, ELBVLCError::InvalidPath,
							FString::Printf(TEXT("找不到本地视频文件：%s"), *Next.Path));
					}
					else if (libvlc_instance_t* Instance = Native.GetInstance(Error))
					{
						Session = MakeUnique<FLBVLCSession>(Native, *ActiveChannel);
						if (!Session->Start(Instance, Next.Path))
						{
							Session.Reset();
						}
						FirstFrameDeadline = FPlatformTime::Seconds() + 10.0;
					}
					else
					{
						ActiveChannel->Report(ELBVLCState::Error, ELBVLCError::RuntimeUnavailable, MoveTemp(Error));
					}
				}
				AppliedRevision.Store(Next.Revision);
			}

			if (Session)
			{
				if (!ActiveChannel->AcceptsFrames())
				{
					Session.Reset();
				}
				else if (bPaused != Next.bPaused)
				{
					bPaused = Next.bPaused;
					Session->Pause(bPaused);
					FirstFrameDeadline = FPlatformTime::Seconds() + 10.0;
				}
				else if (!bPaused && !ActiveChannel->HasPresentedFrame() && FPlatformTime::Seconds() >= FirstFrameDeadline)
				{
					ActiveChannel->Report(ELBVLCState::Error, ELBVLCError::PlaybackFailed, TEXT("等待首帧超时。"));
				}
			}
			Wake->Wait(Session ? 50u : MAX_uint32);
		}
	}
	bExited.Store(true);
	return 0;
}
