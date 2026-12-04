#if WITH_DEV_AUTOMATION_TESTS

#include "LBVLCDiagnostics.h"
#include "LBVLCVideoWidget.h"
#include "LBVLCWorker.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Paths.h"
#include "RenderingThread.h"
#include "UObject/StrongObjectPtr.h"

struct FLBVLCAudioTestAccess
{
	static FLBVLCStatus Read(const ULBVLCPlayer& Player)
	{
		return Player.Channel ? Player.Channel->ReadStatus() : FLBVLCStatus{};
	}
};

namespace
{
	class FLBVLCAudioExercise final : public IAutomationLatentCommand
	{
	public:
		FLBVLCAudioExercise(FAutomationTestBase& InTest, FString InSource, FString InOtherSource)
			: Test(InTest), Source(MoveTemp(InSource)), OtherSource(MoveTemp(InOtherSource)),
			  Left(NewObject<ULBVLCVideoWidget>()), Right(NewObject<ULBVLCVideoWidget>())
		{
			Left->bMuted = true;
			Left->Volume = 0.2f;
			Right->bMuted = true;
			Right->Volume = 0.3f;
			Left->GetPlayer()->OpenFile(Source);
			Right->GetPlayer()->OpenFile(Source);
			Advance(EPhase::InitialMute);
		}

		bool Update() override
		{
			ULBVLCPlayer* A = Left->GetPlayer();
			ULBVLCPlayer* B = Right->GetPlayer();
			const FLBVLCStatus StatusA = FLBVLCAudioTestAccess::Read(*A);
			const FLBVLCStatus StatusB = FLBVLCAudioTestAccess::Read(*B);
			const bool bBothPlaying = A->GetState() == ELBVLCState::Playing && B->GetState() == ELBVLCState::Playing;
			const bool bRightMuted = StatusB.AudioTrack == INDEX_NONE;
			const bool bLeftAt20 = HasAudio(StatusA, 20);

			if (FPlatformTime::Seconds() > Deadline || A->GetState() == ELBVLCState::Error || B->GetState() == ELBVLCState::Error)
			{
				Test.AddError(FString::Printf(TEXT("音频阶段 %d 失败。A 状态、音轨、音量、静音 = %d, %d, %d, %d。B = %d, %d, %d, %d。"),
					int32(Phase), int32(A->GetState()), StatusA.AudioTrack, StatusA.AudioVolume, StatusA.AudioMute,
					int32(B->GetState()), StatusB.AudioTrack, StatusB.AudioVolume, StatusB.AudioMute));
				A->Stop();
				B->Stop();
				return true;
			}

			switch (Phase)
			{
			case EPhase::InitialMute:
				if (bBothPlaying && StatusA.AudioTrack != -2 && StatusB.AudioTrack != -2)
				{
					Test.TestEqual(TEXT("初始静音禁用 A 音轨"), StatusA.AudioTrack, INDEX_NONE);
					Test.TestEqual(TEXT("初始静音禁用 B 音轨"), StatusB.AudioTrack, INDEX_NONE);
					Test.TestEqual(TEXT("B 使用设计器配置的音量"), B->GetVolume(), 0.3f);
					Right->SetVolume(0.4f);
					Left->SetMuted(false);
					Advance(EPhase::LeftUnmuted);
				}
				break;
			case EPhase::LeftUnmuted:
				if (bLeftAt20)
				{
					Test.TestTrue(TEXT("A 取消静音、B 调音量后，B 音轨仍禁用"), bRightMuted && B->IsMuted());
					Right->SetMuted(false);
					Advance(EPhase::BothUnmuted);
				}
				break;
			case EPhase::BothUnmuted:
				if (HasAudio(StatusB, 40))
				{
					Test.TestTrue(TEXT("B 恢复自己的音量，A 保持原音量"), bLeftAt20);
					Left->SetVolume(0.6f);
					Advance(EPhase::LeftVolume);
				}
				break;
			case EPhase::LeftVolume:
				if (HasAudio(StatusA, 60))
				{
					Test.TestTrue(TEXT("修改 A 音量时 B 音量保持不变"), HasAudio(StatusB, 40));
					Right->SetMuted(true);
					Advance(EPhase::RightMuted);
				}
				break;
			case EPhase::RightMuted:
				if (bRightMuted)
				{
					Test.TestTrue(TEXT("B 重新静音后 A 仍在输出"), HasAudio(StatusA, 60));
					Test.TestTrue(TEXT("可重播静音的 B"), B->Replay());
					Advance(EPhase::Replay);
				}
				break;
			case EPhase::Replay:
				if (bBothPlaying && StatusB.AudioTrack != -2)
				{
					Test.TestTrue(TEXT("重播保持 B 音轨禁用"), bRightMuted && B->IsMuted());
					B->OpenFile(OtherSource);
					Advance(EPhase::Replace);
				}
				break;
			case EPhase::Replace:
				if (bBothPlaying && StatusB.AudioTrack != -2)
				{
					Test.TestTrue(TEXT("切换有声片源保持 B 音轨禁用"), bRightMuted && B->IsMuted());
					Test.TestEqual(TEXT("切源后保留 B 音量"), B->GetVolume(), 0.4f);
					Right->SetMuted(false);
					B->OpenFile(Source);
					Right->SetMuted(true);
					Advance(EPhase::MuteWhileOpening);
				}
				break;
			case EPhase::MuteWhileOpening:
				if (bBothPlaying && bRightMuted)
				{
					Test.TestTrue(TEXT("打开新源时收到的静音只作用于 B"), HasAudio(StatusA, 60) && B->IsMuted());
					A->Stop();
					B->Stop();
					Advance(EPhase::Stop);
				}
				break;
			case EPhase::Stop:
				if (A->GetState() == ELBVLCState::Idle && B->GetState() == ELBVLCState::Idle)
				{
					FlushRenderingCommands();
					Test.TestEqual(TEXT("停止两路后释放全部会话"), LBVLCDiagnostics::Sessions.Load(), 0);
					Test.TestEqual(TEXT("停止两路后释放全部 CPU 帧内存"), LBVLCDiagnostics::CpuFrameBytes.Load(), int64(0));
					return true;
				}
				break;
			}
			return false;
		}

	private:
		enum class EPhase { InitialMute, LeftUnmuted, BothUnmuted, LeftVolume, RightMuted, Replay, Replace, MuteWhileOpening, Stop };

		static bool HasAudio(const FLBVLCStatus& Status, int32 Volume)
		{
			return Status.AudioTrack >= 0 && Status.AudioMute == 0 && Status.AudioVolume == Volume;
		}

		void Advance(EPhase Next)
		{
			Phase = Next;
			Deadline = FPlatformTime::Seconds() + 12.0;
		}

		FAutomationTestBase& Test;
		const FString Source;
		const FString OtherSource;
		TStrongObjectPtr<ULBVLCVideoWidget> Left;
		TStrongObjectPtr<ULBVLCVideoWidget> Right;
		EPhase Phase = EPhase::InitialMute;
		double Deadline = 0.0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLBVLCAudioTest, "LBVLC.Playback.AudioIsolation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FLBVLCAudioTest::RunTest(const FString& Parameters)
{
	if (!FParse::Param(FCommandLine::Get(), TEXT("LBVLCExerciseAudio")))
	{
		AddInfo(TEXT("加上 -LBVLCExerciseAudio 以在有 Windows 音频设备的机器上运行双路音频测试。"));
		return true;
	}
	const FString Source = FPaths::ProjectDir() / TEXT("Scripts/Caminandes-3-Llamigos.mp4");
	FString Directory = FPaths::ProjectSavedDir() / TEXT("LBVLC/TestMedia");
	FParse::Value(FCommandLine::Get(), TEXT("LBVLCFixtureDir="), Directory);
	const FString OtherSource = Directory / TEXT("中文 红色.mp4");
	if (!FPaths::FileExists(Source) || !FPaths::FileExists(OtherSource))
	{
		AddError(TEXT("检查仓库中的样片，并用 Scripts/New-LBVLCFixtures.ps1 生成测试媒体。"));
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FLBVLCAudioExercise(*this, FPaths::ConvertRelativePathToFull(Source),
		FPaths::ConvertRelativePathToFull(OtherSource)));
	return true;
}

#endif
