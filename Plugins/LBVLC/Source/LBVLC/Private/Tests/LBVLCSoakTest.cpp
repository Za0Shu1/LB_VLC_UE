#if WITH_DEV_AUTOMATION_TESTS

#include "CoreGlobals.h"
#include "Engine/Texture2D.h"
#include "HAL/PlatformMemory.h"
#include "LBVLCDiagnostics.h"
#include "LBVLCPlayer.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Paths.h"
#include "RenderingThread.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
	class FLBVLCSoakExercise final : public IAutomationLatentCommand
	{
	public:
		FLBVLCSoakExercise(FAutomationTestBase& InTest, FString InPath, int32 InSeconds)
			: Test(InTest), Path(MoveTemp(InPath)), Seconds(InSeconds)
		{
		}

		bool Update() override
		{
			const double Now = FPlatformTime::Seconds();
			if (!Player)
			{
				Player.Reset(ULBVLCPlayer::CreatePlayer(nullptr));
				OpenedAt = Now;
				Player->OpenFile(Path);
				return false;
			}

			if (StopAt > 0.0)
			{
				if (Player->GetState() == ELBVLCState::Idle)
				{
					FlushRenderingCommands();
					Test.TestEqual(TEXT("长播后会话计数"), LBVLCDiagnostics::Sessions.Load(), 0);
					Test.TestEqual(TEXT("长播后帧缓冲字节数"), LBVLCDiagnostics::CpuFrameBytes.Load(), int64(0));
					Test.TestEqual(TEXT("长播后待上传数"), LBVLCDiagnostics::Uploads.Load(), 0);
					Test.AddInfo(FString::Printf(TEXT("LBVLC 停止耗时 %.1f ms"), (Now - StopAt) * 1000.0));
					return true;
				}
				if (Now - StopAt > 15.0)
				{
					Test.AddError(TEXT("长播后停止超时。"));
					return true;
				}
				return false;
			}

			if (Player->GetState() == ELBVLCState::Error || Player->GetState() == ELBVLCState::Ended)
			{
				Test.AddError(TEXT("长播途中提前结束或发生错误。"));
				Player->Stop();
				return true;
			}

			if (StartedAt == 0.0)
			{
				const UTexture2D* Texture = Player->GetVideoTexture();
				if (Texture)
				{
					Test.TestEqual(TEXT("长播纹理宽度"), Texture->GetSizeX(), 1920);
					Test.TestEqual(TEXT("长播纹理高度"), Texture->GetSizeY(), 1080);
					Test.AddInfo(FString::Printf(TEXT("LBVLC 首帧耗时 %.1f ms"), (Now - OpenedAt) * 1000.0));
					StartedAt = LastSampleAt = Now;
					LastSubmitted = LBVLCDiagnostics::SubmittedFrames.Load();
					LastPresented = LBVLCDiagnostics::PresentedFrames.Load();
					LastGameFrame = GFrameCounter;
				}
				else if (Now - OpenedAt > 15.0)
				{
					Test.AddError(TEXT("长播样本首帧超时。"));
					Player->Stop();
					return true;
				}
				return false;
			}

			const bool bComplete = Now - StartedAt >= Seconds;
			if (Now - LastSampleAt >= 10.0 || bComplete)
			{
				const int64 Submitted = LBVLCDiagnostics::SubmittedFrames.Load();
				const int64 Presented = LBVLCDiagnostics::PresentedFrames.Load();
				const FPlatformMemoryStats Memory = FPlatformMemory::GetStats();
				if (Now - LastSampleAt >= 1.0)
				{
					Test.TestTrue(TEXT("长播仍在提交画面"), Submitted > LastSubmitted);
				}
				Test.TestTrue(TEXT("长播队列保持有界"),
					LBVLCDiagnostics::DecodeBuffers.Load() == 1 && LBVLCDiagnostics::FrameSlots.Load() <= 3
					&& LBVLCDiagnostics::Uploads.Load() <= 2);
				Test.AddInfo(FString::Printf(
					TEXT("LBVLC 长播 %.1f 秒，UE %.1f fps，回调 %lld 帧，提交 %lld 帧（%.1f fps），CPU 帧缓冲 %.2f MiB，进程驻留 %.1f MiB"),
					Now - StartedAt, (GFrameCounter - LastGameFrame) / (Now - LastSampleAt),
					Presented - LastPresented, Submitted - LastSubmitted,
					(Submitted - LastSubmitted) / (Now - LastSampleAt),
					LBVLCDiagnostics::CpuFrameBytes.Load() / (1024.0 * 1024.0), Memory.UsedPhysical / (1024.0 * 1024.0)));
				LastSampleAt = Now;
				LastSubmitted = Submitted;
				LastPresented = Presented;
				LastGameFrame = GFrameCounter;
			}
			if (bComplete)
			{
				StopAt = Now;
				Player->Stop();
			}
			return false;
		}

	private:
		FAutomationTestBase& Test;
		FString Path;
		int32 Seconds;
		TStrongObjectPtr<ULBVLCPlayer> Player;
		double OpenedAt = 0.0;
		double StartedAt = 0.0;
		double LastSampleAt = 0.0;
		double StopAt = 0.0;
		int64 LastSubmitted = 0;
		int64 LastPresented = 0;
		uint64 LastGameFrame = 0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLBVLCSoakTest, "LBVLC.Playback.Soak",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FLBVLCSoakTest::RunTest(const FString& Parameters)
{
	FString Directory = FPaths::ProjectSavedDir() / TEXT("LBVLC/TestMedia");
	FParse::Value(FCommandLine::Get(), TEXT("LBVLCFixtureDir="), Directory);
	int32 Seconds = 0;
	int32 Fps = 30;
	if (!FParse::Value(FCommandLine::Get(), TEXT("LBVLCSoakSeconds="), Seconds))
	{
		AddInfo(TEXT("使用 -LBVLCSoakSeconds=<秒数> 启用长播测试。"));
		return true;
	}
	FParse::Value(FCommandLine::Get(), TEXT("LBVLCSoakFps="), Fps);
	const FString Path = Directory / FString::Printf(TEXT("soak-%d.mp4"), Fps);
	if (Seconds < 10 || (Fps != 30 && Fps != 60) || !FPaths::FileExists(Path))
	{
		AddError(TEXT("请使用 New-LBVLCFixtures.ps1 生成对应时长和帧率的长播样本。"));
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FLBVLCSoakExercise(*this, Path, Seconds));
	return true;
}

#endif
