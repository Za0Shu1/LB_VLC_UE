#pragma once

#include "CoreMinimal.h"
#include "HAL/Runnable.h"
#include "LBVLCPlayer.h"

class FEvent;
class FRunnableThread;
class FLBVLCNative;

struct FLBVLCFrame
{
	FLBVLCFrame();
	~FLBVLCFrame();
	void Resize(int32 NumBytes);

	TArray<uint8> Pixels;
	uint32 Width = 0;
	uint32 Height = 0;
	uint32 Pitch = 0;
	float AspectRatio = 1.0f;
};

struct FLBVLCStatus
{
	ELBVLCState State = ELBVLCState::Opening;
	ELBVLCError Error = ELBVLCError::None;
	FString Message;
};

class FLBVLCChannel final
{
public:
	FLBVLCStatus ReadStatus();
	void Report(ELBVLCState State, ELBVLCError Error = ELBVLCError::None, FString Message = {});
	bool AcceptsFrames() const { return bAccepting.Load(); }
	bool HasPresentedFrame() const { return bPresented.Load(); }
	void Cancel();
	uint64 SetFormat();
	void Publish(uint64 Format, const uint8* Source, uint32 Width, uint32 Height, uint32 Pitch, float AspectRatio);
	TSharedPtr<FLBVLCFrame, ESPMode::ThreadSafe> TakeFrame();

	// 控制线程在启动 LibVLC 前设置，此后只读。
	uint32 VisibleWidth = 0;
	uint32 VisibleHeight = 0;
	float PixelAspectRatio = 1.0f;

private:
	FCriticalSection Mutex;
	TAtomic<bool> bAccepting{true};
	TAtomic<bool> bPresented{false};
	FLBVLCStatus Status;
	TSharedPtr<FLBVLCFrame, ESPMode::ThreadSafe> Frames[3];
	uint64 CurrentFormat = 0;
	int32 Latest = INDEX_NONE;
};

class FLBVLCWorker final : public FRunnable
{
public:
	explicit FLBVLCWorker(FLBVLCNative& InNative);
	virtual ~FLBVLCWorker() override;

	bool Start();
	uint64 Open(FString Path, TSharedPtr<FLBVLCChannel, ESPMode::ThreadSafe> Channel);
	uint64 Close();
	void Pause(bool bPaused);
	void RequestExit();
	bool HasExited() const { return bExited.Load(); }
	uint64 GetAppliedRevision() const { return AppliedRevision.Load(); }
	void Join();

private:
	virtual uint32 Run() override;

	struct FRequest
	{
		TSharedPtr<FLBVLCChannel, ESPMode::ThreadSafe> Channel;
		FString Path;
		uint64 Revision = 0;
		bool bPaused = false;
		bool bExit = false;
	};

	FCriticalSection Mutex;
	FLBVLCNative& Native;
	FRequest Desired;
	FEvent* Wake = nullptr;
	FRunnableThread* Thread = nullptr;
	TAtomic<bool> bExited{false};
	TAtomic<uint64> AppliedRevision{0};
};
