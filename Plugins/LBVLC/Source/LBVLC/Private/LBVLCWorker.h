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
	ELBVLCDecodeMode DecodeMode = ELBVLCDecodeMode::Unknown;
};

struct FLBVLCStatus
{
	ELBVLCState State = ELBVLCState::Opening;
	ELBVLCError Error = ELBVLCError::None;
	FString Message;
	int64 TimeMs = -1;
	int64 DurationMs = -1;
	float BufferingPercent = 0.0f;
	bool bSeekable = false;
	bool bCanPause = false;
#if WITH_DEV_AUTOMATION_TESTS
	int32 AudioTrack = -2;
	int32 AudioVolume = -1;
	int32 AudioMute = -1;
#endif
};

class FLBVLCChannel final
{
public:
	FLBVLCChannel(const FLBVLCVideoLimits& InVideoLimits, bool bInNetwork)
		: VideoLimits(InVideoLimits), bNetwork(bInNetwork) {}

	FLBVLCStatus ReadStatus();
	void Report(ELBVLCState State, ELBVLCError Error = ELBVLCError::None, FString Message = {});
	void SetBuffering(float Percent);
	void SetTimeline(int64 TimeMs, int64 DurationMs, bool bSeekable, bool bCanPause);
#if WITH_DEV_AUTOMATION_TESTS
	void SetAudioDiagnostics(int32 Track, int32 Volume, int32 Mute);
#endif
	bool AcceptsFrames() const { return bAccepting.Load(); }
	bool HasPresentedFrame() const { return GetLastFrameTime() > 0.0; }
	double GetLastFrameTime() const { return LastFrameTime.Load(); }
	void Cancel();
	void AllowSoftwareRetry();
	bool TakeSoftwareRetry();
	uint64 SetFormat(ELBVLCDecodeMode DecodeMode);
	void Publish(uint64 Format, const uint8* Source, uint32 Width, uint32 Height, uint32 Pitch, float AspectRatio,
		ELBVLCDecodeMode DecodeMode);
	TSharedPtr<FLBVLCFrame, ESPMode::ThreadSafe> TakeFrame();

	const FLBVLCVideoLimits VideoLimits;

	// 控制线程在启动 LibVLC 前设置，此后只读。
	uint32 VisibleWidth = 0;
	uint32 VisibleHeight = 0;
	float PixelAspectRatio = 1.0f;

private:
	const bool bNetwork;
	FCriticalSection Mutex;
	TAtomic<bool> bAccepting{true};
	TAtomic<double> LastFrameTime{0.0};
	FLBVLCStatus Status;
	TSharedPtr<FLBVLCFrame, ESPMode::ThreadSafe> Frames[3];
	uint64 CurrentFormat = 0;
	int32 Latest = INDEX_NONE;
	bool bMayRetryWithSoftware = false;
	bool bSoftwareRetryPending = false;
	bool bSawHardwareFormat = false;
};

class FLBVLCWorker final : public FRunnable
{
public:
	explicit FLBVLCWorker(FLBVLCNative& InNative);
	virtual ~FLBVLCWorker() override;

	bool Start();
	uint64 Open(const FString& Source, bool bNetwork, const FLBVLCStreamOptions& Options,
		float Volume, bool bMuted, float Rate, bool bPreferHardware,
		TSharedPtr<FLBVLCChannel, ESPMode::ThreadSafe> Channel);
	uint64 Close();
	void Pause(bool bPaused);
	void SetControls(float Volume, bool bMuted, float Rate);
	void Seek(int64 TimeMs);
	void RequestExit();
	bool HasExited() const { return bExited.Load(); }
	uint64 GetAppliedRevision() const { return AppliedRevision.Load(); }
	void Join();

private:
	virtual uint32 Run() override;

	struct FRequest
	{
		TSharedPtr<FLBVLCChannel, ESPMode::ThreadSafe> Channel;
		FString Source;
		FLBVLCStreamOptions StreamOptions;
		uint64 Revision = 0;
		uint64 SeekRevision = 0;
		int64 SeekTimeMs = 0;
		float Volume = 1.0f;
		float Rate = 1.0f;
		bool bMuted = false;
		bool bPreferHardware = false;
		bool bNetwork = false;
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
