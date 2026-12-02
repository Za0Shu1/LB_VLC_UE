#include "LBVLCPlayer.h"

#include "Algo/Find.h"
#include "Containers/Ticker.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "LBVLC.h"
#include "LBVLCDiagnostics.h"
#include "LBVLCWorker.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "RenderingThread.h"
#include "RHI.h"

struct FLBVLCUpload
{
	explicit FLBVLCUpload(const TSharedPtr<FLBVLCFrame, ESPMode::ThreadSafe>& InFrame)
		: Frame(InFrame), Region(0, 0, 0, 0, Frame->Width, Frame->Height)
	{
		++LBVLCDiagnostics::Uploads;
	}

	~FLBVLCUpload() { --LBVLCDiagnostics::Uploads; }

	TSharedPtr<FLBVLCFrame, ESPMode::ThreadSafe> Frame;
	FUpdateTextureRegion2D Region;
};

ULBVLCPlayer* ULBVLCPlayer::CreatePlayer(UObject* Owner)
{
	check(IsInGameThread());
	auto* Player = NewObject<ULBVLCPlayer>(Owner ? Owner : GetTransientPackage());
	if (UWorld* World = Owner ? Owner->GetWorld() : nullptr)
	{
		Player->PlaybackWorld = World;
		Player->WorldCleanupHandle = FWorldDelegates::OnWorldCleanup.AddUObject(Player, &ULBVLCPlayer::HandleWorldCleanup);
	}
	return Player;
}

void ULBVLCPlayer::OpenFile(const FString& FilePath)
{
	if (bMonitorManaged)
	{
		return;
	}
	const bool bValid = !FilePath.IsEmpty() && !FilePath.Contains(TEXT("://"));
	OpenSource(bValid ? FPaths::ConvertRelativePathToFull(FPaths::ProjectDir(), FilePath) : FString(),
		false, {}, bValid ? ELBVLCError::None : ELBVLCError::InvalidPath);
}

void ULBVLCPlayer::OpenStream(const FString& Url, const FLBVLCStreamOptions& Options)
{
	if (!bMonitorManaged)
	{
		OpenStreamInternal(Url, Options);
	}
}

bool ULBVLCPlayer::NormalizeStreamUrl(const FString& Url, FString& Address)
{
	Address = Url.TrimStartAndEnd();
	const int32 Separator = Address.Find(TEXT("://"));
	const FString Protocol = Separator > 0 ? Address.Left(Separator).ToLower() : FString();
	bool bValid = Protocol == TEXT("rtsp") || Protocol == TEXT("rtmp");
	if (bValid)
	{
		const int32 AuthorityStart = Separator + 3;
		int32 AuthorityEnd = AuthorityStart;
		while (AuthorityEnd < Address.Len() && Address[AuthorityEnd] != '/'
			&& Address[AuthorityEnd] != '?' && Address[AuthorityEnd] != '#')
		{
			++AuthorityEnd;
		}
		bValid = AuthorityEnd > AuthorityStart && Address[AuthorityEnd - 1] != '@';
		for (TCHAR Char : Address)
		{
			if (FChar::IsWhitespace(Char) || Char < 32 || Char == 127 || Char == '\\')
			{
				bValid = false;
				break;
			}
		}
		Address = Protocol + Address.Mid(Separator);
	}
	return bValid;
}

void ULBVLCPlayer::OpenStreamInternal(const FString& Url, const FLBVLCStreamOptions& Options)
{
	FString Address;
	const bool bValid = NormalizeStreamUrl(Url, Address);
	OpenSource(MoveTemp(Address), true, Options, bValid ? ELBVLCError::None : ELBVLCError::InvalidStreamUrl);
}

bool ULBVLCPlayer::AdoptReadyStream(ULBVLCPlayer& Candidate, bool bAutoReconnect)
{
	if (bWorldClosed || !Candidate.VideoTexture || !Candidate.Channel || !Candidate.Channel->AcceptsFrames())
	{
		return false;
	}
	const uint64 CurrentRequest = ++Request;
	if (Channel)
	{
		Channel->Cancel();
	}
	if (Worker)
	{
		Worker->RequestExit();
	}
	Worker = MoveTemp(Candidate.Worker);
	Channel = MoveTemp(Candidate.Channel);
	Source = MoveTemp(Candidate.Source);
	StreamOptions = Candidate.StreamOptions;
	StreamOptions.bAutoReconnect = bAutoReconnect;
	VideoLimits = Candidate.VideoLimits;
	bPreferHardwareDecoding = Candidate.bPreferHardwareDecoding;
	bNetworkSource = true;
	StopRevision = 0;
	RetryAt = 0.0;
	Retries = 0;
	LastError = ELBVLCError::None;
	ResetTimeline();
	DecodeMode = Candidate.DecodeMode;
	VideoAspectRatio = Candidate.VideoAspectRatio;
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(UploadsInFlight); ++Index)
	{
		UploadsInFlight[Index] = MoveTemp(Candidate.UploadsInFlight[Index]);
	}
	UTexture2D* Texture = Candidate.VideoTexture.Get();
	Candidate.VideoTexture = nullptr;
	ApplyControls();
	EnsureTicking();
	SetTexture(Texture);
	if (CurrentRequest == Request)
	{
		UpdateState(Candidate.State);
	}
	return true;
}

void ULBVLCPlayer::SetVideoLimits(const FLBVLCVideoLimits& Limits)
{
	check(IsInGameThread());
	VideoLimits = Limits;
}

void ULBVLCPlayer::SetPreferHardwareDecoding(bool bPreferHardware)
{
	check(IsInGameThread());
	bPreferHardwareDecoding = bPreferHardware;
}

bool ULBVLCPlayer::Replay()
{
	check(IsInGameThread());
	if (bMonitorManaged || !CanReplay())
	{
		return false;
	}
	OpenFile(Source);
	return true;
}

void ULBVLCPlayer::OpenSource(FString NewSource, bool bNetwork, const FLBVLCStreamOptions& Options,
	ELBVLCError ValidationError)
{
	check(IsInGameThread());
	if (bWorldClosed)
	{
		return;
	}
	++Request;
	if (Channel)
	{
		Channel->Cancel();
	}
	StopRevision = 0;
	RetryAt = 0.0;
	Retries = 0;
	bNetworkSource = bNetwork;
	Source = MoveTemp(NewSource);
	StreamOptions = Options;
	StreamOptions.TimeoutSeconds = FMath::IsFinite(Options.TimeoutSeconds)
		? FMath::Clamp(Options.TimeoutSeconds, 1.0f, 120.0f) : 10.0f;
	StreamOptions.NetworkCachingMs = FMath::Clamp(Options.NetworkCachingMs, 0, 10000);
	StreamOptions.ReconnectDelaySeconds = FMath::IsFinite(Options.ReconnectDelaySeconds)
		? FMath::Clamp(Options.ReconnectDelaySeconds, 0.1f, 60.0f) : 2.0f;
	StreamOptions.MaxReconnectAttempts = FMath::Max(0, Options.MaxReconnectAttempts);
	StartAttempt(ValidationError);
}

void ULBVLCPlayer::StartAttempt(ELBVLCError ValidationError)
{
	const uint64 CurrentRequest = Request;
	AttemptStartedAt = FPlatformTime::Seconds();
	if (Retries == 0)
	{
		// Stream URLs may contain credentials in the authority, path or query.
		const FString Media = !bNetworkSource ? FPaths::GetCleanFilename(Source)
			: Source.StartsWith(TEXT("rtsp://")) ? TEXT("RTSP")
			: Source.StartsWith(TEXT("rtmp://")) ? TEXT("RTMP") : TEXT("network stream");
		UE_LOG(LogLBVlc, Log, TEXT("[%s #%llu] Opening media: %s."), *GetName(), CurrentRequest, *Media);
	}
	LastError = ELBVLCError::None;
	ResetTimeline();
	auto NewChannel = MakeShared<FLBVLCChannel, ESPMode::ThreadSafe>(VideoLimits, bNetworkSource);
	Channel = NewChannel;
	if (!Worker && ValidationError == ELBVLCError::None)
	{
		if (FLBVLCModule* Module = FLBVLCModule::Get())
		{
			Worker = Module->CreateWorker();
		}
	}
	if (ValidationError != ELBVLCError::None)
	{
		if (Worker)
		{
			Worker->Close();
		}
		NewChannel->Report(ELBVLCState::Error, ValidationError, bNetworkSource
			? TEXT("请指定 rtsp:// 或 rtmp:// 视频地址。") : TEXT("请指定本地视频文件路径。"));
	}
	else if (!Worker || Worker->Open(Source, bNetworkSource, StreamOptions, Volume, bMuted, PlaybackRate,
		bPreferHardwareDecoding, NewChannel) == 0)
	{
		NewChannel->Report(ELBVLCState::Error, ELBVLCError::RuntimeUnavailable, TEXT("LBVLC 控制线程不可用。"));
	}

	EnsureTicking();
	SetTexture(nullptr);
	if (CurrentRequest == Request)
	{
		UpdateState(ELBVLCState::Opening);
	}
}

void ULBVLCPlayer::ResetTimeline()
{
	TimeSeconds = 0.0f;
	DurationSeconds = 0.0f;
	BufferingPercent = 0.0f;
	bSeekable = false;
	bCanPause = false;
	DecodeMode = ELBVLCDecodeMode::Unknown;
}

bool ULBVLCPlayer::Seek(float Seconds)
{
	check(IsInGameThread());
	if (bMonitorManaged || !Worker || !Channel || !Channel->AcceptsFrames() || !bSeekable || !FMath::IsFinite(Seconds))
	{
		return false;
	}
	const float Target = DurationSeconds > 0.0f ? FMath::Clamp(Seconds, 0.0f, DurationSeconds) : FMath::Max(0.0f, Seconds);
	Worker->Seek(FMath::RoundToInt64(FMath::Min(double(Target), double(MAX_int64 / 1000)) * 1000.0));
	return true;
}

void ULBVLCPlayer::SetVolume(float NewVolume)
{
	check(IsInGameThread());
	if (FMath::IsFinite(NewVolume))
	{
		Volume = FMath::Clamp(NewVolume, 0.0f, 1.0f);
		ApplyControls();
	}
}

void ULBVLCPlayer::SetMuted(bool bNewMuted)
{
	check(IsInGameThread());
	bMuted = bNewMuted;
	ApplyControls();
}

void ULBVLCPlayer::SetPlaybackRate(float Rate)
{
	check(IsInGameThread());
	if (FMath::IsFinite(Rate))
	{
		PlaybackRate = FMath::Clamp(Rate, 0.25f, 4.0f);
		ApplyControls();
	}
}

void ULBVLCPlayer::ApplyControls()
{
	if (Worker && Channel && Channel->AcceptsFrames())
	{
		Worker->SetControls(Volume, bMuted, PlaybackRate);
	}
}

void ULBVLCPlayer::SetPaused(bool bPaused)
{
	check(IsInGameThread());
	if (!bMonitorManaged && Worker && Channel && Channel->AcceptsFrames())
	{
		Worker->Pause(bPaused);
	}
}

void ULBVLCPlayer::Stop()
{
	if (!bMonitorManaged)
	{
		StopInternal();
	}
}

void ULBVLCPlayer::StopInternal()
{
	check(IsInGameThread());
	if (!Channel && (State == ELBVLCState::Idle || State == ELBVLCState::Stopping))
	{
		return;
	}
	const uint64 CurrentRequest = ++Request;
	UE_LOG(LogLBVlc, Log, TEXT("[%s #%llu] Playback stop requested."), *GetName(), CurrentRequest);
	if (Channel)
	{
		Channel->Cancel();
		Channel.Reset();
	}
	LastError = ELBVLCError::None;
	RetryAt = 0.0;
	ResetTimeline();
	StopRevision = Worker ? Worker->Close() : 0;
	SetTexture(nullptr);
	if (CurrentRequest == Request)
	{
		if (StopRevision)
		{
			EnsureTicking();
		}
		UpdateState(StopRevision ? ELBVLCState::Stopping : ELBVLCState::Idle);
	}
}

void ULBVLCPlayer::EnsureTicking()
{
	if (!TickHandle.IsValid())
	{
		TickHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &ULBVLCPlayer::Tick));
	}
}

void ULBVLCPlayer::HandleWorldCleanup(UWorld* World, bool bSessionEnded, bool bCleanupResources)
{
	if (World == PlaybackWorld.Get())
	{
		bWorldClosed = true;
		StopInternal();
	}
}

void ULBVLCPlayer::BeginDestroy()
{
	FWorldDelegates::OnWorldCleanup.Remove(WorldCleanupHandle);
	if (TickHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(TickHandle);
		TickHandle.Reset();
	}
	if (Channel)
	{
		Channel->Cancel();
		Channel.Reset();
	}
	if (Worker)
	{
		Worker->RequestExit();
		Worker.Reset();
	}
	Super::BeginDestroy();
}

bool ULBVLCPlayer::Tick(float DeltaSeconds)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(LBVLC_GameThreadTick);
	const uint64 CurrentRequest = Request;
	if (!Channel)
	{
		if (RetryAt > 0.0)
		{
			if (FPlatformTime::Seconds() >= RetryAt)
			{
				RetryAt = 0.0;
				StartAttempt();
			}
			return true;
		}
		if (StopRevision && Worker && Worker->GetAppliedRevision() >= StopRevision)
		{
			StopRevision = 0;
			Worker->RequestExit();
			Worker.Reset();
			UE_LOG(LogLBVlc, Log, TEXT("[%s #%llu] Playback stopped."), *GetName(), CurrentRequest);
			UpdateState(ELBVLCState::Idle);
		}
		if (CurrentRequest == Request && !StopRevision)
		{
			TickHandle.Reset();
			return false;
		}
		return true;
	}

	const auto Current = Channel;
	const FLBVLCStatus Status = Current->ReadStatus();
	if (Status.State == ELBVLCState::Error)
	{
		Channel.Reset();
		if (Worker)
		{
			Worker->Close();
		}
		ResetTimeline();
		const bool bRetryable = Status.Error == ELBVLCError::ConnectionTimeout
			|| Status.Error == ELBVLCError::StreamInterrupted || Status.Error == ELBVLCError::PlaybackFailed;
		if (bNetworkSource && StreamOptions.bAutoReconnect && bRetryable
			&& (StreamOptions.MaxReconnectAttempts == 0 || Retries < StreamOptions.MaxReconnectAttempts))
		{
			++Retries;
			RetryAt = FPlatformTime::Seconds() + StreamOptions.ReconnectDelaySeconds;
			UE_LOG(LogLBVlc, Warning, TEXT("[%s #%llu] %s: %s Reconnect attempt %d in %.1f s (limit %d; 0 = unlimited)."),
				*GetName(), CurrentRequest, *UEnum::GetValueAsString(Status.Error), *Status.Message, Retries,
				StreamOptions.ReconnectDelaySeconds, StreamOptions.MaxReconnectAttempts);
			SetTexture(nullptr);
			if (CurrentRequest == Request)
			{
				UpdateState(ELBVLCState::Reconnecting);
			}
			return true;
		}
		LastError = Status.Error;
		UE_LOG(LogLBVlc, Warning, TEXT("[%s #%llu] Playback failed (%s): %s"),
			*GetName(), CurrentRequest, *UEnum::GetValueAsString(Status.Error), *Status.Message);
		if (Worker)
		{
			Worker->RequestExit();
			Worker.Reset();
		}
		if (bNetworkSource)
		{
			SetTexture(nullptr);
		}
		if (CurrentRequest == Request)
		{
			UpdateState(ELBVLCState::Error);
		}
		if (CurrentRequest == Request)
		{
			OnPlaybackError.Broadcast(Status.Error, Status.Message);
		}
		if (CurrentRequest != Request)
		{
			return true;
		}
		TickHandle.Reset();
		return false;
	}

	TimeSeconds = float(FMath::Max<int64>(0, Status.TimeMs)) / 1000.0f;
	DurationSeconds = float(FMath::Max<int64>(0, Status.DurationMs)) / 1000.0f;
	bSeekable = Status.bSeekable;
	bCanPause = Status.bCanPause;
	BufferingPercent = Status.BufferingPercent;
	if (Status.State != ELBVLCState::Ended)
	{
		UpdateState(Status.State);
		if (CurrentRequest != Request)
		{
			return true;
		}
	}

	auto* AvailableUpload = Algo::FindByPredicate(UploadsInFlight, [](const auto& Upload)
	{
		return !Upload.IsValid();
	});
	if (!AvailableUpload)
	{
		return true;
	}

	const auto Frame = Current->TakeFrame();
	if (Status.State == ELBVLCState::Ended && !Frame)
	{
		UE_LOG(LogLBVlc, Log, TEXT("[%s #%llu] Playback completed (%.2f / %.2f s, loop %s)."),
			*GetName(), CurrentRequest, TimeSeconds, DurationSeconds, bLooping ? TEXT("on") : TEXT("off"));
		Channel.Reset();
		if (Worker)
		{
			Worker->Close();
		}
		if (EndBehavior == ELBVLCEndBehavior::ClearVideo)
		{
			SetTexture(nullptr);
		}
		if (CurrentRequest == Request)
		{
			UpdateState(ELBVLCState::Ended);
		}
		if (CurrentRequest == Request)
		{
			OnPlaybackEnded.Broadcast();
		}
		if (CurrentRequest != Request || (bLooping && Replay()))
		{
			return true;
		}
		TickHandle.Reset();
		return false;
	}
	if (Frame && bNetworkSource)
	{
		Retries = 0;
	}
	if (!Frame || !FApp::CanEverRender())
	{
		return true;
	}
	UTexture2D* Target = VideoTexture;
	if (!Target || Target->GetSizeX() != int32(Frame->Width) || Target->GetSizeY() != int32(Frame->Height))
	{
		Target = UTexture2D::CreateTransient(Frame->Width, Frame->Height, PF_R8G8B8A8);
		if (!Target)
		{
			Current->Report(ELBVLCState::Error, ELBVLCError::PlaybackFailed, TEXT("无法创建视频输出纹理。"));
			return true;
		}
		Target->NeverStream = true;
		Target->UpdateResource();
	}
	if (Target->GetResource())
	{
		const auto Upload = MakeShared<FLBVLCUpload, ESPMode::ThreadSafe>(Frame);
		*AvailableUpload = Upload;
		// RHI 清理函数持有像素与上传区域，直到渲染端完成读取。
		Target->UpdateTextureRegions(0, 1, &Upload->Region, Frame->Pitch, 4, Frame->Pixels.GetData(),
			[Upload](uint8*, const FUpdateTextureRegion2D*) {});
		++LBVLCDiagnostics::SubmittedFrames;
		DecodeMode = Frame->DecodeMode;
		VideoAspectRatio = Frame->AspectRatio;
		if (!VideoTexture)
		{
			UE_LOG(LogLBVlc, Log, TEXT("[%s #%llu] Playback started: first frame %ux%u in %.0f ms, decoder=%s, DXVA2 preferred=%s."),
				*GetName(), CurrentRequest, Frame->Width, Frame->Height, (FPlatformTime::Seconds() - AttemptStartedAt) * 1000.0,
				*UEnum::GetValueAsString(DecodeMode), bPreferHardwareDecoding ? TEXT("yes") : TEXT("no"));
		}
		SetTexture(Target);
	}
	return true;
}

void ULBVLCPlayer::SetTexture(UTexture2D* Texture)
{
	if (VideoTexture != Texture)
	{
		VideoTexture = Texture;
		if (!Texture)
		{
			VideoAspectRatio = 0.0f;
		}
		OnTextureChanged.Broadcast(Texture);
	}
}

void ULBVLCPlayer::UpdateState(ELBVLCState NewState)
{
	if (State != NewState)
	{
		if (NewState == ELBVLCState::Paused || (State == ELBVLCState::Paused && NewState == ELBVLCState::Playing))
		{
			UE_LOG(LogLBVlc, Log, TEXT("[%s #%llu] Playback %s."), *GetName(), Request,
				NewState == ELBVLCState::Paused ? TEXT("paused") : TEXT("resumed"));
		}
		State = NewState;
		OnStateChanged.Broadcast(State);
	}
}
