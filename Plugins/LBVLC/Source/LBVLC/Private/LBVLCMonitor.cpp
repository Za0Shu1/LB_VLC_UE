#include "LBVLCMonitor.h"

#include "Engine/World.h"

ULBVLCMonitorSource::ULBVLCMonitorSource()
{
	StreamOptions.bAutoReconnect = true;
}

ULBVLCMonitorSource* ULBVLCMonitorSource::CreateRuntimeMonitorSource(UObject* Owner, const FText& CameraName,
	const FString& MainUrl, const FString& SubUrl, const ULBVLCMonitorSource* SettingsTemplate)
{
	check(IsInGameThread());
	auto* Source = NewObject<ULBVLCMonitorSource>(Owner ? Owner : GetTransientPackage(), NAME_None, RF_Transient);
	if (!Source->SetRuntimeStreamUrls(MainUrl, SubUrl))
	{
		return nullptr;
	}
	Source->CameraName = CameraName;
	if (SettingsTemplate)
	{
		Source->StreamOptions = SettingsTemplate->StreamOptions;
		Source->VideoLimits = SettingsTemplate->VideoLimits;
		Source->bPreferHardwareDecoding = SettingsTemplate->bPreferHardwareDecoding;
		Source->bReleaseWhenHidden = SettingsTemplate->bReleaseWhenHidden;
		Source->HiddenReleaseDelaySeconds = SettingsTemplate->HiddenReleaseDelaySeconds;
	}
	return Source;
}

bool ULBVLCMonitorSource::SetRuntimeStreamUrls(const FString& InMainUrl, const FString& InSubUrl)
{
	check(IsInGameThread());
	if (!HasAnyFlags(RF_Transient))
	{
		return false;
	}
	FString Main;
	FString Sub;
	const bool bValidMain = ULBVLCPlayer::NormalizeStreamUrl(InMainUrl, Main) || Main.IsEmpty();
	const bool bValidSub = ULBVLCPlayer::NormalizeStreamUrl(InSubUrl, Sub) || Sub.IsEmpty();
	if (!bValidMain || !bValidSub || (Main.IsEmpty() && Sub.IsEmpty()))
	{
		return false;
	}
	MainUrl = MoveTemp(Main);
	SubUrl = MoveTemp(Sub);
	return true;
}

ELBVLCMonitorStream ULBVLCMonitorSession::GetActiveStream() const
{
	if (!Player || !Player->GetVideoTexture())
	{
		return ELBVLCMonitorStream::None;
	}
	return Player->bUsingSwitchFallback ? FallbackStream : RequestedStream;
}

void ULBVLCMonitorSession::SetView(UObject* Consumer, ELBVLCMonitorStream Stream, bool bVisible)
{
	check(IsInGameThread());
	if (FView* View = Views.Find(Consumer))
	{
		*View = {Stream, bVisible};
	}
}

void ULBVLCMonitorSession::ReleaseView(UObject* Consumer)
{
	check(IsInGameThread());
	Views.Remove(Consumer);
}

void ULBVLCMonitorSession::ConfirmStream(UTexture2D* Texture)
{
	// 以实际发布首帧为准。断流或切换会撤下旧纹理，已确认地址仍可用于回退。
	if (Texture && RequestedStream != ELBVLCMonitorStream::None)
	{
		LastGoodStream = GetActiveStream();
		LastGoodUrl = Player->Source;
	}
}

void ULBVLCMonitorSession::Update(double Now)
{
	ELBVLCMonitorStream Wanted = ELBVLCMonitorStream::None;
	for (auto It = Views.CreateIterator(); It; ++It)
	{
		if (!It.Key().IsValid())
		{
			It.RemoveCurrent();
		}
		else if (It.Value().bVisible && Wanted != ELBVLCMonitorStream::Main)
		{
			Wanted = It.Value().Stream == ELBVLCMonitorStream::Main ? ELBVLCMonitorStream::Main : ELBVLCMonitorStream::Sub;
		}
	}
	if (Views.IsEmpty())
	{
		StopPlayback();
		return;
	}

	if (Wanted == ELBVLCMonitorStream::None)
	{
		if (HiddenSince < 0.0)
		{
			HiddenSince = Now;
		}
		if (Source->bReleaseWhenHidden && Now - HiddenSince >= FMath::Max(0.0f, Source->HiddenReleaseDelaySeconds))
		{
			StopPlayback();
		}
		return;
	}
	HiddenSince = -1.0;

	const FString MainUrl = Source->MainUrl.TrimStartAndEnd();
	const FString SubUrl = Source->SubUrl.TrimStartAndEnd();
	if (MainUrl.IsEmpty() && !SubUrl.IsEmpty())
	{
		Wanted = ELBVLCMonitorStream::Sub;
	}
	else if (SubUrl.IsEmpty() || MainUrl == SubUrl)
	{
		Wanted = ELBVLCMonitorStream::Main;
	}
	const FString& DesiredUrl = Wanted == ELBVLCMonitorStream::Main ? MainUrl : SubUrl;
	if (Wanted == RequestedStream && DesiredUrl == RequestedUrl)
	{
		return;
	}

	const bool bAlreadyPlaying = GetActiveStream() != ELBVLCMonitorStream::None && Player->Source == DesiredUrl;
	RequestedStream = Wanted;
	RequestedUrl = DesiredUrl;
	if (bAlreadyPlaying)
	{
		// 上一个切换失败并已回退，返回该视图时复用正在播放的会话。
		FallbackStream = LastGoodStream = Wanted;
		return;
	}
	FallbackStream = LastGoodStream;
	Player->SetVideoLimits(Source->VideoLimits);
	Player->SetPreferHardwareDecoding(Source->bPreferHardwareDecoding);
	Player->OpenStreamInternal(DesiredUrl, Source->StreamOptions, LastGoodUrl);
}

void ULBVLCMonitorSession::StopPlayback()
{
	if (RequestedStream != ELBVLCMonitorStream::None)
	{
		RequestedStream = FallbackStream = LastGoodStream = ELBVLCMonitorStream::None;
		RequestedUrl.Reset();
		LastGoodUrl.Reset();
		Player->Stop();
	}
}

bool ULBVLCMonitorSubsystem::DoesSupportWorldType(EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE || WorldType == EWorldType::GamePreview;
}

ULBVLCMonitorSession* ULBVLCMonitorSubsystem::AcquireMonitor(ULBVLCMonitorSource* Source, UObject* Consumer,
	ELBVLCMonitorStream Stream, bool bVisible)
{
	check(IsInGameThread());
	if (bClosing || !IsValid(Source) || !IsValid(Consumer))
	{
		return nullptr;
	}
	if (const UWorld* ConsumerWorld = Consumer->GetWorld(); ConsumerWorld && ConsumerWorld != GetWorld())
	{
		return nullptr;
	}
	auto& Session = Sessions.FindOrAdd(Source);
	if (!Session)
	{
		Session = NewObject<ULBVLCMonitorSession>(this);
		Session->Source = Source;
		Session->Player = ULBVLCPlayer::CreatePlayer(GetWorld());
		Session->Player->SetMuted(true);
		Session->Player->OnTextureChanged.AddUniqueDynamic(Session.Get(), &ULBVLCMonitorSession::ConfirmStream);
	}
	Session->Views.Add(Consumer, {Stream, bVisible});
	return Session;
}

void ULBVLCMonitorSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	const double Now = FPlatformTime::Seconds();
	if (Sessions.IsEmpty() || Now < NextUpdate)
	{
		return;
	}
	NextUpdate = Now + 0.1;

	// 播放状态事件可以在蓝图中注册其它监控片源。
	TArray<TObjectPtr<ULBVLCMonitorSession>> CurrentSessions;
	Sessions.GenerateValueArray(CurrentSessions);
	for (ULBVLCMonitorSession* Session : CurrentSessions)
	{
		Session->Update(Now);
		if (Session->Views.IsEmpty())
		{
			Sessions.Remove(Session->Source);
		}
	}
}

TStatId ULBVLCMonitorSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(ULBVLCMonitorSubsystem, STATGROUP_Tickables);
}

void ULBVLCMonitorSubsystem::Deinitialize()
{
	bClosing = true;
	for (const auto& Entry : Sessions)
	{
		Entry.Value->Views.Reset();
		Entry.Value->StopPlayback();
	}
	Sessions.Reset();
	Super::Deinitialize();
}
