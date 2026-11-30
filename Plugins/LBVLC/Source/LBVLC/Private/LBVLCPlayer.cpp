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
	check(IsInGameThread());
	if (bWorldClosed)
	{
		return;
	}
	const uint64 CurrentRequest = ++Request;
	if (Channel)
	{
		Channel->Cancel();
	}
	Channel.Reset();
	StopRevision = 0;
	LastError = ELBVLCError::None;

	// 蓝图回调可以重新打开或停止播放器。回调后要重新确认请求仍有效。
	SetTexture(nullptr);
	if (CurrentRequest != Request)
	{
		return;
	}

	auto NewChannel = MakeShared<FLBVLCChannel, ESPMode::ThreadSafe>();
	Channel = NewChannel;
	if (!Worker)
	{
		if (FLBVLCModule* Module = FLBVLCModule::Get())
		{
			Worker = Module->CreateWorker();
		}
	}
	if (Worker && !FilePath.IsEmpty() && !FilePath.Contains(TEXT("://")))
	{
		const FString Path = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir(), FilePath);
		if (Worker->Open(Path, NewChannel) == 0)
		{
			NewChannel->Report(ELBVLCState::Error, ELBVLCError::RuntimeUnavailable, TEXT("LBVLC 正在退出。"));
		}
	}
	else if (Worker)
	{
		Worker->Close();
		NewChannel->Report(ELBVLCState::Error, ELBVLCError::InvalidPath, TEXT("请指定本地视频文件路径。"));
	}
	else
	{
		NewChannel->Report(ELBVLCState::Error, ELBVLCError::RuntimeUnavailable, TEXT("无法启动 LBVLC 控制线程。"));
	}

	EnsureTicking();
	UpdateState(ELBVLCState::Opening);
}

void ULBVLCPlayer::SetPaused(bool bPaused)
{
	check(IsInGameThread());
	if (Worker && Channel && Channel->AcceptsFrames())
	{
		Worker->Pause(bPaused);
	}
}

void ULBVLCPlayer::Stop()
{
	check(IsInGameThread());
	if (!Channel && (State == ELBVLCState::Idle || State == ELBVLCState::Stopping))
	{
		return;
	}
	const uint64 CurrentRequest = ++Request;
	if (Channel)
	{
		Channel->Cancel();
		Channel.Reset();
	}
	LastError = ELBVLCError::None;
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
		Stop();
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
		if (StopRevision && Worker && Worker->GetAppliedRevision() >= StopRevision)
		{
			StopRevision = 0;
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
	const bool bNotifyError = Status.State == ELBVLCState::Error && State != ELBVLCState::Error;
	LastError = Status.Error;
	UpdateState(Status.State);

	if (CurrentRequest != Request)
	{
		return true;
	}
	if (bNotifyError)
	{
		OnPlaybackError.Broadcast(Status.Error, Status.Message);
	}
	if (CurrentRequest != Request)
	{
		return true;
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
	if (Status.State == ELBVLCState::Error || (Status.State == ELBVLCState::Ended && !Frame))
	{
		Channel.Reset();
		if (Worker)
		{
			Worker->Close();
		}
		TickHandle.Reset();
		return false;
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
		VideoAspectRatio = Frame->AspectRatio;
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
		State = NewState;
		OnStateChanged.Broadcast(State);
	}
}
