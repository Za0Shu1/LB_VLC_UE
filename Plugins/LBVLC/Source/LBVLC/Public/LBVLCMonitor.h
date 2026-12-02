#pragma once

#include "Engine/DataAsset.h"
#include "LBVLCPlayer.h"
#include "Subsystems/WorldSubsystem.h"
#include "LBVLCMonitor.generated.h"

UENUM(BlueprintType)
enum class ELBVLCMonitorStream : uint8
{
	None UMETA(DisplayName="无画面"),
	Main UMETA(DisplayName="主码流"),
	Sub UMETA(DisplayName="子码流")
};

UCLASS(BlueprintType, meta=(DisplayName="LBVLC 监控片源"))
class LBVLC_API ULBVLCMonitorSource final : public UDataAsset
{
	GENERATED_BODY()

public:
	ULBVLCMonitorSource();

	UFUNCTION(BlueprintCallable, Category="LBVLC|监控",
		meta=(DefaultToSelf="Owner", AutoCreateRefTerm="SubUrl", AdvancedDisplay="SettingsTemplate"))
	static ULBVLCMonitorSource* CreateRuntimeMonitorSource(UObject* Owner, const FText& CameraName,
		const FString& MainUrl, const FString& SubUrl, const ULBVLCMonitorSource* SettingsTemplate = nullptr);

	// 两个地址一起校验，失败时保留现有配置。
	UFUNCTION(BlueprintCallable, Category="LBVLC|监控", meta=(AutoCreateRefTerm="SubUrl"))
	bool SetRuntimeStreamUrls(const FString& InMainUrl, const FString& InSubUrl);

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="LBVLC", meta=(DisplayName="摄像头名称"))
	FText CameraName;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="LBVLC", meta=(DisplayName="主码流地址"))
	FString MainUrl;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="LBVLC", meta=(DisplayName="子码流地址"))
	FString SubUrl;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="LBVLC")
	FLBVLCStreamOptions StreamOptions;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="LBVLC")
	FLBVLCVideoLimits VideoLimits;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="LBVLC", meta=(DisplayName="优先硬件解码"))
	bool bPreferHardwareDecoding = false;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="LBVLC", meta=(DisplayName="没有可见显示端时释放"))
	bool bReleaseWhenHidden = false;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="LBVLC", meta=(DisplayName="释放延时（秒）", EditCondition="bReleaseWhenHidden", ClampMin="0"))
	float HiddenReleaseDelaySeconds = 3.0f;
private:
	friend class ULBVLCMonitorSession;
	void GetNormalizedUrls(FString& OutMain, FString& OutSub) const;
	FSimpleMulticastDelegate OnUrlsChanged;
};

UCLASS(BlueprintType)
class LBVLC_API ULBVLCMonitorSession final : public UObject
{
	GENERATED_BODY()

public:
	// 可用同一个播放器绑定纹理、读取状态。码流和启停由显示端请求管理。
	UFUNCTION(BlueprintPure, Category="LBVLC|监控")
	ULBVLCPlayer* GetPlayer() const { return Player; }

	UFUNCTION(BlueprintPure, Category="LBVLC|监控")
	ELBVLCMonitorStream GetActiveStream() const;

	UFUNCTION(BlueprintCallable, Category="LBVLC|监控")
	void SetView(UObject* Consumer, ELBVLCMonitorStream Stream, bool bVisible);

	UFUNCTION(BlueprintCallable, Category="LBVLC|监控")
	void ReleaseView(UObject* Consumer);

private:
	friend class ULBVLCMonitorSubsystem;

	struct FView
	{
		ELBVLCMonitorStream Stream;
		bool bVisible;
	};

	void Initialize(ULBVLCMonitorSource* InSource, UWorld* World);
	void Update(double Now, bool& bProbeSlotAvailable);
	void StopPlayback();
	void CancelProbe();
	void OnSourceUrlsChanged();

	UPROPERTY(Transient)
	TObjectPtr<ULBVLCMonitorSource> Source;

	UPROPERTY(Transient)
	TObjectPtr<ULBVLCPlayer> Player;

	UPROPERTY(Transient)
	TObjectPtr<ULBVLCPlayer> Probe;

	TMap<TWeakObjectPtr<UObject>, FView> Views;
	FString RequestedUrl;
	ELBVLCMonitorStream RequestedStream = ELBVLCMonitorStream::None;
	double HiddenSince = -1.0;
	double NextProbeAt = 0.0;
};

UCLASS()
class LBVLC_API ULBVLCMonitorSubsystem final : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	// 在当前世界按片源资产共享一个会话。以实际显示画面的 Widget 或 Actor 作为 Consumer。
	UFUNCTION(BlueprintCallable, Category="LBVLC|监控")
	ULBVLCMonitorSession* AcquireMonitor(ULBVLCMonitorSource* Source, UObject* Consumer,
		ELBVLCMonitorStream Stream = ELBVLCMonitorStream::Sub, bool bVisible = true);

	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickableWhenPaused() const override { return true; }
	virtual void Deinitialize() override;

protected:
	virtual bool DoesSupportWorldType(EWorldType::Type WorldType) const override;

private:
	UPROPERTY(Transient)
	TMap<TObjectPtr<ULBVLCMonitorSource>, TObjectPtr<ULBVLCMonitorSession>> Sessions;

	double NextUpdate = 0.0;
	bool bClosing = false;
};
