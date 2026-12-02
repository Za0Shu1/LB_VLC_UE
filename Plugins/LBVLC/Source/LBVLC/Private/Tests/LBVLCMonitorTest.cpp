#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Algo/AllOf.h"
#include "Editor.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HAL/PlatformProcess.h"
#include "LBVLCDiagnostics.h"
#include "LBVLCMonitor.h"
#include "LBVLCVideoWidget.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Paths.h"
#include "RenderingThread.h"
#include "Tests/AutomationEditorCommon.h"
#include "UObject/StrongObjectPtr.h"
#include "Widgets/SWidget.h"

namespace
{
	struct FLBVLCMonitorFixture
	{
		FString FFmpeg;
		FString Directory;
		FString MainUrl;
		FString SubUrl;
		FString StallUrl;
	};

	class FLBVLCMonitorExercise final : public IAutomationLatentCommand
	{
	public:
		FLBVLCMonitorExercise(FAutomationTestBase& InTest, FLBVLCMonitorFixture InFixture)
			: Test(InTest), Fixture(MoveTemp(InFixture))
		{
		}

		~FLBVLCMonitorExercise()
		{
			StopPublisher(MainPublisher);
			StopPublisher(SubPublisher);
		}

		bool Update() override
		{
			const double Now = FPlatformTime::Seconds();
			if (Phase == EPhase::Start)
			{
				if (!StartPublisher(MainPublisher, TEXT("soak-segment-30.mp4"), Fixture.MainUrl)
					|| !StartPublisher(SubPublisher, TEXT("blue.mp4"), Fixture.SubUrl)
					|| !FAutomationEditorCommonUtils::CreateNewMap())
				{
					Test.AddError(TEXT("无法启动本机监控流或创建 PIE 测试关卡。"));
					return true;
				}
				FStartPIECommand(false).Update();
				Advance(EPhase::CreateWidgets);
				return false;
			}
			if (Now >= Deadline)
			{
				Test.AddError(FString::Printf(TEXT("监控流阶段 %d 超时。活跃会话 %d，当前码流 %d。"),
					int32(Phase), LBVLCDiagnostics::Sessions.Load(),
					Widgets.IsEmpty() ? -1 : int32(Widgets[0]->GetActiveMonitorStream())));
				EndPIE();
				return true;
			}
			if (Phase == EPhase::Finish)
			{
				if (!GEditor->PlayWorld && LBVLCDiagnostics::Sessions.Load() == 0)
				{
					FlushRenderingCommands();
					Test.TestEqual(TEXT("退出后 CPU 帧缓冲归零"), LBVLCDiagnostics::CpuFrameBytes.Load(), int64(0));
					Test.TestEqual(TEXT("退出后在途上传归零"), LBVLCDiagnostics::Uploads.Load(), 0);
					return true;
				}
				return false;
			}
			if (Phase == EPhase::CreateWidgets)
			{
				if (UWorld* World = GEditor->PlayWorld)
				{
					if (!CreateWidgets(*World))
					{
						EndPIE();
						return true;
					}
					Advance(EPhase::Grid);
				}
				return false;
			}

			const auto Main = ELBVLCMonitorStream::Main;
			const auto Sub = ELBVLCMonitorStream::Sub;
			const auto None = ELBVLCMonitorStream::None;
			auto* Camera = Widgets[0].Get();
			auto* Player = Camera->GetPlayer();
			switch (Phase)
			{
			case EPhase::Grid:
				if (AllGridStreamsReady())
				{
					Test.TestEqual(TEXT("四宫格有四个活跃会话"), LBVLCDiagnostics::Sessions.Load(), 4);
					UWorld* World = GEditor->PlayWorld;
					DisplayActor = World->SpawnActor<AActor>();
					if (!DisplayActor.IsValid())
					{
						Test.AddError(TEXT("无法建立场景材质的显示端。"));
						EndPIE();
						return true;
					}
					Session.Reset(World->GetSubsystem<ULBVLCMonitorSubsystem>()->AcquireMonitor(
						Camera->MonitorSource, DisplayActor.Get(), Main, true));
					if (!Test.TestNotNull(TEXT("场景显示端获取共享会话"), Session.Get()))
					{
						EndPIE();
						return true;
					}
					Test.TestTrue(TEXT("UMG 和场景显示端共用播放器"), Session->GetPlayer() == Player);
					Player->Stop();
					Player->OpenStream(Fixture.StallUrl, {});
					Test.TestTrue(TEXT("直接控制共享播放器不会撤下当前画面"), HasStream(*Camera, Sub));
					Advance(EPhase::Main);
				}
				break;
			case EPhase::Main:
				if (HasStream(*Camera, Main) && LBVLCDiagnostics::Sessions.Load() == 4)
				{
					Test.TestEqual(TEXT("请求主码流仍只有四个会话"), LBVLCDiagnostics::Sessions.Load(), 4);
					Camera->SetVisibility(ESlateVisibility::Collapsed);
					Advance(EPhase::OtherView);
				}
				break;
			case EPhase::OtherView:
				if (Now - PhaseAt >= 1.0)
				{
					Test.TestTrue(TEXT("宫格隐藏时场景显示端仍使用主码流"), HasStream(*Camera, Main));
					Camera->SetVisibility(ESlateVisibility::Visible);
					Session->ReleaseView(DisplayActor.Get());
					Advance(EPhase::BackToGrid);
				}
				break;
			case EPhase::BackToGrid:
				if (AllGridStreamsReady())
				{
					Test.TestTrue(TEXT("运行时更新主码流地址"), Camera->MonitorSource->SetRuntimeStreamUrls(Fixture.StallUrl, Fixture.SubUrl));
					Camera->SetMonitorView(true, Main);
					Advance(EPhase::SwitchFallback);
				}
				break;
			case EPhase::SwitchFallback:
				if (!Test.TestTrue(TEXT("探测失败地址期间子码流持续出画"), HasStream(*Camera, Sub)))
				{
					EndPIE();
					return true;
				}
				if (Now - PhaseAt >= 4.0)
				{
					StopPublisher(MainPublisher);
					Test.TestTrue(TEXT("运行时还原主码流地址"), Camera->MonitorSource->SetRuntimeStreamUrls(Fixture.MainUrl, Fixture.SubUrl));
					Advance(EPhase::MainOffline);
				}
				break;
			case EPhase::MainOffline:
				if (!Test.TestTrue(TEXT("原主地址离线时子码流持续出画"), HasStream(*Camera, Sub)))
				{
					EndPIE();
					return true;
				}
				if (Now - PhaseAt >= 4.0)
				{
					if (!StartPublisher(MainPublisher, TEXT("soak-segment-30.mp4"), Fixture.MainUrl))
					{
						Test.AddError(TEXT("原主地址推流启动失败。"));
						EndPIE();
						return true;
					}
					Advance(EPhase::RestoredConfig);
				}
				break;
			case EPhase::RestoredConfig:
				if (HasStream(*Camera, Main))
				{
					Test.AddInfo(TEXT("保持原 URL 和视图时自动切回主码流。"));
					SimulateDisconnect();
				}
				else if (!Test.TestTrue(TEXT("主码流重新上线到切换完成期间子码流持续出画"), HasStream(*Camera, Sub)))
				{
					EndPIE();
					return true;
				}
				break;
			case EPhase::Disconnected:
				if (Player->GetState() == ELBVLCState::Reconnecting)
				{
					Test.TestTrue(TEXT("单路断流时其他监控画面仍播放"), HasStream(*Widgets[1], Sub)
						&& HasStream(*Widgets[2], Sub) && HasStream(*Widgets[3], Sub));
					if (!StartPublisher(MainPublisher, TEXT("soak-segment-30.mp4"), Fixture.MainUrl))
					{
						Test.AddError(TEXT("主码流推流恢复失败。"));
						EndPIE();
						return true;
					}
					Advance(EPhase::Reconnected);
				}
				break;
			case EPhase::Reconnected:
				if (HasStream(*Camera, Main))
				{
					Test.AddInfo(FString::Printf(TEXT("第 %d 次独立断流恢复出画。"), Outages));
					if (Outages < 4)
					{
						Advance(EPhase::BetweenOutages);
					}
					else
					{
						Camera->SetMonitorView(false, Main);
						Widgets[1]->SetMonitorView(false, Sub);
						Advance(EPhase::WaitingForRelease);
					}
				}
				break;
			case EPhase::BetweenOutages:
				if (Now - PhaseAt >= 1.0)
				{
					SimulateDisconnect();
				}
				break;
			case EPhase::WaitingForRelease:
				Test.TestTrue(TEXT("配置释放延时期间仍显示当前画面"), HasStream(*Camera, Main));
				Advance(EPhase::Hidden);
				break;
			case EPhase::Hidden:
				if (Player->GetState() == ELBVLCState::Idle && LBVLCDiagnostics::Sessions.Load() == 3)
				{
					Test.TestTrue(TEXT("默认保持连接的隐藏控件继续接收子码流"), HasStream(*Widgets[1], Sub));
					Test.TestTrue(TEXT("延时释放后无活动码流"), Camera->GetActiveMonitorStream() == None);
					Camera->SetMonitorView(true, Sub);
					Widgets[1]->SetMonitorView(true, Sub);
					Advance(EPhase::Resumed);
				}
				break;
			case EPhase::Resumed:
				if (AllGridStreamsReady())
				{
					Test.TestEqual(TEXT("显示端返回后重开子码流"), LBVLCDiagnostics::Sessions.Load(), 4);
					Test.TestTrue(TEXT("运行时配置仅子码流"), Widgets[2]->MonitorSource->SetRuntimeStreamUrls(FString(), Fixture.SubUrl));
					Widgets[2]->SetMonitorView(true, Main);
					Test.TestTrue(TEXT("运行时配置仅主码流"), Widgets[3]->MonitorSource->SetRuntimeStreamUrls(Fixture.MainUrl, FString()));
					Advance(EPhase::SingleUrl);
				}
				break;
			case EPhase::SingleUrl:
				if (HasStream(*Widgets[2], Sub) && HasStream(*Widgets[3], Main))
				{
					Camera->MonitorSource->StreamOptions.MaxReconnectAttempts = 1;
					// A same-host path change in letter case must invalidate the old stream too.
					const int32 PathStart = Fixture.SubUrl.Find(TEXT("/"), ESearchCase::CaseSensitive, ESearchDir::FromStart,
						Fixture.SubUrl.Find(TEXT("://")) + 3);
					const FString CaseChangedSubUrl = PathStart == INDEX_NONE ? Fixture.SubUrl
						: Fixture.SubUrl.Left(PathStart) + Fixture.SubUrl.Mid(PathStart).ToUpper();
					const FString ReplacementSubUrl = Fixture.SubUrl.Equals(CaseChangedSubUrl)
						? Fixture.StallUrl + TEXT("-sub") : CaseChangedSubUrl;
					Test.TestTrue(TEXT("同时替换两条地址"), Camera->MonitorSource->SetRuntimeStreamUrls(Fixture.StallUrl, ReplacementSubUrl));
					Test.TestNull(TEXT("地址更新同步清除共享播放器的旧纹理"), Session->GetPlayer()->GetVideoTexture());
					Advance(EPhase::ReplacementOffline);
				}
				break;
			case EPhase::ReplacementOffline:
				if (!Test.TestNull(TEXT("两个新地址离线时旧摄像头不能重新出画"), Player->GetVideoTexture()))
				{
					EndPIE();
					return true;
				}
				if (Player->GetState() == ELBVLCState::Reconnecting)
				{
					bReplacementRetried = true;
				}
				if (Player->GetState() == ELBVLCState::Error)
				{
					Test.TestTrue(TEXT("新地址持续离线时重试一次后停在 Error"), bReplacementRetried);
					Advance(EPhase::ExitDuringConnect);
					Test.TestTrue(TEXT("换到第二个无响应地址以验证打开中退出"), Camera->MonitorSource->SetRuntimeStreamUrls(Fixture.StallUrl, Fixture.StallUrl + TEXT("-exit")));
				}
				break;
			case EPhase::ExitDuringConnect:
				if (Now - PhaseAt >= 0.5 && LBVLCDiagnostics::Sessions.Load() == 4
					&& (Player->GetState() == ELBVLCState::Opening || Player->GetState() == ELBVLCState::Buffering))
				{
					Test.AddInfo(TEXT("断流恢复、整体换源和离屏恢复验证结束，开始验证网络连接中退出 PIE。"));
					EndPIE();
					Advance(EPhase::Finish);
				}
				break;
			default:
				break;
			}
			return false;
		}

	private:
		enum class EPhase
		{
			Start, CreateWidgets, Grid, Main, OtherView, BackToGrid, SwitchFallback, MainOffline, RestoredConfig,
			Disconnected, Reconnected, BetweenOutages, WaitingForRelease, Hidden, Resumed, SingleUrl,
			ReplacementOffline, ExitDuringConnect, Finish
		};

		void SimulateDisconnect()
		{
			StopPublisher(MainPublisher);
			++Outages;
			Advance(EPhase::Disconnected);
		}

		void Advance(EPhase Next)
		{
			Phase = Next;
			PhaseAt = FPlatformTime::Seconds();
			Deadline = PhaseAt + 25.0;
		}

		bool CreateWidgets(UWorld& World)
		{
			Test.TestNull(TEXT("两个地址均为空时拒绝创建"), ULBVLCMonitorSource::CreateRuntimeMonitorSource(
				&World, FText::GetEmpty(), FString(), FString()));
			for (int32 Index = 0; Index < 4; ++Index)
			{
				auto* Settings = NewObject<ULBVLCMonitorSource>(&World);
				Settings->MainUrl = Fixture.MainUrl;
				Settings->SubUrl = Fixture.SubUrl;
				Settings->StreamOptions.TimeoutSeconds = 3.0f;
				Settings->StreamOptions.NetworkCachingMs = 250;
				Settings->StreamOptions.ReconnectDelaySeconds = 1.5f;
				Settings->bReleaseWhenHidden = Index == 0;
				Settings->HiddenReleaseDelaySeconds = 0.7f;
				auto* Source = Settings;
				if (Index != 1)
				{
					Source = ULBVLCMonitorSource::CreateRuntimeMonitorSource(&World, FText::FromString(TEXT("测试摄像头")),
						Fixture.MainUrl, Fixture.SubUrl, Settings);
					if (!Test.TestNotNull(TEXT("创建运行时片源"), Source))
					{
						return false;
					}
					Test.TestTrue(TEXT("运行时片源标记为临时对象"), Source->HasAnyFlags(RF_Transient));
					Test.TestFalse(TEXT("任意地址非法时拒绝整组更新"),
						Source->SetRuntimeStreamUrls(Fixture.SubUrl, TEXT("http://127.0.0.1/invalid")));
					Test.TestEqual(TEXT("非法更新保留主码流地址"), Source->MainUrl, Fixture.MainUrl);
					Test.TestEqual(TEXT("非法更新保留子码流地址"), Source->SubUrl, Fixture.SubUrl);
				}
				Test.TestFalse(TEXT("运行时更新接口保护编辑器资产"), Settings->SetRuntimeStreamUrls(Fixture.SubUrl, Fixture.MainUrl));
				auto* Widget = NewObject<ULBVLCVideoWidget>(&World);
				Widget->bShowPlaybackControls = Index == 0;
				Widget->MonitorSource = Source;
				Widget->bAutoPlay = true;
				Widgets.Emplace(Widget);
				SlateWidgets.Add(Widget->TakeWidget());
			}
			return true;
		}

		static bool HasStream(ULBVLCPlayerWidget& Widget, ELBVLCMonitorStream Wanted)
		{
			if (Widget.GetActiveMonitorStream() != Wanted)
			{
				return false;
			}
			// 低分辨率子码流和高分辨率主码流有可区分的实际纹理尺寸。
			const auto* Texture = Widget.GetPlayer()->GetVideoTexture();
			return Wanted == ELBVLCMonitorStream::Main ? Texture->GetSizeX() > 1000 : Texture->GetSizeX() <= 640;
		}

		bool AllGridStreamsReady() const
		{
			return Widgets.Num() == 4 && Algo::AllOf(Widgets, [](const auto& Widget)
			{
				return HasStream(*Widget, ELBVLCMonitorStream::Sub);
			});
		}

		bool StartPublisher(FProcHandle& Publisher, const TCHAR* FileName, const FString& Url)
		{
			const FString Path = Fixture.Directory / FileName;
			const FString Arguments = FString::Printf(TEXT("-hide_banner -loglevel error -nostdin -re -stream_loop -1 -i \"%s\" -c copy -f rtsp -rtsp_transport tcp \"%s\""),
				*Path, *Url);
			Publisher = FPlatformProcess::CreateProc(*Fixture.FFmpeg, *Arguments, false, true, true, nullptr, 0, nullptr, nullptr);
			return Publisher.IsValid();
		}

		static void StopPublisher(FProcHandle& Publisher)
		{
			if (Publisher.IsValid())
			{
				FPlatformProcess::TerminateProc(Publisher);
				FPlatformProcess::WaitForProc(Publisher);
				FPlatformProcess::CloseProc(Publisher);
				Publisher.Reset();
			}
		}

		void EndPIE()
		{
			SlateWidgets.Reset();
			Widgets.Reset();
			Session.Reset();
			if (GEditor->PlayWorld)
			{
				GEditor->RequestEndPlayMap();
			}
		}

		FAutomationTestBase& Test;
		FLBVLCMonitorFixture Fixture;
		TArray<TStrongObjectPtr<ULBVLCPlayerWidget>> Widgets;
		TArray<TSharedPtr<SWidget>> SlateWidgets;
		TStrongObjectPtr<ULBVLCMonitorSession> Session;
		TWeakObjectPtr<AActor> DisplayActor;
		FProcHandle MainPublisher;
		FProcHandle SubPublisher;
		int32 Outages = 0;
		bool bReplacementRetried = false;
		EPhase Phase = EPhase::Start;
		double PhaseAt = 0.0;
		double Deadline = 0.0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLBVLCMonitorTest, "LBVLC.Playback.Monitor",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FLBVLCMonitorTest::RunTest(const FString& Parameters)
{
	const TCHAR* CommandLine = FCommandLine::Get();
	if (!FApp::IsUnattended() || !FParse::Param(CommandLine, TEXT("LBVLCExerciseMonitor")))
	{
		AddInfo(TEXT("使用 -unattended -LBVLCExerciseMonitor 在专用编辑器进程中启用此测试。"));
		return true;
	}
	FLBVLCMonitorFixture Fixture;
	Fixture.Directory = FPaths::ProjectSavedDir() / TEXT("LBVLC/TestMedia");
	FParse::Value(CommandLine, TEXT("LBVLCFixtureDir="), Fixture.Directory);
	Fixture.Directory = FPaths::ConvertRelativePathToFull(Fixture.Directory);
	FParse::Value(CommandLine, TEXT("LBVLCFFmpeg="), Fixture.FFmpeg);
	FParse::Value(CommandLine, TEXT("LBVLCMonitorMain="), Fixture.MainUrl);
	FParse::Value(CommandLine, TEXT("LBVLCMonitorSub="), Fixture.SubUrl);
	FParse::Value(CommandLine, TEXT("LBVLCStallUrl="), Fixture.StallUrl);
	if (Fixture.MainUrl.IsEmpty() || Fixture.SubUrl.IsEmpty() || Fixture.MainUrl.Equals(Fixture.SubUrl)
		|| Fixture.StallUrl.IsEmpty() || !FPaths::FileExists(Fixture.FFmpeg)
		|| !FPaths::FileExists(Fixture.Directory / TEXT("blue.mp4"))
		|| !FPaths::FileExists(Fixture.Directory / TEXT("soak-segment-30.mp4")))
	{
		AddError(TEXT("监控测试需要 FFmpeg、两条本机 RTSP 地址、无响应地址和两种分辨率的测试样片。"));
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FLBVLCMonitorExercise(*this, MoveTemp(Fixture)));
	return true;
}

#endif
