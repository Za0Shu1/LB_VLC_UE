#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Modules/ModuleManager.h"

class FLBVLCWorker;
class FLBVLCNative;

DECLARE_LOG_CATEGORY_EXTERN(LogLBVlc, Log, All);

class FLBVLCModule : public IModuleInterface
{
public:
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;
	virtual bool SupportsDynamicReloading() override { return false; }

	static FLBVLCModule* Get();
	TSharedPtr<FLBVLCWorker, ESPMode::ThreadSafe> CreateWorker();

private:
	bool Tick(float DeltaSeconds);
	void StopWorkers();

	TArray<TSharedPtr<FLBVLCWorker, ESPMode::ThreadSafe>> Workers;
	TSharedPtr<FLBVLCNative, ESPMode::ThreadSafe> Native;
	FTSTicker::FDelegateHandle TickHandle;
	FDelegateHandle PreExitHandle;
	bool bShuttingDown = false;
};
