#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

#include "Editor.h"
#include "Engine/Texture2D.h"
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
#include "Widgets/SWidget.h"

namespace
{
	class FLBVLCPIEExercise final : public IAutomationLatentCommand
	{
	public:
		explicit FLBVLCPIEExercise(FAutomationTestBase& InTest, bool bInExpectDXVA2)
			: Test(InTest), bExpectDXVA2(bInExpectDXVA2)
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
				if (Cycles % 2 == 0)
				{
					auto* WithControls = NewObject<ULBVLCVideoWidget>(GEditor->PlayWorld);
					WithControls->bShowPlaybackControls = true;
					Widget.Reset(WithControls);
				}
				else
				{
					Widget.Reset(NewObject<ULBVLCPlayerWidget>(GEditor->PlayWorld));
					Widget->VideoLimits.MaxOutputResolution = FIntPoint(320, 240);
				}
				Widget->VideoFilePath = TEXT("Saved/LBVLC/TestMedia/blue.mp4");
				Widget->bAutoPlay = true;
				Widget->bPreferHardwareDecoding = bExpectDXVA2;
				Slate = Widget->TakeWidget();
				if (Cycles % 2 != 0)
				{
					Test.TestEqual(TEXT("The video-only widget uses the aspect-fit surface"), Slate->GetType(), FName(TEXT("SScaleBox")));
				}
			}
			ULBVLCPlayer* Player = Widget ? Widget->GetPlayer() : nullptr;
			if (Player && !bEnding && Player->GetVideoTexture())
			{
				Test.TestEqual(TEXT("UMG 自动播放实际采用的解码模式"), Player->GetDecodeMode(),
					bExpectDXVA2 ? ELBVLCDecodeMode::HardwareDXVA2 : ELBVLCDecodeMode::Software);
				if (Cycles % 2 != 0)
				{
					Test.TestEqual(TEXT("The video-only widget applies its width limit"), Player->GetVideoTexture()->GetSizeX(), 320);
					Test.TestEqual(TEXT("Downscaling preserves the source aspect ratio"), Player->GetVideoTexture()->GetSizeY(), 180);
				}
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
						Test.AddInfo(TEXT("带控制栏和纯画面的 UMG 控件各通过 10 轮 PIE 自动播放与退出。"));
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
		TStrongObjectPtr<ULBVLCPlayerWidget> Widget;
		TSharedPtr<SWidget> Slate;
		int32 Cycles = 0;
		double Deadline = 0.0;
		bool bEnding = false;
		bool bExpectDXVA2;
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
	ADD_LATENT_AUTOMATION_COMMAND(FLBVLCPIEExercise(*this, FParse::Param(FCommandLine::Get(), TEXT("LBVLCExpectDXVA2"))));
	return true;
}

#endif
