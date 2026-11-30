#include "LBVLCVideoWidget.h"

#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "LBVLCPlayer.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SSlider.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "LBVLCVideoWidget"

ULBVLCPlayer* ULBVLCVideoWidget::GetPlayer()
{
	if (!Player && !IsDesignTime())
	{
		Player = ULBVLCPlayer::CreatePlayer(this);
		Player->SetLooping(bLoop);
		Player->SetEndBehavior(EndBehavior);
		Player->OnTextureChanged.AddUniqueDynamic(this, &ULBVLCVideoWidget::UpdateImage);
	}
	return Player;
}

TSharedRef<SWidget> ULBVLCVideoWidget::RebuildWidget()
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
	return bShowPlaybackControls ? BuildControls(Layout) : StaticCastSharedRef<SWidget>(Layout);
}

void ULBVLCVideoWidget::OpenInput(const FString& Input)
{
	if (ULBVLCPlayer* Current = GetPlayer())
	{
		const FString Value = Input.TrimStartAndEnd();
		if (Value.Contains(TEXT("://")))
		{
			Current->OpenStream(Value, StreamOptions);
		}
		else
		{
			Current->OpenFile(Value);
		}
	}
}

TSharedRef<SWidget> ULBVLCVideoWidget::BuildControls(const TSharedRef<SWidget>& Video)
{
	const auto WeakWidget = TWeakObjectPtr<ULBVLCVideoWidget>(this);
	const auto CurrentPlayer = [WeakWidget]() -> ULBVLCPlayer*
	{
		const auto* Widget = WeakWidget.Get();
		return Widget ? Widget->Player.Get() : nullptr;
	};
	auto Input = SNew(SEditableTextBox)
		.Text(FText::FromString(StreamUrl.IsEmpty() ? VideoFilePath : StreamUrl))
		.HintText(LOCTEXT("SourceHint", "本地路径或 RTSP / RTMP 地址"))
		.OnTextCommitted_Lambda([WeakWidget](const FText& Text, ETextCommit::Type Commit)
		{
			if (auto* Widget = WeakWidget.Get(); Widget && Commit == ETextCommit::OnEnter)
			{
				Widget->OpenInput(Text.ToString());
			}
		});

	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().FillHeight(1.0f)
		[
			Video
		]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(2)
			[
				Input
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(2)
			[
				SNew(SButton).Text(LOCTEXT("Open", "打开"))
				.OnClicked_Lambda([WeakWidget, Input]
				{
					if (auto* Widget = WeakWidget.Get())
					{
						Widget->OpenInput(Input->GetText().ToString());
					}
					return FReply::Handled();
				})
			]
		]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SSlider)
			.AccessibleText(LOCTEXT("Position", "播放进度"))
			.IsEnabled_Lambda([CurrentPlayer]
			{
				const auto* Current = CurrentPlayer();
				return Current && Current->IsSeekable() && Current->GetDuration() > 0.0f;
			})
			.Value_Lambda([CurrentPlayer]
			{
				const auto* Current = CurrentPlayer();
				return Current && Current->GetDuration() > 0.0f
					? FMath::Clamp(Current->GetTime() / Current->GetDuration(), 0.0f, 1.0f) : 0.0f;
			})
			.OnValueChanged_Lambda([CurrentPlayer](float Position)
			{
				if (auto* Current = CurrentPlayer())
				{
					Current->Seek(Position * Current->GetDuration());
				}
			})
		]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().Padding(2)
			[
				SNew(SButton)
				.IsEnabled_Lambda([CurrentPlayer]
				{
					const auto* Current = CurrentPlayer();
					return Current && Current->CanPause();
				})
				.Text_Lambda([CurrentPlayer]
				{
					const auto* Current = CurrentPlayer();
					return Current && Current->GetState() == ELBVLCState::Paused
						? LOCTEXT("Resume", "继续") : LOCTEXT("Pause", "暂停");
				})
				.OnClicked_Lambda([CurrentPlayer]
				{
					if (auto* Current = CurrentPlayer())
					{
						Current->SetPaused(Current->GetState() != ELBVLCState::Paused);
					}
					return FReply::Handled();
				})
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(2)
			[
				SNew(SButton).Text(LOCTEXT("Replay", "重播"))
				.IsEnabled_Lambda([CurrentPlayer]
				{
					const auto* Current = CurrentPlayer();
					return Current && Current->CanReplay();
				})
				.OnClicked_Lambda([CurrentPlayer]
				{
					if (auto* Current = CurrentPlayer())
					{
						Current->Replay();
					}
					return FReply::Handled();
				})
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(2)
			[
				SNew(SButton).Text(LOCTEXT("Stop", "停止"))
				.OnClicked_Lambda([CurrentPlayer]
				{
					if (auto* Current = CurrentPlayer())
					{
						Current->Stop();
					}
					return FReply::Handled();
				})
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(6, 2)
			[
				SNew(SCheckBox).IsChecked(bLoop ? ECheckBoxState::Checked : ECheckBoxState::Unchecked)
				.OnCheckStateChanged_Lambda([WeakWidget](ECheckBoxState State)
				{
					if (auto* Widget = WeakWidget.Get())
					{
						Widget->bLoop = State == ECheckBoxState::Checked;
						if (auto* Current = Widget->GetPlayer())
						{
							Current->SetLooping(Widget->bLoop);
						}
					}
				})
				[ SNew(STextBlock).Text(LOCTEXT("Loop", "循环")) ]
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(6, 2)
			[
				SNew(SCheckBox)
				.IsChecked_Lambda([CurrentPlayer]
				{
					const auto* Current = CurrentPlayer();
					return Current && Current->IsMuted() ? ECheckBoxState::Checked : ECheckBoxState::Unchecked;
				})
				.OnCheckStateChanged_Lambda([WeakWidget](ECheckBoxState State)
				{
					if (auto* Widget = WeakWidget.Get())
					{
						if (auto* Current = Widget->GetPlayer())
						{
							Current->SetMuted(State == ECheckBoxState::Checked);
						}
					}
				})
				[ SNew(STextBlock).Text(LOCTEXT("Mute", "静音")) ]
			]
			+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center).Padding(6, 2)
			[
				SNew(STextBlock).Text_Lambda([CurrentPlayer]
				{
					const auto* Current = CurrentPlayer();
					if (!Current)
					{
						return FText::GetEmpty();
					}
					switch (Current->GetState())
					{
					case ELBVLCState::Opening: return LOCTEXT("Opening", "打开中");
					case ELBVLCState::Reconnecting: return LOCTEXT("Reconnecting", "等待重连");
					case ELBVLCState::Buffering:
						return FText::Format(LOCTEXT("Buffering", "缓冲 {0}%"), FMath::RoundToInt(Current->GetBufferingPercent()));
					case ELBVLCState::Error: return LOCTEXT("Error", "播放失败");
					case ELBVLCState::Ended: return LOCTEXT("Ended", "播放结束");
					default:
						return Current->GetDuration() > 0.0f
							? FText::FromString(FString::Printf(TEXT("%.1f / %.1f s"), Current->GetTime(), Current->GetDuration()))
							: FText::GetEmpty();
					}
				})
			]
		];
}

void ULBVLCVideoWidget::OnWidgetRebuilt()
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

void ULBVLCVideoWidget::UpdateImage(UTexture2D* Texture)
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

void ULBVLCVideoWidget::ReleaseSlateResources(bool bReleaseChildren)
{
	if (Brush)
	{
		UpdateImage(nullptr);
	}
	Image.Reset();
	Brush.Reset();
	if (Player)
	{
		Player->Stop();
	}
	Super::ReleaseSlateResources(bReleaseChildren);
}

#undef LOCTEXT_NAMESPACE
