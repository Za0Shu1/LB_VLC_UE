#include "LBVLCMonitor.h"

#include "Engine/World.h"
#include "LBVLC.h"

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
	// Path, credentials and query values can be case-sensitive.
	if (!MainUrl.Equals(Main) || !SubUrl.Equals(Sub))
	{
		MainUrl = MoveTemp(Main);
		SubUrl = MoveTemp(Sub);
		OnUrlsChanged.Broadcast();
	}
	return true;
}

void ULBVLCMonitorSource::GetNormalizedUrls(FString& OutMain, FString& OutSub) const
{
	ULBVLCPlayer::NormalizeStreamUrl(MainUrl, OutMain);
	ULBVLCPlayer::NormalizeStreamUrl(SubUrl, OutSub);
}

void ULBVLCMonitorSession::Initialize(ULBVLCMonitorSource* InSource, UWorld* World)
{
	Source = InSource;
	Player = ULBVLCPlayer::CreatePlayer(World);
	Player->bMonitorManaged = true;
	Player->SetMuted(true);
	Source->OnUrlsChanged.AddUObject(this, &ULBVLCMonitorSession::OnSourceUrlsChanged);
}

ELBVLCMonitorStream ULBVLCMonitorSession::GetActiveStream() const
{
	if (!Player || !Player->GetVideoTexture())
	{
		return ELBVLCMonitorStream::None;
	}
	FString MainUrl, SubUrl;
	Source->GetNormalizedUrls(MainUrl, SubUrl);
	if (Player->Source.Equals(MainUrl))
	{
		return ELBVLCMonitorStream::Main;
	}
	return Player->Source.Equals(SubUrl) ? ELBVLCMonitorStream::Sub : ELBVLCMonitorStream::None;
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

void ULBVLCMonitorSession::OnSourceUrlsChanged()
{
	FString MainUrl, SubUrl;
	Source->GetNormalizedUrls(MainUrl, SubUrl);
	if (Probe && !Probe->Source.Equals(MainUrl) && !Probe->Source.Equals(SubUrl))
	{
		CancelProbe();
	}
	if (RequestedStream != ELBVLCMonitorStream::None && !Player->Source.Equals(MainUrl) && !Player->Source.Equals(SubUrl))
	{
		UE_LOG(LogLBVlc, Log, TEXT("[%s / %s] Active address removed from monitor configuration; clearing the old picture."),
			*Source->GetName(), *Player->GetName());
		StopPlayback();
	}
}

void ULBVLCMonitorSession::Update(double Now, bool& bProbeSlotAvailable)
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
		if (Probe)
		{
			CancelProbe();
			NextProbeAt = 0.0;
		}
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

	FString MainUrl, SubUrl;
	Source->GetNormalizedUrls(MainUrl, SubUrl);
	if (MainUrl.IsEmpty() && !SubUrl.IsEmpty())
	{
		Wanted = ELBVLCMonitorStream::Sub;
	}
	else if (SubUrl.IsEmpty() || MainUrl.Equals(SubUrl))
	{
		Wanted = ELBVLCMonitorStream::Main;
	}
	const FString& DesiredUrl = Wanted == ELBVLCMonitorStream::Main ? MainUrl : SubUrl;
	const bool bRequestChanged = Wanted != RequestedStream || !DesiredUrl.Equals(RequestedUrl);
	if (bRequestChanged)
	{
		UE_LOG(LogLBVlc, Log, TEXT("[%s / %s] Monitor stream requested: %s (active: %s)."),
			*Source->GetName(), *Player->GetName(), *UEnum::GetValueAsString(Wanted), *UEnum::GetValueAsString(GetActiveStream()));
		CancelProbe();
		RequestedStream = Wanted;
		RequestedUrl = DesiredUrl;
		NextProbeAt = 0.0;
	}

	if (Probe)
	{
		if (Probe->GetState() == ELBVLCState::Error)
		{
			UE_LOG(LogLBVlc, Warning, TEXT("[%s / %s] Monitor switch to %s failed (%s); active: %s; automatic retry: %s."),
				*Source->GetName(), *Player->GetName(), *UEnum::GetValueAsString(Wanted), *UEnum::GetValueAsString(Probe->GetLastError()),
				*UEnum::GetValueAsString(GetActiveStream()), Source->StreamOptions.bAutoReconnect ? TEXT("enabled") : TEXT("disabled"));
			CancelProbe();
			NextProbeAt = Source->StreamOptions.bAutoReconnect ? Now + 5.0 : TNumericLimits<double>::Max();
		}
		else if (Player->AdoptReadyStream(*Probe, Source->StreamOptions.bAutoReconnect))
		{
			UE_LOG(LogLBVlc, Log, TEXT("[%s / %s #%llu] Monitor switch completed: %s."),
				*Source->GetName(), *Player->GetName(), Player->Request, *UEnum::GetValueAsString(Wanted));
			CancelProbe();
		}
		return;
	}

	if (Player->Source.Equals(DesiredUrl) && (!bRequestChanged || Player->GetVideoTexture()))
	{
		return;
	}
	const bool bCurrentAllowed = Player->Source.Equals(MainUrl) || Player->Source.Equals(SubUrl);
	if (!bCurrentAllowed || (!Player->GetVideoTexture() && Now >= NextProbeAt))
	{
		Player->SetVideoLimits(Source->VideoLimits);
		Player->SetPreferHardwareDecoding(Source->bPreferHardwareDecoding);
		Player->OpenStreamInternal(DesiredUrl, Source->StreamOptions);
		return;
	}
	if (!bProbeSlotAvailable || Now < NextProbeAt)
	{
		return;
	}

	// Keep the current picture and audio until the replacement has a texture.
	bProbeSlotAvailable = false;
	Probe = ULBVLCPlayer::CreatePlayer(Player->PlaybackWorld.Get());
	UE_LOG(LogLBVlc, Log, TEXT("[%s / %s] Opening monitor switch target %s (probe: %s)."),
		*Source->GetName(), *Player->GetName(), *UEnum::GetValueAsString(Wanted), *Probe->GetName());
	Probe->SetMuted(true);
	Probe->SetVideoLimits(Source->VideoLimits);
	Probe->SetPreferHardwareDecoding(Source->bPreferHardwareDecoding);
	FLBVLCStreamOptions ProbeOptions = Source->StreamOptions;
	ProbeOptions.bAutoReconnect = false;
	Probe->OpenStream(DesiredUrl, ProbeOptions);
}

void ULBVLCMonitorSession::CancelProbe()
{
	if (Probe)
	{
		Probe->Stop();
		Probe = nullptr;
	}
}

void ULBVLCMonitorSession::StopPlayback()
{
	CancelProbe();
	if (RequestedStream != ELBVLCMonitorStream::None)
	{
		RequestedStream = ELBVLCMonitorStream::None;
		RequestedUrl.Reset();
		NextProbeAt = 0.0;
		Player->StopInternal();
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
		Session->Initialize(Source, GetWorld());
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
	bool bProbeSlotAvailable = true;
	for (const ULBVLCMonitorSession* Session : CurrentSessions)
	{
		bProbeSlotAvailable &= !Session->Probe;
	}
	for (ULBVLCMonitorSession* Session : CurrentSessions)
	{
		Session->Update(Now, bProbeSlotAvailable);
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
