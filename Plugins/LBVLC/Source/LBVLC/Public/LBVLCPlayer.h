#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "UObject/Object.h"
#include "LBVLCPlayer.generated.h"

class FLBVLCChannel;
class FLBVLCWorker;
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
	Error
};

UENUM(BlueprintType)
enum class ELBVLCError : uint8
{
	None,
	InvalidPath,
	RuntimeUnavailable,
	PlaybackFailed,
	UnsupportedVideo
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FLBVLCStateChanged, ELBVLCState, State);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FLBVLCPlaybackError, ELBVLCError, Error, const FString&, Message);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FLBVLCTextureChanged, UTexture2D*, Texture);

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

	virtual void BeginDestroy() override;

private:
	bool Tick(float DeltaSeconds);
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
	ELBVLCState State = ELBVLCState::Idle;
	ELBVLCError LastError = ELBVLCError::None;
	float VideoAspectRatio = 0.0f;
	bool bWorldClosed = false;

	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> VideoTexture;
};
