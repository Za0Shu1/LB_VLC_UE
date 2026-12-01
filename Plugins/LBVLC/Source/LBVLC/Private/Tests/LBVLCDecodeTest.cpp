#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Texture2D.h"
#include "LBVLCDiagnostics.h"
#include "LBVLCPlayer.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Paths.h"
#include "RenderingThread.h"
#include "UObject/StrongObjectPtr.h"

#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#endif

namespace
{
	class FLBVLCDecodeExercise final : public IAutomationLatentCommand
	{
	public:
		FLBVLCDecodeExercise(FAutomationTestBase& InTest, FString InCompatible, FString InSoftwareOnly, bool bExpectHardware)
			: Test(InTest), Compatible(MoveTemp(InCompatible)), SoftwareOnly(MoveTemp(InSoftwareOnly)),
			ExpectedPreferredMode(bExpectHardware ? ELBVLCDecodeMode::HardwareDXVA2 : ELBVLCDecodeMode::Software)
		{
		}

		bool Update() override
		{
			if (!Player)
			{
				Player.Reset(ULBVLCPlayer::CreatePlayer(nullptr));
				Player->SetMuted(true);
				Open(Compatible, false);
				return false;
			}
			const auto State = Player->GetState();
			if (State == ELBVLCState::Error || FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(FString::Printf(TEXT("解码路径测试失败，阶段 %d，状态 %d，错误 %d。"),
					Phase, int32(State), int32(Player->GetLastError())));
				Player->Stop();
				return true;
			}
			if (Phase == 4 && State == ELBVLCState::Idle)
			{
				FlushRenderingCommands();
				Test.TestEqual(TEXT("切换解码路径后释放所有会话"), LBVLCDiagnostics::Sessions.Load(), 0);
				Test.TestEqual(TEXT("切换解码路径后释放帧缓冲"), LBVLCDiagnostics::CpuFrameBytes.Load(), int64(0));
				return true;
			}
			if (Phase > 3 || !Player->GetVideoTexture())
			{
				return false;
			}
			const auto Mode = Player->GetDecodeMode();
			switch (Phase)
			{
			case 1:
				Test.TestEqual(TEXT("默认路径实际输出软解画面"), Mode, ELBVLCDecodeMode::Software);
				Open(Compatible, true);
				break;
			case 2:
				Test.TestEqual(TEXT("硬解优先的实际解码路径"), Mode, ExpectedPreferredMode);
				Open(SoftwareOnly, true);
				break;
			case 3:
				Test.TestEqual(TEXT("不支持的 H.264 4:4:4 回退后仍然出画"), Mode, ELBVLCDecodeMode::Software);
				++Phase;
				Deadline = FPlatformTime::Seconds() + 15.0;
				Player->Stop();
				break;
			}
			return false;
		}

	private:
		void Open(const FString& Source, bool bHardware)
		{
			++Phase;
			Deadline = FPlatformTime::Seconds() + 25.0;
			Player->SetPreferHardwareDecoding(bHardware);
			Player->OpenFile(Source);
		}

		FAutomationTestBase& Test;
		FString Compatible;
		FString SoftwareOnly;
		ELBVLCDecodeMode ExpectedPreferredMode;
		TStrongObjectPtr<ULBVLCPlayer> Player;
		int32 Phase = 0;
		double Deadline = 0.0;
	};

#if PLATFORM_WINDOWS
	class FLBVLCDecodeLoad final : public IAutomationLatentCommand
	{
	public:
		FLBVLCDecodeLoad(FAutomationTestBase& InTest, const FString& InPath, int32 InCount, bool bInHardware)
			: Test(InTest), Path(InPath), Count(InCount), bHardware(bInHardware)
		{
		}

		bool Update() override
		{
			const double Now = FPlatformTime::Seconds();
			if (Players.IsEmpty())
			{
				OpenedAt = Now;
				for (int32 Index = 0; Index < Count; ++Index)
				{
					ULBVLCPlayer* Player = ULBVLCPlayer::CreatePlayer(nullptr);
					Players.Emplace(Player);
					Player->SetMuted(true);
					Player->SetPreferHardwareDecoding(bHardware);
					Player->OpenFile(Path);
				}
				return false;
			}
			if (StoppedAt > 0.0)
			{
				if (Players.ContainsByPredicate([](const auto& Player) { return Player->GetState() != ELBVLCState::Idle; }))
				{
					if (Now - StoppedAt < 15.0)
					{
						return false;
					}
					Test.AddError(TEXT("多路播放器停止超时。"));
				}
				FlushRenderingCommands();
				Test.TestEqual(TEXT("多路停止后会话数"), LBVLCDiagnostics::Sessions.Load(), 0);
				Test.TestEqual(TEXT("多路停止后 CPU 帧缓冲"), LBVLCDiagnostics::CpuFrameBytes.Load(), int64(0));
				return true;
			}

			int32 Ready = 0;
			int32 HardwareCount = 0;
			for (const auto& Player : Players)
			{
				if (Player->GetState() == ELBVLCState::Error || Player->GetState() == ELBVLCState::Ended)
				{
					Test.AddError(FString::Printf(TEXT("%d 路播放过程中发生错误或提前结束。"), Count));
					Stop(Now);
					return false;
				}
				Ready += Player->GetVideoTexture() && Player->GetDecodeMode() != ELBVLCDecodeMode::Unknown;
				HardwareCount += Player->GetDecodeMode() == ELBVLCDecodeMode::HardwareDXVA2;
			}

			if (StartedAt == 0.0)
			{
				if (Ready == Count)
				{
					StartedAt = Now;
					StartedCpu = ProcessCpuSeconds();
					StartedFrames = LBVLCDiagnostics::SubmittedFrames.Load();
				}
				else if (Now - OpenedAt >= 15.0)
				{
					Test.AddError(FString::Printf(TEXT("%d 路中只有 %d 路成功输出首帧。"), Count, Ready));
					Stop(Now);
				}
			}
			else if (Now - StartedAt >= 6.0)
			{
				const double Seconds = Now - StartedAt;
				const double CpuCores = (ProcessCpuSeconds() - StartedCpu) / Seconds;
				const double Fps = (LBVLCDiagnostics::SubmittedFrames.Load() - StartedFrames) / Seconds;
				Test.TestTrue(TEXT("多路播放持续提交纹理"), Fps >= Count);
				Test.TestTrue(TEXT("仅在请求硬解时出现 DXVA2"), bHardware ? HardwareCount > 0 : HardwareCount == 0);
				Test.AddInfo(FString::Printf(
					TEXT("LBVLC DecodeLoad streams=%d preferHW=%d actualHW=%d uploadedFPS=%.1f processCPUCores=%.2f cpuFrameMiB=%.1f"),
					Count, bHardware, HardwareCount, Fps, CpuCores, LBVLCDiagnostics::CpuFrameBytes.Load() / (1024.0 * 1024.0)));
				Stop(Now);
			}
			return false;
		}

	private:
		static double ProcessCpuSeconds()
		{
			FILETIME Created{}, Exited{}, Kernel{}, User{};
			GetProcessTimes(GetCurrentProcess(), &Created, &Exited, &Kernel, &User);
			const uint64 KernelTicks = (uint64(Kernel.dwHighDateTime) << 32) | Kernel.dwLowDateTime;
			const uint64 UserTicks = (uint64(User.dwHighDateTime) << 32) | User.dwLowDateTime;
			return (KernelTicks + UserTicks) / 10000000.0;
		}

		void Stop(double Now)
		{
			StoppedAt = Now;
			for (const auto& Player : Players)
			{
				Player->Stop();
			}
		}

		FAutomationTestBase& Test;
		FString Path;
		TArray<TStrongObjectPtr<ULBVLCPlayer>> Players;
		const int32 Count;
		const bool bHardware;
		double OpenedAt = 0.0;
		double StartedAt = 0.0;
		double StartedCpu = 0.0;
		double StoppedAt = 0.0;
		int64 StartedFrames = 0;
	};
#endif
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLBVLCDecodeTest, "LBVLC.Playback.DecodeMode",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FLBVLCDecodeTest::RunTest(const FString& Parameters)
{
	const TCHAR* CommandLine = FCommandLine::Get();
	const bool bExpectedHardware = FParse::Param(CommandLine, TEXT("LBVLCExpectDXVA2"));
	if (!bExpectedHardware && !FParse::Param(CommandLine, TEXT("LBVLCExpectSoftwareFallback")))
	{
		AddInfo(TEXT("显式指定预期解码后端后启用此测试。"));
		return true;
	}
	FString Directory = FPaths::ProjectSavedDir() / TEXT("LBVLC/TestMedia");
	FParse::Value(CommandLine, TEXT("LBVLCFixtureDir="), Directory);
	const FString Compatible = Directory / TEXT("soak-segment-30.mp4");
	const FString SoftwareOnly = Directory / TEXT("software-444.mp4");
	if (!FPaths::FileExists(Compatible) || !FPaths::FileExists(SoftwareOnly))
	{
		AddError(TEXT("缺少 1080p30 样片和 H.264 4:4:4 回退样片。"));
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FLBVLCDecodeExercise(*this, Compatible, SoftwareOnly, bExpectedHardware));
	return true;
}

#if PLATFORM_WINDOWS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLBVLCDecodeLoadTest, "LBVLC.Playback.DecodeLoad",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FLBVLCDecodeLoadTest::RunTest(const FString& Parameters)
{
	const TCHAR* CommandLine = FCommandLine::Get();
	if (!FParse::Param(CommandLine, TEXT("LBVLCExerciseDecodeLoad")))
	{
		AddInfo(TEXT("使用 -LBVLCExerciseDecodeLoad 启用多路解码测试。"));
		return true;
	}
	FString Directory = FPaths::ProjectSavedDir() / TEXT("LBVLC/TestMedia");
	FParse::Value(CommandLine, TEXT("LBVLCFixtureDir="), Directory);
	const FString Path = Directory / TEXT("soak-30.mp4");
	if (!FPaths::FileExists(Path))
	{
		AddError(TEXT("请用 New-LBVLCFixtures.ps1 -SoakSeconds 24 生成 1080p30 样片。"));
		return false;
	}
	for (int32 Count : {1, 4, 8})
	{
		ADD_LATENT_AUTOMATION_COMMAND(FLBVLCDecodeLoad(*this, Path, Count, false));
		ADD_LATENT_AUTOMATION_COMMAND(FLBVLCDecodeLoad(*this, Path, Count, true));
	}
	return true;
}
#endif

#endif
