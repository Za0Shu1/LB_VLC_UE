#include "LBVLCPlayerWidget.h"

#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "Styling/SlateBrush.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SScaleBox.h"

#if WITH_EDITOR
const FText ULBVLCPlayerWidget::GetPaletteCategory()
{
	return NSLOCTEXT("LBVLCPlayerWidget", "PaletteCategory", "LBVLC");
}
#endif

ULBVLCPlayer* ULBVLCPlayerWidget::GetPlayer()
{
	if (MonitorSource)
	{
		return GetMonitorPlayer();
	}
	if (!Player && !IsDesignTime())
	{
		Player = ULBVLCPlayer::CreatePlayer(this);
		Player->SetVideoLimits(VideoLimits);
		Player->SetPreferHardwareDecoding(bPreferHardwareDecoding);
		Player->SetMuted(bMuted);
		Player->SetVolume(Volume);
		Player->SetLooping(bLoop);
		Player->SetEndBehavior(EndBehavior);
		Player->OnTextureChanged.AddUniqueDynamic(this, &ULBVLCPlayerWidget::UpdateImage);
	}
	return Player;
}

void ULBVLCPlayerWidget::SetPreferHardwareDecoding(bool bPreferHardware)
{
	bPreferHardwareDecoding = bPreferHardware;
	if (Player)
	{
		Player->SetPreferHardwareDecoding(bPreferHardware);
	}
}

void ULBVLCPlayerWidget::SetMuted(bool bNewMuted)
{
	bMuted = bNewMuted;
	if (Player)
	{
		Player->SetMuted(bMuted);
	}
}

void ULBVLCPlayerWidget::SetVolume(float NewVolume)
{
	if (FMath::IsFinite(NewVolume))
	{
		Volume = FMath::Clamp(NewVolume, 0.0f, 1.0f);
		if (Player)
		{
			Player->SetVolume(Volume);
		}
	}
}

void ULBVLCPlayerWidget::SetMonitorSource(ULBVLCMonitorSource* Source)
{
	if (MonitorSource == Source)
	{
		return;
	}
	DetachMonitor();
	if (Source && Player)
	{
		Player->OnTextureChanged.RemoveDynamic(this, &ULBVLCPlayerWidget::UpdateImage);
		Player->Stop();
	}
	else if (!Source && Player)
	{
		Player->OnTextureChanged.AddUniqueDynamic(this, &ULBVLCPlayerWidget::UpdateImage);
	}
	MonitorSource = Source;
	if (Source && bAutoPlay && GetCachedWidget().IsValid())
	{
		bMonitorRequested = true;
	}
	RefreshMonitorView();
	const auto* Current = GetExistingPlayer();
	UpdateImage(Current ? Current->GetVideoTexture() : nullptr);
}

void ULBVLCPlayerWidget::SetMonitorView(bool bVisible, ELBVLCMonitorStream Stream)
{
	bMonitorRequested = true;
	bMonitorPageVisible = bVisible;
	MonitorStream = Stream;
	RefreshMonitorView();
}

ELBVLCMonitorStream ULBVLCPlayerWidget::GetActiveMonitorStream() const
{
	return Monitor ? Monitor->GetActiveStream() : ELBVLCMonitorStream::None;
}

void ULBVLCPlayerWidget::SetVisibility(ESlateVisibility InVisibility)
{
	Super::SetVisibility(InVisibility);
	RefreshMonitorView();
}

void ULBVLCPlayerWidget::RefreshMonitorView()
{
	if (!bMonitorRequested || !MonitorSource || IsDesignTime())
	{
		return;
	}
	const bool bVisible = bMonitorPageVisible && IsVisible();
	if (Monitor)
	{
		Monitor->SetView(this, MonitorStream, bVisible);
		return;
	}
	if (UWorld* World = GetWorld())
	{
		if (auto* Subsystem = World->GetSubsystem<ULBVLCMonitorSubsystem>())
		{
			Monitor = Subsystem->AcquireMonitor(MonitorSource, this, MonitorStream, bVisible);
			if (Monitor)
			{
				auto* Current = Monitor->GetPlayer();
				Current->OnTextureChanged.AddUniqueDynamic(this, &ULBVLCPlayerWidget::UpdateImage);
				UpdateImage(Current->GetVideoTexture());
			}
		}
	}
}

void ULBVLCPlayerWidget::DetachMonitor()
{
	if (Monitor)
	{
		Monitor->GetPlayer()->OnTextureChanged.RemoveDynamic(this, &ULBVLCPlayerWidget::UpdateImage);
		Monitor->ReleaseView(this);
		Monitor = nullptr;
	}
}

TSharedRef<SWidget> ULBVLCPlayerWidget::RebuildWidget()
{
	Brush = MakeShared<FSlateBrush>();
	Brush->DrawAs = ESlateBrushDrawType::Image;
	Brush->ImageSize = FVector2D(16.0, 9.0);

	auto Layout = SNew(SScaleBox)
		.Stretch(EStretch::ScaleToFit)
		[
			SAssignNew(Image, SImage)
			.Image_Lambda([KeepBrush = Brush] { return KeepBrush.Get(); })
		];

	const auto* Current = GetExistingPlayer();
	UpdateImage(Current ? Current->GetVideoTexture() : nullptr);
	return Layout;
}

void ULBVLCPlayerWidget::OnWidgetRebuilt()
{
	Super::OnWidgetRebuilt();

	const UWorld* World = GetWorld();
	if (IsDesignTime() || !World || !World->IsGameWorld())
	{
		return;
	}
	if (MonitorSource)
	{
		bMonitorRequested |= bAutoPlay;
		RefreshMonitorView();
		return;
	}
	if (!bAutoPlay || (StreamUrl.IsEmpty() && VideoFilePath.IsEmpty()))
	{
		return;
	}

	if (ULBVLCPlayer* Current = GetPlayer())
	{
		const ELBVLCState State = Current->GetState();
		if (State == ELBVLCState::Idle || State == ELBVLCState::Stopping)
		{
			if (StreamUrl.IsEmpty())
			{
				Current->OpenFile(VideoFilePath);
			}
			else
			{
				Current->OpenStream(StreamUrl, StreamOptions);
			}
		}
	}
}

void ULBVLCPlayerWidget::UpdateImage(UTexture2D* Texture)
{
	if (Brush)
	{
		Brush->SetResourceObject(Texture);
		const auto* Current = GetExistingPlayer();
		const float Aspect = Texture && Current ? Current->GetVideoAspectRatio() : 16.0f / 9.0f;
		Brush->ImageSize = FVector2D(Aspect * 90.0, 90.0);
		Brush->TintColor = Texture ? FLinearColor::White : FLinearColor::Black;
	}
	if (Image)
	{
		Image->Invalidate(EInvalidateWidgetReason::Layout | EInvalidateWidgetReason::Paint);
	}
}

void ULBVLCPlayerWidget::ReleaseSlateResources(bool bReleaseChildren)
{
	UpdateImage(nullptr);
	Image.Reset();
	Brush.Reset();
	DetachMonitor();
	bMonitorRequested = false;
	if (Player)
	{
		Player->Stop();
	}
	Super::ReleaseSlateResources(bReleaseChildren);
}
