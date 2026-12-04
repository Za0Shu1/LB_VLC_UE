#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "UObject/Object.h"
#include "LBVLCPlayer.generated.h"

class FLBVLCChannel;
class FLBVLCWorker;
class ULBVLCMonitorSession;
class ULBVLCMonitorSource;
struct FLBVLCUpload;
class UTexture2D;
class UWorld;

UENUM(BlueprintType)
enum class ELBVLCState : uint8
{
	Idle,
	Opening,
	Playing,
	Paused,
	Stopping,
	Ended,
	Error,
	Buffering,
	Reconnecting
};

UENUM(BlueprintType)
enum class ELBVLCError : uint8
{
	None,
	InvalidPath,
	RuntimeUnavailable,
	PlaybackFailed,
	UnsupportedVideo,
	InvalidStreamUrl,
	ConnectionTimeout,
	StreamInterrupted
};

UENUM(BlueprintType)
enum class ELBVLCStreamTransport : uint8
{
	TCP,
	UDP
};

UENUM(BlueprintType)
enum class ELBVLCEndBehavior : uint8
{
	KeepLastFrame,
	ClearVideo
};

UENUM(BlueprintType)
enum class ELBVLCDecodeMode : uint8
{
	Unknown,
	Software,
	HardwareDXVA2
};

USTRUCT(BlueprintType)
struct FLBVLCVideoLimits
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="LBVLC", meta=(ToolTip="Maximum texture width and height. Larger sources are scaled to fit without stretching or upscaling."))
	FIntPoint MaxOutputResolution = FIntPoint(1920, 1080);

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="LBVLC", meta=(ToolTip="Sources above this width or height are rejected. Streaming formats can include up to a 16-pixel alignment block."))
	FIntPoint MaxSourceResolution = FIntPoint(4096, 2304);
};

USTRUCT(BlueprintType)
struct FLBVLCStreamOptions
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="LBVLC")
	ELBVLCStreamTransport RtspTransport = ELBVLCStreamTransport::TCP;

	// Maximum wait for the first frame or the next frame of an active stream.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="LBVLC", meta=(ClampMin="1", ClampMax="120"))
	float TimeoutSeconds = 10.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="LBVLC", meta=(ClampMin="0", ClampMax="10000"))
	int32 NetworkCachingMs = 500;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="LBVLC")
	bool bAutoReconnect = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="LBVLC", meta=(ClampMin="0.1", ClampMax="60"))
	float ReconnectDelaySeconds = 2.0f;

	// Zero allows unlimited retries. Receiving a frame replenishes the retry budget.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="LBVLC", meta=(ClampMin="0"))
	int32 MaxReconnectAttempts = 3;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FLBVLCStateChanged, ELBVLCState, State);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FLBVLCPlaybackError, ELBVLCError, Error, const FString&, Message);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FLBVLCTextureChanged, UTexture2D*, Texture);
DECLARE_DYNAMIC_MULTICAST_DELEGATE(FLBVLCPlaybackEnded);

UCLASS(BlueprintType)
class LBVLC_API ULBVLCPlayer final : public UObject
{
	GENERATED_BODY()

public:
	// 公开接口在游戏线程调用。Blueprint 持有者需保留播放器引用。
	UFUNCTION(BlueprintCallable, Category="LBVLC", meta=(DefaultToSelf="Owner"))
	static ULBVLCPlayer* CreatePlayer(UObject* Owner);

	UFUNCTION(BlueprintCallable, Category="LBVLC")
	void OpenFile(const FString& FilePath);

	UFUNCTION(BlueprintCallable, Category="LBVLC", meta=(AutoCreateRefTerm="Options"))
	void OpenStream(const FString& Url, const FLBVLCStreamOptions& Options);

	// Limits are applied when opening or reconnecting; the active decoder keeps its current format.
	UFUNCTION(BlueprintCallable, Category="LBVLC")
	void SetVideoLimits(const FLBVLCVideoLimits& Limits);

	// 在下一次打开、重播或重连时应用。
	UFUNCTION(BlueprintCallable, Category="LBVLC")
	void SetPreferHardwareDecoding(bool bPreferHardware);

	UFUNCTION(BlueprintPure, Category="LBVLC")
	ELBVLCDecodeMode GetDecodeMode() const { return DecodeMode; }

	// Starts the current local file again, including after Stop or Ended.
	UFUNCTION(BlueprintCallable, Category="LBVLC")
	bool Replay();

	UFUNCTION(BlueprintPure, Category="LBVLC")
	bool CanReplay() const { return !bWorldClosed && !bNetworkSource && !Source.IsEmpty(); }

	UFUNCTION(BlueprintCallable, Category="LBVLC")
	void SetLooping(bool bEnabled) { bLooping = bEnabled; }

	bool IsLooping() const { return bLooping; }

	UFUNCTION(BlueprintCallable, Category="LBVLC")
	void SetEndBehavior(ELBVLCEndBehavior Behavior) { EndBehavior = Behavior; }

	UFUNCTION(BlueprintCallable, Category="LBVLC")
	bool Seek(float Seconds);

	UFUNCTION(BlueprintCallable, Category="LBVLC")
	void SetVolume(float Volume);

	UFUNCTION(BlueprintCallable, Category="LBVLC")
	void SetMuted(bool bMuted);

	UFUNCTION(BlueprintCallable, Category="LBVLC")
	void SetPlaybackRate(float Rate);

	UFUNCTION(BlueprintPure, Category="LBVLC")
	float GetTime() const { return TimeSeconds; }

	UFUNCTION(BlueprintPure, Category="LBVLC")
	float GetDuration() const { return DurationSeconds; }

	UFUNCTION(BlueprintPure, Category="LBVLC")
	bool IsSeekable() const { return bSeekable; }

	UFUNCTION(BlueprintPure, Category="LBVLC")
	bool CanPause() const { return bCanPause; }

	UFUNCTION(BlueprintPure, Category="LBVLC")
	float GetBufferingPercent() const { return BufferingPercent; }

	UFUNCTION(BlueprintPure, Category="LBVLC")
	float GetVolume() const { return Volume; }

	UFUNCTION(BlueprintPure, Category="LBVLC")
	bool IsMuted() const { return bMuted; }

	UFUNCTION(BlueprintPure, Category="LBVLC")
	float GetPlaybackRate() const { return PlaybackRate; }

	UFUNCTION(BlueprintCallable, Category="LBVLC")
	void SetPaused(bool bPaused);

	UFUNCTION(BlueprintCallable, Category="LBVLC")
	void Stop();

	UFUNCTION(BlueprintPure, Category="LBVLC")
	ELBVLCState GetState() const { return State; }

	UFUNCTION(BlueprintPure, Category="LBVLC")
	ELBVLCError GetLastError() const { return LastError; }

	UFUNCTION(BlueprintPure, Category="LBVLC")
	UTexture2D* GetVideoTexture() const { return VideoTexture; }

	UFUNCTION(BlueprintPure, Category="LBVLC")
	float GetVideoAspectRatio() const { return VideoAspectRatio; }

	UPROPERTY(BlueprintAssignable, Category="LBVLC")
	FLBVLCStateChanged OnStateChanged;

	UPROPERTY(BlueprintAssignable, Category="LBVLC")
	FLBVLCPlaybackError OnPlaybackError;

	UPROPERTY(BlueprintAssignable, Category="LBVLC")
	FLBVLCTextureChanged OnTextureChanged;

	UPROPERTY(BlueprintAssignable, Category="LBVLC")
	FLBVLCPlaybackEnded OnPlaybackEnded;

	virtual void BeginDestroy() override;

private:
	friend struct FLBVLCAudioTestAccess;
	friend class ULBVLCMonitorSession;
	friend class ULBVLCMonitorSource;

	static bool NormalizeStreamUrl(const FString& Url, FString& Address);
	bool Tick(float DeltaSeconds);
	void OpenStreamInternal(const FString& Url, const FLBVLCStreamOptions& Options);
	void OpenSource(FString Source, bool bNetwork, const FLBVLCStreamOptions& Options, ELBVLCError ValidationError);
	bool AdoptReadyStream(ULBVLCPlayer& Candidate, bool bAutoReconnect);
	void StopInternal();
	void StartAttempt(ELBVLCError ValidationError = ELBVLCError::None);
	void ResetTimeline();
	void ApplyControls();
	void EnsureTicking();
	void HandleWorldCleanup(UWorld* World, bool bSessionEnded, bool bCleanupResources);
	void SetTexture(UTexture2D* Texture);
	void UpdateState(ELBVLCState NewState);

	TSharedPtr<FLBVLCWorker, ESPMode::ThreadSafe> Worker;
	TSharedPtr<FLBVLCChannel, ESPMode::ThreadSafe> Channel;
	TWeakPtr<FLBVLCUpload, ESPMode::ThreadSafe> UploadsInFlight[2];
	FTSTicker::FDelegateHandle TickHandle;
	FDelegateHandle WorldCleanupHandle;
	TWeakObjectPtr<UWorld> PlaybackWorld;
	uint64 Request = 0;
	uint64 StopRevision = 0;
	FString Source;
	FLBVLCStreamOptions StreamOptions;
	FLBVLCVideoLimits VideoLimits;
	double RetryAt = 0.0;
	double AttemptStartedAt = 0.0;
	int32 Retries = 0;
	ELBVLCState State = ELBVLCState::Idle;
	ELBVLCError LastError = ELBVLCError::None;
	float VideoAspectRatio = 0.0f;
	float TimeSeconds = 0.0f;
	float DurationSeconds = 0.0f;
	float BufferingPercent = 0.0f;
	ELBVLCDecodeMode DecodeMode = ELBVLCDecodeMode::Unknown;
	bool bPreferHardwareDecoding = false;
	float Volume = 1.0f;
	float PlaybackRate = 1.0f;
	ELBVLCEndBehavior EndBehavior = ELBVLCEndBehavior::KeepLastFrame;
	bool bNetworkSource = false;
	bool bMonitorManaged = false;
	bool bLooping = false;
	bool bMuted = false;
	bool bSeekable = false;
	bool bCanPause = false;
	bool bWorldClosed = false;

	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> VideoTexture;
};
