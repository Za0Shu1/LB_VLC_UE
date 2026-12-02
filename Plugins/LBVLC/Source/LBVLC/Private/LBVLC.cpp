#include "LBVLC.h"

#include "Containers/Ticker.h"
#include "LBVLCDiagnostics.h"
#include "LBVLCNative.h"
#include "LBVLCWorker.h"
#include "Misc/CoreDelegates.h"
#include "RenderingThread.h"

DEFINE_LOG_CATEGORY(LogLBVlc);

namespace LBVLCDiagnostics
{
	TAtomic<int32> Sessions{0};
	TAtomic<int32> DecodeBuffers{0};
	TAtomic<int32> FrameSlots{0};
	TAtomic<int64> CpuFrameBytes{0};
	TAtomic<int32> Uploads{0};
	TAtomic<int64> PresentedFrames{0};
	TAtomic<int64> SubmittedFrames{0};
}

void FLBVLCModule::StartupModule()
{
	Native = MakeShared<FLBVLCNative, ESPMode::ThreadSafe>();
	PreExitHandle = FCoreDelegates::OnEnginePreExit.AddRaw(this, &FLBVLCModule::StopWorkers);
	TickHandle = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateRaw(this, &FLBVLCModule::Tick), 0.25f);
}

void FLBVLCModule::ShutdownModule()
{
	FCoreDelegates::OnEnginePreExit.Remove(PreExitHandle);
	FTSTicker::GetCoreTicker().RemoveTicker(TickHandle);
	StopWorkers();
}

FLBVLCModule* FLBVLCModule::Get()
{
	return FModuleManager::GetModulePtr<FLBVLCModule>(TEXT("LBVLC"));
}

TSharedPtr<FLBVLCWorker, ESPMode::ThreadSafe> FLBVLCModule::CreateWorker()
{
	check(IsInGameThread());
	if (bShuttingDown)
	{
		return nullptr;
	}

	auto Worker = MakeShared<FLBVLCWorker, ESPMode::ThreadSafe>(*Native);
	if (!Worker->Start())
	{
		return nullptr;
	}
	Workers.Add(Worker);
	return Worker;
}

bool FLBVLCModule::Tick(float DeltaSeconds)
{
	Workers.RemoveAll([](const TSharedPtr<FLBVLCWorker, ESPMode::ThreadSafe>& Worker)
	{
		if (!Worker->HasExited())
		{
			return false;
		}
		Worker->Join();
		return true;
	});
	return true;
}

void FLBVLCModule::StopWorkers()
{
	if (bShuttingDown)
	{
		return;
	}
	bShuttingDown = true;
	for (const auto& Worker : Workers)
	{
		Worker->RequestExit();
	}
	for (const auto& Worker : Workers)
	{
		Worker->Join();
	}
	Workers.Reset();
	Native.Reset();
	if (GIsThreadedRendering)
	{
		FlushRenderingCommands();
	}
}

IMPLEMENT_MODULE(FLBVLCModule, LBVLC)
