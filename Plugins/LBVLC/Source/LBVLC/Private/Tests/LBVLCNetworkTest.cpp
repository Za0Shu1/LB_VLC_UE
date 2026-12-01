#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Texture2D.h"
#include "HAL/PlatformProcess.h"
#include "LBVLCDiagnostics.h"
#include "LBVLCPlayer.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Paths.h"
#include "RenderingThread.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
	class FLBVLCNetworkExercise final : public IAutomationLatentCommand
	{
	public:
		FLBVLCNetworkExercise(FAutomationTestBase& InTest, FString InFFmpeg, FString InDirectory,
			FString InRtsp, FString InRtmp, FString InStall, bool bInExpectDXVA2)
			: Test(InTest), FFmpeg(MoveTemp(InFFmpeg)), Directory(MoveTemp(InDirectory)), Rtsp(MoveTemp(InRtsp)),
			Rtmp(MoveTemp(InRtmp)), Stall(MoveTemp(InStall)), bExpectDXVA2(bInExpectDXVA2),
			Player(ULBVLCPlayer::CreatePlayer(nullptr))
		{
			Options.TimeoutSeconds = 5.0f;
			Options.NetworkCachingMs = 300;
			Options.bAutoReconnect = true;
			Options.ReconnectDelaySeconds = 0.8f;
			Options.MaxReconnectAttempts = 5;
			FLBVLCVideoLimits Limits;
			Limits.MaxOutputResolution = FIntPoint(640, 360);
			Player->SetVideoLimits(Limits);
			Player->SetPreferHardwareDecoding(bExpectDXVA2);
		}

		~FLBVLCNetworkExercise()
		{
			StopPublisher();
		}

		bool Update() override
		{
			const double Now = FPlatformTime::Seconds();
			const ELBVLCState State = Player->GetState();
			if (Phase != EPhase::Start && Now > Deadline)
			{
				Test.AddError(FString::Printf(TEXT("Network phase %d timed out (state %d, error %d)."),
					int32(Phase), int32(State), int32(Player->GetLastError())));
				Player->Stop();
				return true;
			}
			const bool bHasVideo = State == ELBVLCState::Playing && Player->GetVideoTexture();
			switch (Phase)
			{
			case EPhase::Start:
				Player->SetMuted(true);
				Player->OpenStream(Rtsp, Options);
				Advance(EPhase::WaitForPublisher);
				break;
			case EPhase::WaitForPublisher:
				if (State == ELBVLCState::Reconnecting)
				{
					if (!StartPublisher())
					{
						return true;
					}
					Advance(EPhase::Tcp);
				}
				break;
			case EPhase::Tcp:
				if (bHasVideo)
				{
					CheckStreamTexture(TEXT("RTSP TCP"));
					Test.TestFalse(TEXT("Live RTSP is not seekable"), Player->IsSeekable());
					Test.TestFalse(TEXT("Live RTSP rejects seek"), Player->Seek(1.0f));
					StopPublisher();
					Advance(EPhase::Disconnect);
				}
				break;
			case EPhase::Disconnect:
				if (State == ELBVLCState::Reconnecting)
				{
					Test.TestNull(TEXT("Disconnect invalidates the old stream texture"), Player->GetVideoTexture());
					if (!StartPublisher())
					{
						return true;
					}
					Advance(EPhase::Recovery);
				}
				break;
			case EPhase::Recovery:
				if (bHasVideo)
				{
					CheckStreamTexture(TEXT("RTSP 重连"));
					Options.RtspTransport = ELBVLCStreamTransport::UDP;
					Player->OpenStream(Rtsp, Options);
					Advance(EPhase::Udp);
				}
				break;
			case EPhase::Udp:
				if (bHasVideo)
				{
					CheckStreamTexture(TEXT("RTSP UDP"));
					Player->OpenStream(Rtmp, Options);
					Advance(EPhase::Rtmp);
				}
				break;
			case EPhase::Rtmp:
				if (bHasVideo)
				{
					CheckStreamTexture(TEXT("RTMP"));
					Test.TestFalse(TEXT("Live RTMP is not seekable"), Player->IsSeekable());
					for (int32 Index = 0; Index < 20; ++Index)
					{
						Player->OpenFile(Directory / TEXT("blue.mp4"));
						Player->OpenStream(Index % 2 == 0 ? Rtsp : Rtmp, Options);
					}
					Player->OpenFile(Directory / TEXT("blue.mp4"));
					Test.TestNull(TEXT("Switch clears the old stream texture immediately"), Player->GetVideoTexture());
					Advance(EPhase::Local);
				}
				break;
			case EPhase::Local:
				if (bHasVideo)
				{
					Test.TestEqual(TEXT("Most recent local source owns the texture"), Player->GetVideoTexture()->GetSizeX(), 640);
					Options.TimeoutSeconds = 1.0f;
					Options.bAutoReconnect = false;
					Player->OpenStream(Stall, Options);
					Advance(EPhase::Timeout);
				}
				break;
			case EPhase::Timeout:
				if (State == ELBVLCState::Error)
				{
					Test.TestEqual(TEXT("Unresponsive host reaches the configured deadline"), Player->GetLastError(),
						ELBVLCError::ConnectionTimeout);
					Options.bAutoReconnect = true;
					Options.ReconnectDelaySeconds = 2.0f;
					Player->OpenStream(Stall, Options);
					Advance(EPhase::Cancel);
				}
				break;
			case EPhase::Cancel:
				if (State == ELBVLCState::Reconnecting)
				{
					StoppedAt = Now;
					Player->Stop();
					Advance(EPhase::Idle);
				}
				break;
			case EPhase::Idle:
				if (Now - StoppedAt > 2.5 && State == ELBVLCState::Idle)
				{
					FlushRenderingCommands();
					Test.TestEqual(TEXT("Stop cancels scheduled reconnection"), LBVLCDiagnostics::Sessions.Load(), 0);
					Test.TestEqual(TEXT("Network test releases all CPU frame bytes"), LBVLCDiagnostics::CpuFrameBytes.Load(), int64(0));
					Test.TestEqual(TEXT("Network test drains uploads"), LBVLCDiagnostics::Uploads.Load(), 0);
					Test.TestNull(TEXT("Stop clears the network texture"), Player->GetVideoTexture());
					return true;
				}
				break;
			}
			return false;
		}

	private:
		enum class EPhase { Start, WaitForPublisher, Tcp, Disconnect, Recovery, Udp, Rtmp, Local, Timeout, Cancel, Idle };

		void CheckStreamTexture(const TCHAR* Protocol)
		{
			const UTexture2D* Texture = Player->GetVideoTexture();
			const int32 Width = Texture->GetSizeX();
			const int32 Height = Texture->GetSizeY();
			Test.TestTrue(FString::Printf(TEXT("%s output %d x %d stays within 640 x 360"), Protocol, Width, Height),
				Width <= 640 && Height <= 360);
			Test.TestEqual(FString::Printf(TEXT("%s 实际使用的解码模式"), Protocol), Player->GetDecodeMode(),
				bExpectDXVA2 ? ELBVLCDecodeMode::HardwareDXVA2 : ELBVLCDecodeMode::Software);
			Test.AddInfo(FString::Printf(TEXT("%s gets a %d x %d texture, decode mode %d"),
				Protocol, Width, Height, int32(Player->GetDecodeMode())));
		}

		void Advance(EPhase Next)
		{
			Phase = Next;
			Deadline = FPlatformTime::Seconds() + 25.0;
		}

		bool StartPublisher()
		{
			const FString Sample = Directory / TEXT("soak-segment-30.mp4");
			const FString Arguments = FString::Printf(TEXT("-hide_banner -loglevel error -nostdin -re -stream_loop -1 -i \"%s\" -c copy -f rtsp -rtsp_transport tcp \"%s\""),
				*Sample, *Rtsp);
			Publisher = FPlatformProcess::CreateProc(*FFmpeg, *Arguments, false, true, true, nullptr, 0, nullptr, nullptr);
			if (!Publisher.IsValid())
			{
				Test.AddError(TEXT("Could not start the local FFmpeg publisher."));
				return false;
			}
			return true;
		}

		void StopPublisher()
		{
			if (Publisher.IsValid())
			{
				FPlatformProcess::TerminateProc(Publisher);
				FPlatformProcess::WaitForProc(Publisher);
				FPlatformProcess::CloseProc(Publisher);
				Publisher.Reset();
			}
		}

		FAutomationTestBase& Test;
		const FString FFmpeg;
		const FString Directory;
		const FString Rtsp;
		const FString Rtmp;
		const FString Stall;
		const bool bExpectDXVA2;
		TStrongObjectPtr<ULBVLCPlayer> Player;
		FLBVLCStreamOptions Options;
		FProcHandle Publisher;
		EPhase Phase = EPhase::Start;
		double Deadline = 0.0;
		double StoppedAt = 0.0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLBVLCNetworkTest, "LBVLC.Playback.Network",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FLBVLCNetworkTest::RunTest(const FString& Parameters)
{
	FString FFmpeg;
	if (!FParse::Value(FCommandLine::Get(), TEXT("LBVLCFFmpeg="), FFmpeg))
	{
		AddInfo(TEXT("Pass -LBVLCFFmpeg=<exe>, run a local RTSP/RTMP relay and provide -LBVLCStallUrl=<url> to enable."));
		return true;
	}
	FString Directory = FPaths::ProjectSavedDir() / TEXT("LBVLC/TestMedia");
	FParse::Value(FCommandLine::Get(), TEXT("LBVLCFixtureDir="), Directory);
	Directory = FPaths::ConvertRelativePathToFull(Directory);
	FString Rtsp = TEXT("rtsp://127.0.0.1:8554/lbvlc");
	FString Rtmp = TEXT("rtmp://127.0.0.1:1935/lbvlc");
	FString Stall;
	FParse::Value(FCommandLine::Get(), TEXT("LBVLCRtspUrl="), Rtsp);
	FParse::Value(FCommandLine::Get(), TEXT("LBVLCRtmpUrl="), Rtmp);
	FParse::Value(FCommandLine::Get(), TEXT("LBVLCStallUrl="), Stall);
	if (Stall.IsEmpty() || !FPaths::FileExists(FFmpeg) || !FPaths::FileExists(Directory / TEXT("blue.mp4"))
		|| !FPaths::FileExists(Directory / TEXT("soak-segment-30.mp4")))
	{
		AddError(TEXT("The network test needs FFmpeg, the stall URL, and fixtures from New-LBVLCFixtures.ps1 -SoakSeconds 10."));
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FLBVLCNetworkExercise(*this, FFmpeg, Directory, Rtsp, Rtmp, Stall,
		FParse::Param(FCommandLine::Get(), TEXT("LBVLCExpectDXVA2"))));
	return true;
}

#endif
