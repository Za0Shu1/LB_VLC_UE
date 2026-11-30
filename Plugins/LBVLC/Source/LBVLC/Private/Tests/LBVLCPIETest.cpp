#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Editor.h"
#include "Engine/World.h"
#include "LBVLCDiagnostics.h"
#include "LBVLCPlayer.h"
#include "LBVLCVideoWidget.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Paths.h"
#include "RenderingThread.h"
#include "Tests/AutomationEditorCommon.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
	class FLBVLCPIEExercise final : public IAutomationLatentCommand
	{
	public:
		explicit FLBVLCPIEExercise(FAutomationTestBase& InTest)
			: Test(InTest)
		{
		}

		bool Update() override
		{
			if (Deadline == 0.0)
			{
				if (!FAutomationEditorCommonUtils::CreateNewMap())
				{
					Test.AddError(TEXT("无法建立临时 PIE 测试关卡。"));
					return true;
				}
				StartPIE();
				return false;
			}

			if (!bEnding && !Widget && GEditor->PlayWorld)
			{
				Widget.Reset(NewObject<ULBVLCVideoWidget>(GEditor->PlayWorld));
				Widget->VideoFilePath = TEXT("Saved/LBVLC/TestMedia/blue.mp4");
				Widget->bAutoPlay = true;
				Widget->bShowPlaybackControls = true;
				Slate = Widget->TakeWidget();
			}
			ULBVLCPlayer* Player = Widget ? Widget->GetPlayer() : nullptr;
			if (Player && !bEnding && Player->GetVideoTexture())
			{
				bEnding = true;
				// 强引用只保留到发出退出请求，避免测试本身阻止 PIE 世界回收。
				Slate.Reset();
				Widget.Reset();
				Player = nullptr;
				GEditor->RequestEndPlayMap();
			}
			if (bEnding && !GEditor->PlayWorld && LBVLCDiagnostics::Sessions.Load() == 0)
			{
				FlushRenderingCommands();
				if (LBVLCDiagnostics::CpuFrameBytes.Load() == 0 && LBVLCDiagnostics::Uploads.Load() == 0)
				{
					if (++Cycles == 20)
					{
						Test.AddInfo(TEXT("UMG 控件在 PIE 中自动播放并退出，共 20 轮。"));
						return true;
					}
					StartPIE();
				}
			}
			if (FPlatformTime::Seconds() >= Deadline || (Player && Player->GetState() == ELBVLCState::Error))
			{
				Test.AddError(FString::Printf(TEXT("PIE 回归在第 %d 轮失败，已请求退出：%d。"), Cycles + 1, bEnding));
				if (GEditor->PlayWorld)
				{
					GEditor->RequestEndPlayMap();
				}
				return true;
			}
			return false;
		}

	private:
		void StartPIE()
		{
			bEnding = false;
			Deadline = FPlatformTime::Seconds() + 25.0;
			FStartPIECommand(false).Update();
		}

		FAutomationTestBase& Test;
		TStrongObjectPtr<ULBVLCVideoWidget> Widget;
		TSharedPtr<SWidget> Slate;
		int32 Cycles = 0;
		double Deadline = 0.0;
		bool bEnding = false;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLBVLCPIETest, "LBVLC.Playback.PIE",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FLBVLCPIETest::RunTest(const FString& Parameters)
{
	if (!FApp::IsUnattended() || !FParse::Param(FCommandLine::Get(), TEXT("LBVLCExercisePIE")))
	{
		AddInfo(TEXT("使用 -unattended -LBVLCExercisePIE 在专用编辑器进程中启用此测试。"));
		return true;
	}
	if (!FPaths::FileExists(FPaths::ProjectSavedDir() / TEXT("LBVLC/TestMedia/blue.mp4")))
	{
		AddError(TEXT("PIE 回归需要在专用无人值守编辑器进程中运行，并预先生成测试视频。"));
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FLBVLCPIEExercise(*this));
	return true;
}

#endif
