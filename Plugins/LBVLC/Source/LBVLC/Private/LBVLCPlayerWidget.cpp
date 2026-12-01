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
	if (!Player && !IsDesignTime())
	{
		Player = ULBVLCPlayer::CreatePlayer(this);
		Player->SetVideoLimits(VideoLimits);
		Player->SetPreferHardwareDecoding(bPreferHardwareDecoding);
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

	UpdateImage(Player ? Player->GetVideoTexture() : nullptr);
	return Layout;
}

void ULBVLCPlayerWidget::OnWidgetRebuilt()
{
	Super::OnWidgetRebuilt();

	const UWorld* World = GetWorld();
	if (!bAutoPlay || (StreamUrl.IsEmpty() && VideoFilePath.IsEmpty()) || IsDesignTime() || !World || !World->IsGameWorld())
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
		const float Aspect = Texture && Player ? Player->GetVideoAspectRatio() : 16.0f / 9.0f;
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
	if (Player)
	{
		Player->Stop();
	}
	Super::ReleaseSlateResources(bReleaseChildren);
}
