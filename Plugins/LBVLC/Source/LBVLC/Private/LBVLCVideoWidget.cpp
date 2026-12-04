#include "LBVLCVideoWidget.h"

#include "Brushes/SlateColorBrush.h"
#include "Brushes/SlateNoResource.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SSlider.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/Notifications/SProgressBar.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "LBVLCVideoWidget"

namespace
{
	FButtonStyle MakeButtonStyle(FLinearColor Normal, FLinearColor Hovered, FLinearColor Pressed, FLinearColor TextColor)
	{
		return FButtonStyle()
			.SetNormal(FSlateRoundedBoxBrush(Normal, 5.0f))
			.SetHovered(FSlateRoundedBoxBrush(Hovered, 5.0f))
			.SetPressed(FSlateRoundedBoxBrush(Pressed, 5.0f))
			.SetNormalForeground(TextColor)
			.SetHoveredForeground(TextColor)
			.SetPressedForeground(TextColor)
			.SetNormalPadding(FMargin(12.0f, 7.0f))
			.SetPressedPadding(FMargin(12.0f, 7.0f));
	}

	struct FPlayerStyle
	{
		const FLinearColor Accent{FColor(92, 224, 192)};
		const FLinearColor Foreground{FColor(232, 239, 245)};
		const FLinearColor Surface{FColor(34, 42, 52)};
		const FLinearColor Hovered{FColor(49, 60, 73)};
		const FLinearColor Pressed{FColor(57, 70, 85)};
		const FSlateColorBrush VideoMatte{FLinearColor(FColor(8, 10, 13))};
		const FSlateRoundedBoxBrush Frame{FLinearColor(FColor(22, 28, 36)), 10.0f,
			FLinearColor(FColor(58, 70, 84)), 1.0f};
		const FSlateRoundedBoxBrush StatusBackground{FLinearColor(FColor(22, 28, 36, 236)), 5.0f};
		const FSlateColorBrush Divider{FLinearColor(FColor(45, 56, 69))};
		FTextBlockStyle Label;
		FTextBlockStyle Caption;
		FButtonStyle Button;
		FButtonStyle Primary;
		FCheckBoxStyle Toggle;
		FEditableTextBoxStyle Source;
		FSliderStyle Timeline;
		FSliderStyle Volume;
		FProgressBarStyle Progress;

		FPlayerStyle()
		{
			const FLinearColor MutedText{FColor(173, 189, 204)};
			const FLinearColor Track{FColor(61, 74, 90)};
			Label.SetFont(FCoreStyle::GetDefaultFontStyle("Medium", 13)).SetColorAndOpacity(FSlateColor::UseForeground());
			Caption.SetFont(FCoreStyle::GetDefaultFontStyle("Regular", 12)).SetColorAndOpacity(MutedText);
			Button = MakeButtonStyle(Surface, Hovered, Pressed, Foreground);
			Primary = MakeButtonStyle(Accent, FLinearColor(FColor(131, 239, 215)),
				FLinearColor(FColor(63, 190, 161)), FLinearColor(FColor(10, 28, 25)));

			const FSlateRoundedBoxBrush Off(Surface, 5.0f);
			const FSlateRoundedBoxBrush OffHover(Hovered, 5.0f);
			const FSlateRoundedBoxBrush On(FLinearColor(FColor(27, 67, 62)), 5.0f);
			const FSlateRoundedBoxBrush OnHover(FLinearColor(FColor(35, 84, 77)), 5.0f);
			Toggle.SetCheckBoxType(ESlateCheckBoxType::ToggleButton)
				.SetUncheckedImage(Off).SetUncheckedHoveredImage(OffHover).SetUncheckedPressedImage(OffHover)
				.SetCheckedImage(On).SetCheckedHoveredImage(OnHover).SetCheckedPressedImage(OnHover)
				.SetForegroundColor(Foreground).SetCheckedForegroundColor(Accent)
				.SetPadding(FMargin(10.0f, 7.0f));

			Source = FCoreStyle::Get().GetWidgetStyle<FEditableTextBoxStyle>("NormalEditableTextBox");
			Source.SetBackgroundImageNormal(Off).SetBackgroundImageHovered(OffHover)
				.SetBackgroundImageFocused(FSlateRoundedBoxBrush(Surface, 5.0f, Accent, 1.0f))
				.SetForegroundColor(Foreground).SetFocusedForegroundColor(Foreground)
				.SetTextStyle(Caption).SetPadding(FMargin(11.0f, 7.0f));

			const FSlateRoundedBoxBrush Handle(Accent, 6.0f, FVector2f(12.0f));
			const FSlateRoundedBoxBrush TrackBrush(Track, 2.0f);
			const FSlateNoResource NoResource;
			Volume.SetBarThickness(4.0f).SetNormalBarImage(TrackBrush).SetHoveredBarImage(TrackBrush)
				.SetNormalThumbImage(Handle).SetHoveredThumbImage(Handle);
			Timeline = Volume;
			Timeline.SetNormalBarImage(NoResource).SetHoveredBarImage(NoResource)
				.SetDisabledBarImage(NoResource).SetDisabledThumbImage(NoResource);
			Progress.SetBackgroundImage(TrackBrush)
				.SetFillImage(FSlateRoundedBoxBrush(Accent, 2.0f));
		}
	};

	FText FormatTime(float Time)
	{
		const int64 Seconds = FMath::FloorToInt64(FMath::Max(0.0f, Time));
		const int64 Hours = Seconds / 3600;
		return FText::FromString(Hours > 0
			? FString::Printf(TEXT("%lld:%02lld:%02lld"), Hours, Seconds / 60 % 60, Seconds % 60)
			: FString::Printf(TEXT("%02lld:%02lld"), Seconds / 60, Seconds % 60));
	}

	FText GetStatusText(const ULBVLCPlayer* Player)
	{
		if (!Player)
		{
			return FText::GetEmpty();
		}
		switch (Player->GetState())
		{
		case ELBVLCState::Opening: return LOCTEXT("Opening", "Opening");
		case ELBVLCState::Reconnecting: return LOCTEXT("Reconnecting", "Reconnecting");
		case ELBVLCState::Buffering:
			return FText::Format(LOCTEXT("Buffering", "Buffering {0}%"), FMath::RoundToInt(Player->GetBufferingPercent()));
		case ELBVLCState::Error: return LOCTEXT("Error", "Playback failed");
		case ELBVLCState::Ended: return LOCTEXT("Ended", "Playback ended");
		default: return FText::GetEmpty();
		}
	}

	bool CanOpenSource(const ULBVLCPlayer* Player)
	{
		const ELBVLCState State = Player ? Player->GetState() : ELBVLCState::Idle;
		return State == ELBVLCState::Idle || State == ELBVLCState::Ended || State == ELBVLCState::Error;
	}
}

TSharedRef<SWidget> ULBVLCVideoWidget::RebuildWidget()
{
	const auto Video = Super::RebuildWidget();
	return bShowPlaybackControls ? BuildControls(Video) : Video;
}

void ULBVLCVideoWidget::OpenInput(const FString& Input)
{
	if (MonitorSource)
	{
		return;
	}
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
	static const FPlayerStyle Style;
	const auto WeakWidget = TWeakObjectPtr<ULBVLCVideoWidget>(this);
	const auto CurrentPlayer = [WeakWidget]() -> ULBVLCPlayer*
	{
		const auto* Widget = WeakWidget.Get();
		return Widget ? Widget->GetExistingPlayer() : nullptr;
	};
	const auto MonitorOnly = [WeakWidget]
	{
		const auto* Widget = WeakWidget.Get();
		return Widget && Widget->MonitorSource ? EVisibility::Visible : EVisibility::Collapsed;
	};
	const auto RegularOnly = [MonitorOnly]
	{
		return MonitorOnly() == EVisibility::Visible ? EVisibility::Collapsed : EVisibility::Visible;
	};
	const auto RequestMonitorStream = [WeakWidget](ELBVLCMonitorStream Stream)
	{
		if (auto* Widget = WeakWidget.Get())
		{
			Widget->SetMonitorView(true, Stream);
		}
		return FReply::Handled();
	};
	auto Input = SNew(SEditableTextBox)
		.Style(&Style.Source)
		.MinDesiredWidth(0.0f)
		.Text(FText::FromString(StreamUrl.IsEmpty() ? VideoFilePath : StreamUrl))
		.HintText(LOCTEXT("SourceHint", "Local file path or RTSP / RTMP URL"))
		.AccessibleText(LOCTEXT("Source", "Media source"))
		.OnTextCommitted_Lambda([WeakWidget](const FText& Text, ETextCommit::Type Commit)
		{
			if (auto* Widget = WeakWidget.Get(); Widget && Commit == ETextCommit::OnEnter)
			{
				Widget->OpenInput(Text.ToString());
			}
		});

	const auto OpenSource = [WeakWidget, Input]
	{
		if (auto* Widget = WeakWidget.Get())
		{
			Widget->OpenInput(Input->GetText().ToString());
		}
		return FReply::Handled();
	};

	const auto GetPosition = [CurrentPlayer]
	{
		const auto* Current = CurrentPlayer();
		return Current && Current->GetDuration() > 0.0f
			? FMath::Clamp(Current->GetTime() / Current->GetDuration(), 0.0f, 1.0f) : 0.0f;
	};
	const auto Status = [CurrentPlayer] { return GetStatusText(CurrentPlayer()); };

	auto Transport = SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0)
		[
			SNew(SBox).MinDesiredWidth(78.0f)
			[
				SNew(SButton).ButtonStyle(&Style.Button).TextStyle(&Style.Label).HAlign(HAlign_Center)
				.IsEnabled_Lambda([CurrentPlayer, Input]
				{
					const auto* Current = CurrentPlayer();
					return CanOpenSource(Current) ? !Input->GetText().IsEmptyOrWhitespace() : Current->CanPause();
				})
				.Text_Lambda([CurrentPlayer]
				{
					const auto* Current = CurrentPlayer();
					if (CanOpenSource(Current))
					{
						return LOCTEXT("Play", "Play");
					}
					return Current->GetState() == ELBVLCState::Paused ? LOCTEXT("Resume", "Resume") : LOCTEXT("Pause", "Pause");
				})
				.OnClicked_Lambda([CurrentPlayer, OpenSource]
				{
					auto* Current = CurrentPlayer();
					if (CanOpenSource(Current))
					{
						return OpenSource();
					}
					Current->SetPaused(Current->GetState() != ELBVLCState::Paused);
					return FReply::Handled();
				})
			]
		]
		+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0)
		[
			SNew(SButton).ButtonStyle(&Style.Button).TextStyle(&Style.Label).Text(LOCTEXT("Replay", "Replay"))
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
		+ SHorizontalBox::Slot().AutoWidth()
		[
			SNew(SButton).ButtonStyle(&Style.Button).TextStyle(&Style.Label).Text(LOCTEXT("Stop", "Stop"))
			.OnClicked_Lambda([CurrentPlayer]
			{
				if (auto* Current = CurrentPlayer())
				{
					Current->Stop();
				}
				return FReply::Handled();
			})
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(10, 0, 0, 0)
		[
			SNew(STextBlock).TextStyle(&Style.Caption)
			.Text_Lambda([CurrentPlayer]
			{
				const auto* Current = CurrentPlayer();
				const float Duration = Current ? Current->GetDuration() : 0.0f;
				const FText Elapsed = FormatTime(Current ? Current->GetTime() : 0.0f);
				return FText::Format(LOCTEXT("TimeWithDuration", "{0} / {1}"),
					Elapsed, Duration > 0.0f ? FormatTime(Duration) : LOCTEXT("UnknownDuration", "--:--"));
			})
		];

	auto Options = SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0)
		[
			SNew(SCheckBox).Style(&Style.Toggle)
			.ToolTipText(LOCTEXT("HWNextSource", "Try hardware decoding on the next open or replay."))
			.IsChecked_Lambda([WeakWidget]
			{
				const auto* Widget = WeakWidget.Get();
				return Widget && Widget->bPreferHardwareDecoding ? ECheckBoxState::Checked : ECheckBoxState::Unchecked;
			})
			.OnCheckStateChanged_Lambda([WeakWidget](ECheckBoxState Checked)
			{
				if (auto* Widget = WeakWidget.Get())
				{
					Widget->SetPreferHardwareDecoding(Checked == ECheckBoxState::Checked);
				}
			})
			[ SNew(STextBlock).TextStyle(&Style.Label).Text(LOCTEXT("HWDecode", "HW decode")) ]
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 7, 0)
		[
			SNew(STextBlock).TextStyle(&Style.Caption)
			.Text_Lambda([CurrentPlayer]
			{
				const auto* Current = CurrentPlayer();
				const ELBVLCDecodeMode Mode = Current ? Current->GetDecodeMode() : ELBVLCDecodeMode::Unknown;
				if (Mode == ELBVLCDecodeMode::HardwareDXVA2)
				{
					return LOCTEXT("ActiveHWDecode", "DXVA2");
				}
				return Mode == ELBVLCDecodeMode::Software ? LOCTEXT("ActiveSWDecode", "Software") : FText::GetEmpty();
			})
		]
		+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0)
		[
			SNew(SCheckBox).Style(&Style.Toggle)
			.IsChecked_Lambda([CurrentPlayer, WeakWidget]
			{
				const auto* Current = CurrentPlayer();
				const auto* Widget = WeakWidget.Get();
				const bool bEnabled = Current ? Current->IsLooping() : (Widget && Widget->bLoop);
				return bEnabled ? ECheckBoxState::Checked : ECheckBoxState::Unchecked;
			})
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
			[ SNew(STextBlock).TextStyle(&Style.Label).Text(LOCTEXT("Loop", "Loop")) ]
		]
		+ SHorizontalBox::Slot().AutoWidth()
		[
			SNew(SCheckBox).Style(&Style.Toggle)
			.IsChecked_Lambda([CurrentPlayer, WeakWidget]
			{
				const auto* Current = CurrentPlayer();
				const auto* Widget = WeakWidget.Get();
				const bool bAudioMuted = Current ? Current->IsMuted() : (Widget && Widget->bMuted);
				return bAudioMuted ? ECheckBoxState::Checked : ECheckBoxState::Unchecked;
			})
			.OnCheckStateChanged_Lambda([WeakWidget](ECheckBoxState State)
			{
				if (auto* Widget = WeakWidget.Get())
				{
					Widget->SetMuted(State == ECheckBoxState::Checked);
				}
			})
			[ SNew(STextBlock).TextStyle(&Style.Label).Text(LOCTEXT("Mute", "Mute")) ]
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8, 0, 0, 0)
		[
			SNew(SBox).WidthOverride(82.0f).HeightOverride(27.0f)
			[
				SNew(SSlider).Style(&Style.Volume).IndentHandle(false).StepSize(0.05f)
					.AccessibleText(LOCTEXT("Volume", "Volume"))
					.ToolTipText(LOCTEXT("Volume", "Volume"))
					.Value_Lambda([CurrentPlayer, WeakWidget]
					{
						const auto* Current = CurrentPlayer();
					const auto* Widget = WeakWidget.Get();
					return Current ? Current->GetVolume() : (Widget ? Widget->Volume : 1.0f);
					})
					.OnValueChanged_Lambda([WeakWidget](float NewVolume)
					{
						if (auto* Widget = WeakWidget.Get())
						{
							Widget->SetVolume(NewVolume);
						}
					})
			]
		];

	return SNew(SBorder).BorderImage(&Style.Frame).Padding(1.0f).Clipping(EWidgetClipping::ClipToBounds)
	[
		SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(10, 9)
		[
			SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(6, 4)).Visibility_Lambda(MonitorOnly)
			+ SWrapBox::Slot().VAlign(VAlign_Center)
			[
				SNew(STextBlock).TextStyle(&Style.Caption).Text_Lambda([WeakWidget]
				{
					const auto* Widget = WeakWidget.Get();
					return Widget && Widget->MonitorSource ? Widget->MonitorSource->CameraName : FText::GetEmpty();
				})
			]
			+ SWrapBox::Slot().VAlign(VAlign_Center)
			[
				SNew(STextBlock).TextStyle(&Style.Caption).Text_Lambda([WeakWidget]
				{
					const auto* Widget = WeakWidget.Get();
					const auto Active = Widget ? Widget->GetActiveMonitorStream() : ELBVLCMonitorStream::None;
					switch (Active)
					{
					case ELBVLCMonitorStream::Main: return LOCTEXT("MonitorActiveMain", "主码流");
					case ELBVLCMonitorStream::Sub: return LOCTEXT("MonitorActiveSub", "子码流");
					default: return LOCTEXT("MonitorActiveNone", "无画面");
					}
				})
			]
			+ SWrapBox::Slot()
			[
				SNew(SButton).ButtonStyle(&Style.Button).TextStyle(&Style.Label)
					.Text(LOCTEXT("MonitorOverview", "宫格")).ToolTipText(LOCTEXT("MonitorOverviewTip", "请求子码流"))
					.OnClicked_Lambda([RequestMonitorStream] { return RequestMonitorStream(ELBVLCMonitorStream::Sub); })
			]
			+ SWrapBox::Slot()
			[
				SNew(SButton).ButtonStyle(&Style.Button).TextStyle(&Style.Label)
					.Text(LOCTEXT("MonitorDetail", "单路")).ToolTipText(LOCTEXT("MonitorDetailTip", "请求主码流"))
					.OnClicked_Lambda([RequestMonitorStream] { return RequestMonitorStream(ELBVLCMonitorStream::Main); })
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(10, 9)
		[
			SNew(SHorizontalBox).Visibility_Lambda(RegularOnly)
			+ SHorizontalBox::Slot().FillWidth(1.0f)[ Input ]
			+ SHorizontalBox::Slot().AutoWidth().Padding(7, 0, 0, 0)
			[
				SNew(SButton).ButtonStyle(&Style.Primary).TextStyle(&Style.Label)
					.Text(LOCTEXT("Open", "Open")).OnClicked_Lambda(OpenSource)
					.IsEnabled_Lambda([Input] { return !Input->GetText().IsEmptyOrWhitespace(); })
			]
		]
		+ SVerticalBox::Slot().FillHeight(1.0f)
		[
			SNew(SBorder).BorderImage(&Style.VideoMatte).Padding(0.0f).Clipping(EWidgetClipping::ClipToBounds)
			[
				SNew(SOverlay)
				+ SOverlay::Slot()[ Video ]
				+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(12.0f)
				[
					SNew(SBorder).BorderImage(&Style.StatusBackground).Padding(FMargin(9, 5))
					.Visibility_Lambda([Status]
					{
						return Status().IsEmpty() ? EVisibility::Collapsed : EVisibility::HitTestInvisible;
					})
					[ SNew(STextBlock).TextStyle(&Style.Caption).Text_Lambda(Status) ]
				]
			]
		]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SBox).HeightOverride(1.0f).Visibility_Lambda(RegularOnly)
			[ SNew(SImage).Image(&Style.Divider) ]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(10, 1)
		[
			SNew(SBox).HeightOverride(24.0f).Visibility_Lambda(RegularOnly)
			[
				SNew(SOverlay)
				+ SOverlay::Slot().VAlign(VAlign_Center).Padding(6, 0)
				[
					SNew(SBox).HeightOverride(4.0f).Visibility(EVisibility::HitTestInvisible)
					[
						SNew(SProgressBar).Style(&Style.Progress).BorderPadding(FVector2D::ZeroVector)
						.Percent_Lambda([GetPosition] { return TOptional<float>(GetPosition()); })
					]
				]
				+ SOverlay::Slot()
				[
					SNew(SSlider).Style(&Style.Timeline).IndentHandle(false)
					.AccessibleText(LOCTEXT("Position", "Playback position"))
					.IsEnabled_Lambda([CurrentPlayer]
					{
						const auto* Current = CurrentPlayer();
						return Current && Current->IsSeekable() && Current->GetDuration() > 0.0f;
					})
					.Value_Lambda(GetPosition)
					.OnValueChanged_Lambda([CurrentPlayer](float Position)
					{
						if (auto* Current = CurrentPlayer())
						{
							Current->Seek(Position * Current->GetDuration());
						}
					})
				]
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(10, 0, 10, 9)
		[
			SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(10, 5)).Visibility_Lambda(RegularOnly)
			+ SWrapBox::Slot()[ Transport ]
			+ SWrapBox::Slot().FillEmptySpace(true).HAlign(HAlign_Right)[ Options ]
		]
	];
}

#undef LOCTEXT_NAMESPACE
