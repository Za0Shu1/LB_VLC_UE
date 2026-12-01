#if WITH_DEV_AUTOMATION_TESTS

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
	class FLBVLCControlsExercise final : public IAutomationLatentCommand
	{
	public:
		FLBVLCControlsExercise(FAutomationTestBase& InTest, FString InDirectory)
			: Test(InTest), Directory(MoveTemp(InDirectory)), Player(ULBVLCPlayer::CreatePlayer(nullptr))
		{
		}

		bool Update() override
		{
			const double Now = FPlatformTime::Seconds();
			const ELBVLCState State = Player->GetState();
			if (Phase != EPhase::Start && (Now > Deadline
				|| (State == ELBVLCState::Error && Phase != EPhase::RejectSource)))
			{
				Test.AddError(FString::Printf(TEXT("Controls phase %d failed (state %d, error %d)."),
					int32(Phase), int32(State), int32(Player->GetLastError())));
				Player->Stop();
				return true;
			}

			switch (Phase)
			{
			case EPhase::Start:
				Player->SetVolume(0.35f);
				Player->SetMuted(true);
				Player->OpenFile(Directory / TEXT("blue.mp4"));
				Advance(EPhase::Pause);
				break;
			case EPhase::Pause:
				if (State == ELBVLCState::Playing && Player->IsSeekable() && Player->GetVideoTexture())
				{
					Test.TestTrue(TEXT("Duration is available"), FMath::IsNearlyEqual(Player->GetDuration(), 3.0f, 0.1f));
					Player->SetPaused(true);
					Advance(EPhase::Seek);
				}
				break;
			case EPhase::Seek:
				if (State == ELBVLCState::Paused)
				{
					Test.TestTrue(TEXT("Paused seek is queued"), Player->Seek(1.5f));
					Advance(EPhase::Resume);
				}
				break;
			case EPhase::Resume:
				if (State == ELBVLCState::Paused && Player->GetTime() >= 1.4f)
				{
					Player->SetPlaybackRate(2.0f);
					Player->SetMuted(false);
					Player->SetPaused(false);
					Advance(EPhase::KeepFrame);
					ResumedAt = Now;
				}
				break;
			case EPhase::KeepFrame:
				if (State == ELBVLCState::Ended)
				{
					Test.TestNotNull(TEXT("Default end behavior keeps the texture"), Player->GetVideoTexture());
					Test.TestTrue(TEXT("Playback ends sooner after switching to 2x"), Now - ResumedAt < 1.3);
					Test.TestFalse(TEXT("Cannot seek an ended session"), Player->Seek(0.0f));
					Player->SetEndBehavior(ELBVLCEndBehavior::ClearVideo);
					Player->SetPlaybackRate(1.0f);
					Test.TestTrue(TEXT("A finished file can be replayed"), Player->Replay());
					Advance(EPhase::Replay);
				}
				break;
			case EPhase::Replay:
				if (State == ELBVLCState::Playing && Player->GetVideoTexture())
				{
					Test.TestTrue(TEXT("Replay starts near beginning"), Player->GetTime() < 1.0f);
					Test.TestTrue(TEXT("Volume survives a replay"), FMath::IsNearlyEqual(Player->GetVolume(), 0.35f));
					Test.TestFalse(TEXT("Unmuted setting survives a replay"), Player->IsMuted());
					Advance(EPhase::ClearFrame);
				}
				break;
			case EPhase::ClearFrame:
				if (State == ELBVLCState::Ended)
				{
					Test.TestNull(TEXT("Clear end behavior removes the texture"), Player->GetVideoTexture());
					Player->SetLooping(true);
					Player->OpenFile(Directory / TEXT("loop.mp4"));
					Advance(EPhase::Loop);
				}
				break;
			case EPhase::Loop:
				if (State == ELBVLCState::Playing && Player->GetVideoTexture())
				{
					if (!bSawLoopFrame)
					{
						bSawLoopFrame = true;
						Test.TestTrue(TEXT("Loop stays within session and upload limits"),
							LBVLCDiagnostics::Sessions.Load() == 1 && LBVLCDiagnostics::Uploads.Load() <= 2);
					}
				}
				else if (State == ELBVLCState::Opening && bSawLoopFrame)
				{
					bSawLoopFrame = false;
					if (++Loops == 20)
					{
						StopAt = Now;
						Player->Stop();
						Advance(EPhase::Stop);
					}
				}
				break;
			case EPhase::Stop:
				if (State == ELBVLCState::Idle)
				{
					FlushRenderingCommands();
					Test.TestEqual(TEXT("Loop stop releases all sessions"), LBVLCDiagnostics::Sessions.Load(), 0);
					Test.TestEqual(TEXT("Loop stop releases all CPU frame bytes"), LBVLCDiagnostics::CpuFrameBytes.Load(), int64(0));
					Test.TestEqual(TEXT("Loop stop drains uploads"), LBVLCDiagnostics::Uploads.Load(), 0);
					Test.TestNull(TEXT("Loop stop clears the last texture"), Player->GetVideoTexture());
					Test.AddInfo(FString::Printf(TEXT("%d loops; stop %.1f ms; working set %.1f MiB."),
						Loops, (Now - StopAt) * 1000.0, FPlatformMemory::GetStats().UsedPhysical / (1024.0 * 1024.0)));
					FLBVLCVideoLimits Limits;
					Limits.MaxSourceResolution = FIntPoint(320, 180);
					Player->SetVideoLimits(Limits);
					Player->OpenFile(Directory / TEXT("blue.mp4"));
					Advance(EPhase::RejectSource);
				}
				break;
			case EPhase::RejectSource:
				if (State == ELBVLCState::Error)
				{
					Test.TestEqual(TEXT("Oversized file is rejected"), Player->GetLastError(), ELBVLCError::UnsupportedVideo);
					Test.TestNull(TEXT("Rejected file produces no texture"), Player->GetVideoTexture());
					Player->Stop();
					return true;
				}
				break;
			}
			return false;
		}

	private:
		enum class EPhase { Start, Pause, Seek, Resume, KeepFrame, Replay, ClearFrame, Loop, Stop, RejectSource };

		void Advance(EPhase Next)
		{
			Phase = Next;
			Deadline = FPlatformTime::Seconds() + (Next == EPhase::Loop ? 60.0 : 12.0);
		}

		FAutomationTestBase& Test;
		const FString Directory;
		TStrongObjectPtr<ULBVLCPlayer> Player;
		EPhase Phase = EPhase::Start;
		double Deadline = 0.0;
		double StopAt = 0.0;
		double ResumedAt = 0.0;
		int32 Loops = 0;
		bool bSawLoopFrame = false;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLBVLCControlsTest, "LBVLC.Playback.Controls",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FLBVLCControlsTest::RunTest(const FString& Parameters)
{
	FString Directory = FPaths::ProjectSavedDir() / TEXT("LBVLC/TestMedia");
	FParse::Value(FCommandLine::Get(), TEXT("LBVLCFixtureDir="), Directory);
	if (!FPaths::FileExists(Directory / TEXT("blue.mp4")) || !FPaths::FileExists(Directory / TEXT("loop.mp4")))
	{
		AddError(TEXT("Generate blue.mp4 and loop.mp4 with Scripts/New-LBVLCFixtures.ps1."));
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FLBVLCControlsExercise(*this, FPaths::ConvertRelativePathToFull(Directory)));
	return true;
}

#endif
