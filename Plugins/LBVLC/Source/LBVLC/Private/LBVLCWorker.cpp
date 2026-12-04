#include "LBVLCWorker.h"

#include "HAL/Event.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/RunnableThread.h"
#include "LBVLCDiagnostics.h"
#include "LBVLCNative.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

namespace
{
	constexpr int32 MaxDimension = 4096;
	constexpr uint64 MaxSourcePixels = 4096ull * 2304;
	constexpr uint64 MaxOutputPixels = 2304ull * 1296;

	bool CheckSourceSize(FLBVLCChannel& Channel, uint32 Width, uint32 Height, bool bVisibleSize)
	{
		const FIntPoint Limits = Channel.VideoLimits.MaxSourceResolution;
		uint32 MaxWidth = FMath::Clamp(Limits.X, 1, MaxDimension);
		uint32 MaxHeight = FMath::Clamp(Limits.Y, 1, MaxDimension);
		if (!bVisibleSize)
		{
			// The VLC 3 video callback can report padded dimensions when visible size is unavailable.
			MaxWidth = Align(MaxWidth, 16u);
			MaxHeight = Align(MaxHeight, 16u);
		}
		if (Width != 0 && Height != 0 && Width <= MaxWidth && Height <= MaxHeight
			&& uint64(Width) * Height <= MaxSourcePixels)
		{
			return true;
		}
		Channel.Report(ELBVLCState::Error, ELBVLCError::UnsupportedVideo,
			FString::Printf(TEXT("Video source %u x %u exceeds the supported resolution limit (%u x %u, up to %llu pixels)."),
				Width, Height, MaxWidth, MaxHeight, MaxSourcePixels));
		return false;
	}

	struct FLBVLCVideoFormat
	{
		FLBVLCChannel& Channel;
		uint64 Generation = 0;
		uint8* Pixels = nullptr;
		uint32 Width = 0;
		uint32 Height = 0;
		uint32 Pitch = 0;
		float AspectRatio = 1.0f;
		ELBVLCDecodeMode DecodeMode = ELBVLCDecodeMode::Software;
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
		const bool bVisibleSize = Channel.VisibleWidth && Channel.VisibleHeight;
		const uint32 SourceWidth = bVisibleSize ? Channel.VisibleWidth : *Width;
		const uint32 SourceHeight = bVisibleSize ? Channel.VisibleHeight : *Height;
		if (!CheckSourceSize(Channel, SourceWidth, SourceHeight, bVisibleSize))
		{
			return 0;
		}

		const FIntPoint Limits = Channel.VideoLimits.MaxOutputResolution;
		const double WidthScale = double(FMath::Clamp(Limits.X, 1, MaxDimension)) / SourceWidth;
		const double HeightScale = double(FMath::Clamp(Limits.Y, 1, MaxDimension)) / SourceHeight;
		const double PixelScale = FMath::Sqrt(double(MaxOutputPixels) / (uint64(SourceWidth) * SourceHeight));
		const double Scale = FMath::Min(1.0, FMath::Min3(WidthScale, HeightScale, PixelScale));
		*Width = FMath::Max(1, FMath::FloorToInt(SourceWidth * Scale));
		*Height = FMath::Max(1, FMath::FloorToInt(SourceHeight * Scale));

		// DXVA2 解码表面进入 vmem 前的 FourCC 是 DXA9（8 位）或 DXA0（10 位）。
		const ELBVLCDecodeMode DecodeMode = FMemory::Memcmp(Chroma, "DXA9", 4) == 0
			|| FMemory::Memcmp(Chroma, "DXA0", 4) == 0
			? ELBVLCDecodeMode::HardwareDXVA2 : ELBVLCDecodeMode::Software;
		FMemory::Memcpy(Chroma, "RGBA", 4);
		*Pitch = Align(*Width * 4u, 32u);
		*Lines = Align(*Height, 32u);
		auto* Format = new FLBVLCVideoFormat{Channel, Channel.SetFormat(DecodeMode)};
		Format->Width = *Width;
		Format->Height = *Height;
		Format->Pitch = *Pitch;
		Format->AspectRatio = float(SourceWidth) / SourceHeight * Channel.PixelAspectRatio;
		Format->DecodeMode = DecodeMode;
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
		Format.Channel.Publish(Format.Generation, Format.Pixels, Format.Width, Format.Height, Format.Pitch,
			Format.AspectRatio, Format.DecodeMode);
	}

	constexpr libvlc_event_e PlayerEvents[] = {
		libvlc_MediaPlayerPlaying, libvlc_MediaPlayerPaused, libvlc_MediaPlayerBuffering,
		libvlc_MediaPlayerEndReached, libvlc_MediaPlayerEncounteredError
	};

	class FLBVLCSession
	{
	public:
		FLBVLCSession(FLBVLCNative& InNative, FLBVLCChannel& InChannel, bool bInNetwork)
			: Native(InNative), Channel(InChannel), bNetwork(bInNetwork)
		{
			++LBVLCDiagnostics::Sessions;
		}

		~FLBVLCSession()
		{
			if (Player)
			{
				for (int32 Index = 0; Index < AttachedEvents; ++Index)
				{
					Native.libvlc_event_detach(Events, PlayerEvents[Index], OnVLCEvent, this);
				}
				if (bPlayRequested)
				{
					Native.libvlc_media_player_stop(Player);
				}
				Native.libvlc_media_player_release(Player);
			}
			--LBVLCDiagnostics::Sessions;
		}

		bool Start(libvlc_instance_t* Instance, const FString& Source, const FLBVLCStreamOptions& Options,
			bool bMuted, bool bTryHardware)
		{
			TRACE_CPUPROFILER_EVENT_SCOPE(LBVLC_Open);

			FString NativePath = Source;
			// LibVLC 3.0.20 的 Windows 路径转换要求原生分隔符。
			if (!bNetwork)
			{
				FPaths::MakePlatformFilename(NativePath);
			}
			libvlc_media_t* Media = bNetwork
				? Native.libvlc_media_new_location(Instance, TCHAR_TO_UTF8(*Source))
				: Native.libvlc_media_new_path(Instance, TCHAR_TO_UTF8(*NativePath));
			if (Media)
			{
				if (bMuted)
				{
					// 跳过首次自动选轨，取消静音时仍可手动启用音轨。
					Native.libvlc_media_add_option(Media, ":audio-language=none");
				}
				if (bTryHardware)
				{
					// LibVLC 3 的 vmem 在 player 上关闭硬解，这个输入选项只覆盖当前媒体。
					Native.libvlc_media_add_option(Media, ":avcodec-hw=dxva2");
				}
				if (bNetwork)
				{
					ConfigureStream(Media, Source, Options);
				}
				else
				{
					ReadVideoGeometry(Media);
					if (Channel.VisibleWidth && Channel.VisibleHeight)
					{
						CheckSourceSize(Channel, Channel.VisibleWidth, Channel.VisibleHeight, true);
					}
				}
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
				if (!Events || Native.libvlc_event_attach(Events, Event, OnVLCEvent, this) != 0)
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
			// 打开媒体期间可能收到新的静音请求。读到最新控制状态之前保持静音。
			Native.libvlc_audio_set_mute(Player, true);
			bRestoreAudioTrack = bMuted;
			bPlayRequested = true;
			return Native.libvlc_media_player_play(Player) == 0 || Fail();
		}

		bool Pause(bool bPause)
		{
			if (!Native.libvlc_media_player_can_pause(Player))
			{
				return false;
			}
			Native.libvlc_media_player_set_pause(Player, bPause ? 1 : 0);
			return true;
		}

		void SetControls(float Volume, bool bMuted, float Rate)
		{
			if (bMuted)
			{
				Native.libvlc_audio_set_mute(Player, true);
				bRestoreAudioTrack = true;
			}
			Native.libvlc_audio_set_volume(Player, FMath::RoundToInt(Volume * 100.0f));
			if (!bMuted)
			{
				Native.libvlc_audio_set_mute(Player, false);
			}
			bAudioMuted = bMuted;
			if (!bNetwork)
			{
				Native.libvlc_media_player_set_rate(Player, Rate);
			}
		}

		void UpdateAudioTrack()
		{
			if (!bAudioMuted && !bRestoreAudioTrack)
			{
				return;
			}

			const int32 CurrentTrack = Native.libvlc_audio_get_track(Player);
			if (bAudioMuted)
			{
				if (CurrentTrack >= 0)
				{
					LastAudioTrack = CurrentTrack;
					Native.libvlc_audio_set_track(Player, INDEX_NONE);
				}
				return;
			}
			if (CurrentTrack >= 0)
			{
				bRestoreAudioTrack = false;
				return;
			}

			auto* Tracks = Native.libvlc_audio_get_track_description(Player);
			int32 TrackId = INDEX_NONE;
			for (const auto* Track = Tracks; Track; Track = Track->p_next)
			{
				if (Track->i_id >= 0 && (TrackId == INDEX_NONE || Track->i_id == LastAudioTrack))
				{
					TrackId = Track->i_id;
				}
			}
			Native.libvlc_track_description_list_release(Tracks);
			if (TrackId != INDEX_NONE)
			{
				bRestoreAudioTrack = Native.libvlc_audio_set_track(Player, TrackId) != 0;
			}
		}

		void Seek(int64 TimeMs)
		{
			if (Native.libvlc_media_player_is_seekable(Player))
			{
				Native.libvlc_media_player_set_time(Player, TimeMs);
			}
		}

		void UpdateTimeline()
		{
			const int64 DurationMs = Native.libvlc_media_player_get_length(Player);
			// AVIO can report byte seeking on a live RTMP connection without a media timeline.
			const bool bSeekable = (!bNetwork || DurationMs > 0) && Native.libvlc_media_player_is_seekable(Player) != 0;
			Channel.SetTimeline(Native.libvlc_media_player_get_time(Player), DurationMs, bSeekable,
				Native.libvlc_media_player_can_pause(Player) != 0);
#if WITH_DEV_AUTOMATION_TESTS
			if (bReadAudioDiagnostics)
			{
				Channel.SetAudioDiagnostics(Native.libvlc_audio_get_track(Player), Native.libvlc_audio_get_volume(Player),
					Native.libvlc_audio_get_mute(Player));
			}
#endif
		}

	private:
		static void OnVLCEvent(const libvlc_event_t* Event, void* Opaque)
		{
			const auto& Session = *static_cast<FLBVLCSession*>(Opaque);
			auto& Channel = Session.Channel;
			switch (Event->type)
			{
			case libvlc_MediaPlayerPlaying:
				Channel.Report(ELBVLCState::Playing);
				break;
			case libvlc_MediaPlayerPaused:
				Channel.Report(ELBVLCState::Paused);
				break;
			case libvlc_MediaPlayerBuffering:
				if (Session.bNetwork)
				{
					Channel.SetBuffering(Event->u.media_player_buffering.new_cache);
				}
				break;
			case libvlc_MediaPlayerEndReached:
				if (Session.bNetwork)
				{
					Channel.Report(ELBVLCState::Error, ELBVLCError::StreamInterrupted, TEXT("网络流已断开。"));
				}
				else if (Channel.HasPresentedFrame())
				{
					Channel.Report(ELBVLCState::Ended);
				}
				else
				{
					Channel.Report(ELBVLCState::Error, ELBVLCError::UnsupportedVideo, TEXT("媒体没有可播放的视频帧。"));
				}
				break;
			case libvlc_MediaPlayerEncounteredError:
				Channel.Report(ELBVLCState::Error,
					Channel.HasPresentedFrame() && Session.bNetwork ? ELBVLCError::StreamInterrupted : ELBVLCError::PlaybackFailed,
					Session.bNetwork ? TEXT("LibVLC 无法播放该网络流。") : TEXT("LibVLC 无法播放该文件。"));
				break;
			}
		}

		void ConfigureStream(libvlc_media_t* Media, const FString& Source, const FLBVLCStreamOptions& Options)
		{
			const FString Cache = FString::Printf(TEXT(":network-caching=%d"), Options.NetworkCachingMs);
			Native.libvlc_media_add_option(Media, TCHAR_TO_UTF8(*Cache));
			const int32 TimeoutMs = FMath::RoundToInt(Options.TimeoutSeconds * 1000.0f);
			// Bound individual blocking network operations. The worker enforces the overall frame deadline.
			const int32 IoTimeoutMs = FMath::Min(TimeoutMs + 250, 3000);
			if (Source.StartsWith(TEXT("rtsp://")))
			{
				Native.libvlc_media_add_option(Media,
					Options.RtspTransport == ELBVLCStreamTransport::UDP ? ":no-rtsp-tcp" : ":rtsp-tcp");
				const FString Timeout = FString::Printf(TEXT(":ipv4-timeout=%d"), IoTimeoutMs);
				Native.libvlc_media_add_option(Media, TCHAR_TO_UTF8(*Timeout));
			}
			else
			{
				const FString Timeout = FString::Printf(TEXT(":avio-options={rw_timeout=%d}"), IoTimeoutMs * 1000);
				Native.libvlc_media_add_option(Media, TCHAR_TO_UTF8(*Timeout));
			}
		}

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
		int32 LastAudioTrack = INDEX_NONE;
		bool bPlayRequested = false;
		bool bAudioMuted = false;
		bool bRestoreAudioTrack = false;
		const bool bNetwork;
#if WITH_DEV_AUTOMATION_TESTS
		const bool bReadAudioDiagnostics = FParse::Param(FCommandLine::Get(), TEXT("LBVLCExerciseAudio"));
#endif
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
	// 连接失败可能发生在解码前。网络流在收到硬解格式前仍按连接策略重试。
	if (State == ELBVLCState::Error && bMayRetryWithSoftware && !HasPresentedFrame()
		&& ((Error == ELBVLCError::PlaybackFailed && (!bNetwork || bSawHardwareFormat))
			|| (Error == ELBVLCError::ConnectionTimeout && bSawHardwareFormat)))
	{
		bSoftwareRetryPending = true;
		bAccepting.Store(false);
		return;
	}

	Status.State = State;
	Status.Error = Error;
	Status.Message = MoveTemp(Message);
	if (State == ELBVLCState::Playing)
	{
		Status.BufferingPercent = 100.0f;
	}
	if (State == ELBVLCState::Ended || State == ELBVLCState::Error)
	{
		Status.bSeekable = false;
		Status.bCanPause = false;
		if (State == ELBVLCState::Ended && Status.DurationMs > 0)
		{
			Status.TimeMs = Status.DurationMs;
		}
		bAccepting.Store(false);
	}
}

void FLBVLCChannel::SetBuffering(float Percent)
{
	FScopeLock Lock(&Mutex);
	if (bAccepting.Load())
	{
		Status.BufferingPercent = FMath::Clamp(Percent, 0.0f, 100.0f);
		if (Status.State != ELBVLCState::Paused)
		{
			Status.State = Percent < 100.0f || !HasPresentedFrame()
				? ELBVLCState::Buffering : ELBVLCState::Playing;
		}
	}
}

void FLBVLCChannel::SetTimeline(int64 TimeMs, int64 DurationMs, bool bSeekable, bool bCanPause)
{
	FScopeLock Lock(&Mutex);
	if (bAccepting.Load())
	{
		if (TimeMs >= 0)
		{
			Status.TimeMs = TimeMs;
		}
		if (DurationMs > 0)
		{
			Status.DurationMs = DurationMs;
		}
		Status.bSeekable = bSeekable;
		Status.bCanPause = bCanPause;
	}
}

#if WITH_DEV_AUTOMATION_TESTS
void FLBVLCChannel::SetAudioDiagnostics(int32 Track, int32 Volume, int32 Mute)
{
	FScopeLock Lock(&Mutex);
	Status.AudioTrack = Track;
	Status.AudioVolume = Volume;
	Status.AudioMute = Mute;
}
#endif

void FLBVLCChannel::Cancel()
{
	FScopeLock Lock(&Mutex);
	bAccepting.Store(false);
	bSoftwareRetryPending = false;
	Latest = INDEX_NONE;
}

void FLBVLCChannel::AllowSoftwareRetry()
{
	FScopeLock Lock(&Mutex);
	bMayRetryWithSoftware = bAccepting.Load();
}

bool FLBVLCChannel::TakeSoftwareRetry()
{
	FScopeLock Lock(&Mutex);
	if (!bSoftwareRetryPending)
	{
		return false;
	}
	bSoftwareRetryPending = false;
	bMayRetryWithSoftware = false;
	Status = {};
	Latest = INDEX_NONE;
	bAccepting.Store(true);
	return true;
}

uint64 FLBVLCChannel::SetFormat(ELBVLCDecodeMode DecodeMode)
{
	FScopeLock Lock(&Mutex);
	Latest = INDEX_NONE;
	bSawHardwareFormat |= DecodeMode == ELBVLCDecodeMode::HardwareDXVA2;
	return ++CurrentFormat;
}

void FLBVLCChannel::Publish(uint64 Format, const uint8* Source, uint32 Width, uint32 Height, uint32 Pitch,
	float AspectRatio, ELBVLCDecodeMode DecodeMode)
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
	Slot->DecodeMode = DecodeMode;
	Slot->Resize(Pitch * Height);
	FMemory::Memcpy(Slot->Pixels.GetData(), Source, Slot->Pixels.Num());

	FScopeLock Lock(&Mutex);
	if (bAccepting.Load() && Format == CurrentFormat)
	{
		Latest = SlotIndex;
		LastFrameTime.Store(FPlatformTime::Seconds());
		if (Status.State == ELBVLCState::Buffering && Status.BufferingPercent >= 100.0f)
		{
			Status.State = ELBVLCState::Playing;
		}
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

uint64 FLBVLCWorker::Open(const FString& Source, bool bNetwork, const FLBVLCStreamOptions& Options,
	float Volume, bool bMuted, float Rate, bool bPreferHardware, TSharedPtr<FLBVLCChannel, ESPMode::ThreadSafe> Channel)
{
	FScopeLock Lock(&Mutex);
	if (Desired.bExit)
	{
		return 0;
	}
	Desired.Source = Source;
	Desired.bNetwork = bNetwork;
	Desired.StreamOptions = Options;
	Desired.Volume = Volume;
	Desired.bMuted = bMuted;
	Desired.bPreferHardware = bPreferHardware;
	Desired.Rate = Rate;
	Desired.Channel = MoveTemp(Channel);
	Desired.bPaused = false;
	Desired.SeekRevision = 0;
	Wake->Trigger();
	return ++Desired.Revision;
}

uint64 FLBVLCWorker::Close()
{
	FScopeLock Lock(&Mutex);
	Desired.Channel.Reset();
	Desired.Source.Reset();
	Wake->Trigger();
	return ++Desired.Revision;
}

void FLBVLCWorker::Pause(bool bPaused)
{
	FScopeLock Lock(&Mutex);
	Desired.bPaused = bPaused;
	Wake->Trigger();
}

void FLBVLCWorker::SetControls(float Volume, bool bMuted, float Rate)
{
	FScopeLock Lock(&Mutex);
	Desired.Volume = Volume;
	Desired.bMuted = bMuted;
	Desired.Rate = Rate;
	Wake->Trigger();
}

void FLBVLCWorker::Seek(int64 TimeMs)
{
	FScopeLock Lock(&Mutex);
	Desired.SeekTimeMs = TimeMs;
	++Desired.SeekRevision;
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
	Desired.Source.Reset();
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
		bool bAppliedControls = false;
		float AppliedVolume = 1.0f;
		bool bAppliedMute = false;
		float AppliedRate = 1.0f;
		uint64 AppliedSeek = 0;
		double LastResumeTime = 0.0;
		const auto StartSession = [&](const FRequest& Request, bool bTryHardware)
		{
			bAppliedControls = false;
			FString Error;
			if (libvlc_instance_t* Instance = Native.GetInstance(Error))
			{
				bTryHardware = bTryHardware && Native.CanTryDXVA2();
				if (bTryHardware)
				{
					ActiveChannel->AllowSoftwareRetry();
				}
				Session = MakeUnique<FLBVLCSession>(Native, *ActiveChannel, Request.bNetwork);
				LastResumeTime = FPlatformTime::Seconds();
				if (!Session->Start(Instance, Request.Source, Request.StreamOptions, Request.bMuted, bTryHardware))
				{
					Session.Reset();
				}
			}
			else
			{
				ActiveChannel->Report(ELBVLCState::Error, ELBVLCError::RuntimeUnavailable, MoveTemp(Error));
			}
		};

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
				ActiveChannel = Next.Channel;
				bPaused = false;
				AppliedSeek = 0;

				if (ActiveChannel && ActiveChannel->AcceptsFrames())
				{
					if (!Next.bNetwork && !FPlatformFileManager::Get().GetPlatformFile().FileExists(*Next.Source))
					{
						ActiveChannel->Report(ELBVLCState::Error, ELBVLCError::InvalidPath,
							FString::Printf(TEXT("找不到本地视频文件：%s"), *Next.Source));
					}
					else
					{
						StartSession(Next, Next.bPreferHardware);
					}
				}
				AppliedRevision.Store(Next.Revision);
				if (Session)
				{
					continue;
				}
			}

			if (Session)
			{
				if (!ActiveChannel->AcceptsFrames())
				{
					Session.Reset();
				}
				else
				{
					const double Now = FPlatformTime::Seconds();
					const double LastFrame = ActiveChannel->GetLastFrameTime();
					if (!bAppliedControls || AppliedVolume != Next.Volume || bAppliedMute != Next.bMuted
						|| AppliedRate != Next.Rate)
					{
						Session->SetControls(Next.Volume, Next.bMuted, Next.Rate);
						bAppliedControls = true;
						AppliedVolume = Next.Volume;
						bAppliedMute = Next.bMuted;
						AppliedRate = Next.Rate;
					}
					Session->UpdateAudioTrack();
					if (LastFrame > 0.0)
					{
						if (AppliedSeek != Next.SeekRevision)
						{
							Session->Seek(Next.SeekTimeMs);
							AppliedSeek = Next.SeekRevision;
							LastResumeTime = Now;
						}
						if (bPaused != Next.bPaused && Session->Pause(Next.bPaused))
						{
							bPaused = Next.bPaused;
							LastResumeTime = Now;
						}
						Session->UpdateTimeline();
					}

					const double Timeout = Next.bNetwork ? Next.StreamOptions.TimeoutSeconds : 10.0;
					if (!bPaused && (Next.bNetwork || LastFrame == 0.0)
						&& Now - FMath::Max(LastResumeTime, LastFrame) >= Timeout)
					{
						ActiveChannel->Report(ELBVLCState::Error,
							Next.bNetwork ? ELBVLCError::ConnectionTimeout : ELBVLCError::PlaybackFailed,
							LastFrame > 0.0 ? TEXT("等待下一帧超时。") : TEXT("等待首帧超时。"));
						Session.Reset();
					}
				}
			}
			if (!Session && ActiveChannel && ActiveChannel->TakeSoftwareRetry())
			{
				StartSession(Next, false);
				if (Session)
				{
					continue;
				}
			}
			Wake->Wait(Session ? 50u : MAX_uint32);
		}
	}
	bExited.Store(true);
	return 0;
}
