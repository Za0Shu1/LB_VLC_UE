#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Texture2D.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMemory.h"
#include "HAL/PlatformProcess.h"
#include "LBVLCDiagnostics.h"
#include "LBVLCPlayer.h"
#include "LBVLCVideoWidget.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Paths.h"
#include "RenderingThread.h"
#include "RHICommandList.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
	class FLBVLCPlaybackExercise final : public IAutomationLatentCommand
	{
	public:
		FLBVLCPlaybackExercise(FAutomationTestBase& InTest, FString InDirectory, bool bInExpectDXVA2)
			: Test(InTest), Directory(MoveTemp(InDirectory)), bExpectDXVA2(bInExpectDXVA2)
		{
		}

		bool Update() override
		{
			if (!Widget)
			{
				Widget.Reset(NewObject<ULBVLCVideoWidget>());
				Widget->bPreferHardwareDecoding = bExpectDXVA2;
				Slate = Widget->TakeWidget();
				Step(1);
				Player().OpenFile(Directory / TEXT("does-not-exist.mp4"));
				return false;
			}

			auto& Playback = Player();
			const auto State = Playback.GetState();
			switch (Phase)
			{
			case 1:
				if (State == ELBVLCState::Error)
				{
					Test.TestEqual(TEXT("缺失文件错误类型"), Playback.GetLastError(), ELBVLCError::InvalidPath);
					Step(2);
					Playback.OpenFile(Directory / TEXT("broken.mp4"));
				}
				break;
			case 2:
				if (State == ELBVLCState::Error)
				{
					Test.TestTrue(TEXT("损坏文件错误类型"), Playback.GetLastError() == ELBVLCError::PlaybackFailed
						|| Playback.GetLastError() == ELBVLCError::UnsupportedVideo);
					Step(3);
					Playback.OpenFile(RedFile());
				}
				break;
			case 3:
				if (State == ELBVLCState::Playing && Playback.GetVideoTexture())
				{
					CheckTexture(322, 182, true);
					Step(4);
					Playback.SetPaused(true);
				}
				break;
			case 4:
				if (State == ELBVLCState::Paused)
				{
					Test.TestNotNull(TEXT("暂停保留纹理"), Playback.GetVideoTexture());
					Step(5);
					Playback.SetPaused(false);
				}
				break;
			case 5:
				if (State == ELBVLCState::Playing)
				{
					Step(6);
					Playback.OpenFile(RedFile());
					Playback.OpenFile(Directory / TEXT("blue.mp4"));
				}
				break;
			case 6:
				if (State == ELBVLCState::Playing && Playback.GetVideoTexture())
				{
					CheckTexture(640, 360, false);
					const int64 BeforeStall = LBVLCDiagnostics::PresentedFrames.Load();
					FPlatformProcess::Sleep(0.25f);
					Test.TestTrue(TEXT("游戏线程暂停期间仍有解码帧"), LBVLCDiagnostics::PresentedFrames.Load() > BeforeStall);
					Test.TestTrue(TEXT("游戏线程暂停期间帧槽与上传有界"),
						LBVLCDiagnostics::FrameSlots.Load() <= 3 && LBVLCDiagnostics::Uploads.Load() <= 2);
					Step(7);
				}
				break;
			case 7:
				if (State == ELBVLCState::Ended)
				{
					Test.TestNotNull(TEXT("播放结束保留纹理"), Playback.GetVideoTexture());
					Step(8);
					Playback.Stop();
				}
				break;
			case 8:
				if (State == ELBVLCState::Idle)
				{
					Test.TestNull(TEXT("停止清空纹理"), Playback.GetVideoTexture());
					Step(9);
					Playback.OpenFile(Directory / TEXT("blue.mp4"));
				}
				break;
			case 9:
				if (State == ELBVLCState::Playing && Playback.GetVideoTexture())
				{
					Test.TestEqual(TEXT("每轮启停的实际解码模式"), Playback.GetDecodeMode(),
						bExpectDXVA2 ? ELBVLCDecodeMode::HardwareDXVA2 : ELBVLCDecodeMode::Software);
					Step(10);
					Test.TestTrue(TEXT("解码和上传数量有界"), LBVLCDiagnostics::DecodeBuffers.Load() == 1
						&& LBVLCDiagnostics::FrameSlots.Load() <= 3 && LBVLCDiagnostics::Uploads.Load() <= 2);
					if ((Cycles + 1) % 5 == 0)
					{
						Widget->ReleaseSlateResources(true);
						Slate.Reset();
					}
					else
					{
						Playback.Stop();
						Playback.Stop();
					}
				}
				break;
			case 10:
				if (State == ELBVLCState::Idle)
				{
					++Cycles;
					Test.TestNull(TEXT("回收后无纹理"), Playback.GetVideoTexture());
					FlushRenderingCommands();
					Test.TestEqual(TEXT("活动播放会话已回收"), LBVLCDiagnostics::Sessions.Load(), 0);
					Test.TestEqual(TEXT("解码暂存区已回收"), LBVLCDiagnostics::DecodeBuffers.Load(), 0);
					Test.TestEqual(TEXT("帧槽已回收"), LBVLCDiagnostics::FrameSlots.Load(), 0);
					Test.TestEqual(TEXT("帧缓冲字节数回到基线"), LBVLCDiagnostics::CpuFrameBytes.Load(), int64(0));
					Test.TestEqual(TEXT("待上传资源已回收"), LBVLCDiagnostics::Uploads.Load(), 0);
					if (!Slate)
					{
						Widget.Reset();
						CollectGarbage(RF_NoFlags);
					}
					if (Cycles % 25 == 0)
					{
						const uint64 MiB = FPlatformMemory::GetStats().UsedPhysical / (1024 * 1024);
						Test.AddInfo(FString::Printf(TEXT("LBVLC 循环 %d/100，进程驻留内存 %llu MiB"), Cycles, MiB));
					}
					if (Cycles == 100)
					{
						return true;
					}
					if (!Widget)
					{
						Widget.Reset(NewObject<ULBVLCVideoWidget>());
						Widget->bPreferHardwareDecoding = bExpectDXVA2;
						Slate = Widget->TakeWidget();
					}
					Step(9);
					Player().OpenFile(Directory / TEXT("blue.mp4"));
				}
				break;
			}

			if (FPlatformTime::Seconds() >= Deadline || (Phase > 2 && State == ELBVLCState::Error && Player().GetState() == ELBVLCState::Error))
			{
				Test.AddError(FString::Printf(TEXT("LBVLC 阶段 %d 未通过，循环 %d，状态 %d，错误 %d。"),
					Phase, Cycles, int32(Player().GetState()), int32(Player().GetLastError())));
				Player().Stop();
				return true;
			}
			return false;
		}

	private:
		ULBVLCPlayer& Player() const { return *Widget->GetPlayer(); }
		FString RedFile() const { return Directory / TEXT("中文 红色.mp4"); }

		void Step(int32 NewPhase)
		{
			Phase = NewPhase;
			Deadline = FPlatformTime::Seconds() + 15.0;
		}

		void CheckTexture(int32 Width, int32 Height, bool bRed)
		{
			UTexture2D* Texture = Player().GetVideoTexture();
			Test.TestEqual(TEXT("色卡的实际解码模式"), Player().GetDecodeMode(),
				bExpectDXVA2 ? ELBVLCDecodeMode::HardwareDXVA2 : ELBVLCDecodeMode::Software);
			Test.TestEqual(TEXT("输出宽度"), Texture->GetSizeX(), Width);
			Test.TestEqual(TEXT("输出高度"), Texture->GetSizeY(), Height);

			TArray<FColor> Pixels;
			FTextureResource* Resource = Texture->GetResource();
			ENQUEUE_RENDER_COMMAND(LBVLCReadPixel)([Resource, &Pixels](FRHICommandListImmediate& Commands)
			{
				if (Resource->TextureRHI)
				{
					Commands.ReadSurfaceData(Resource->TextureRHI.GetReference(),
						FIntRect(0, 0, 1, 1), Pixels, FReadSurfaceDataFlags(RCM_UNorm));
				}
			});
			FlushRenderingCommands();
			if (Test.TestEqual(TEXT("GPU 像素读回"), Pixels.Num(), 1))
			{
				const FColor Color = Pixels[0];
				const bool bMatch = bRed ? Color.R > 200 && Color.B < 50 : Color.B > 200 && Color.R < 50;
				Test.TestTrue(FString::Printf(TEXT("GPU 主色与不透明度 %s"), *Color.ToString()), bMatch && Color.G < 50 && Color.A == 255);
			}
		}

		FAutomationTestBase& Test;
		FString Directory;
		TStrongObjectPtr<ULBVLCVideoWidget> Widget;
		TSharedPtr<SWidget> Slate;
		double Deadline = 0.0;
		int32 Phase = 0;
		int32 Cycles = 0;
		const bool bExpectDXVA2;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLBVLCPlaybackTest, "LBVLC.Playback.Lifecycle",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FLBVLCPlaybackTest::RunTest(const FString& Parameters)
{
	FString Directory = FPaths::ProjectSavedDir() / TEXT("LBVLC/TestMedia");
	FParse::Value(FCommandLine::Get(), TEXT("LBVLCFixtureDir="), Directory);
	Directory = FPaths::ConvertRelativePathToFull(Directory);
	if (!IFileManager::Get().FileExists(*(Directory / TEXT("中文 红色.mp4")))
		|| !IFileManager::Get().FileExists(*(Directory / TEXT("blue.mp4")))
		|| !IFileManager::Get().FileExists(*(Directory / TEXT("broken.mp4"))))
	{
		AddError(TEXT("找不到 LBVLC 测试视频，请先运行 Scripts/New-LBVLCFixtures.ps1。"));
		return false;
	}

	ADD_LATENT_AUTOMATION_COMMAND(FLBVLCPlaybackExercise(*this, Directory,
		FParse::Param(FCommandLine::Get(), TEXT("LBVLCExpectDXVA2"))));
	return true;
}

namespace
{
	class FLBVLCMissingRuntimeExercise final : public IAutomationLatentCommand
	{
	public:
		FLBVLCMissingRuntimeExercise(FAutomationTestBase& InTest, const FString& Path)
			: Test(InTest), Player(ULBVLCPlayer::CreatePlayer(nullptr)), StartedAt(FPlatformTime::Seconds())
		{
			Player->OpenFile(Path);
		}

		bool Update() override
		{
			if (Player->GetState() == ELBVLCState::Error)
			{
				Test.TestEqual(TEXT("依赖缺失返回运行时不可用"), Player->GetLastError(), ELBVLCError::RuntimeUnavailable);
				return true;
			}
			if (Player->GetState() == ELBVLCState::Playing || FPlatformTime::Seconds() - StartedAt > 10.0)
			{
				Test.AddError(TEXT("运行时缺失测试未收到预期错误。"));
				Player->Stop();
				return true;
			}
			return false;
		}

	private:
		FAutomationTestBase& Test;
		TStrongObjectPtr<ULBVLCPlayer> Player;
		double StartedAt;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLBVLCMissingRuntimeTest, "LBVLC.Playback.MissingRuntime",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FLBVLCMissingRuntimeTest::RunTest(const FString& Parameters)
{
	if (!FParse::Param(FCommandLine::Get(), TEXT("LBVLCExpectMissingRuntime")))
	{
		AddInfo(TEXT("使用独立打包副本移走 LibVLC DLL，并指定 -LBVLCExpectMissingRuntime 后可运行此场景。"));
		return true;
	}
	FString Directory = FPaths::ProjectSavedDir() / TEXT("LBVLC/TestMedia");
	FParse::Value(FCommandLine::Get(), TEXT("LBVLCFixtureDir="), Directory);
	ADD_LATENT_AUTOMATION_COMMAND(FLBVLCMissingRuntimeExercise(*this, Directory / TEXT("blue.mp4")));
	return true;
}

#endif
