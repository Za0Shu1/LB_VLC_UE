#pragma once

#include "Components/Widget.h"
#include "LBVLCMonitor.h"
#include "LBVLCPlayerWidget.generated.h"

class SImage;
struct FSlateBrush;

UCLASS(meta=(DisplayName="LBVLC Player"))
class LBVLC_API ULBVLCPlayerWidget : public UWidget
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category="LBVLC", meta=(ToolTip="Absolute path to a local MP4 file, or a path relative to the project directory."))
	FString VideoFilePath;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="LBVLC", meta=(DisplayName="Stream URL", ToolTip="RTSP or RTMP URL. Leave blank to use the local video file path."))
	FString StreamUrl;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="LBVLC")
	FLBVLCStreamOptions StreamOptions;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="LBVLC")
	FLBVLCVideoLimits VideoLimits;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="LBVLC", meta=(DisplayName="优先硬件解码", ToolTip="下次打开或重播时优先使用 DXVA2，不能使用时自动回退软件解码。"))
	bool bPreferHardwareDecoding = false;

	UFUNCTION(BlueprintCallable, Category="LBVLC")
	void SetPreferHardwareDecoding(bool bPreferHardware);

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="LBVLC|音频", meta=(DisplayName="静音",
		ToolTip="设置此控件独立播放器的初始静音状态。共享监控会话通过播放器控制。"))
	bool bMuted = false;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="LBVLC|音频", meta=(DisplayName="音量",
		ClampMin="0.0", ClampMax="1.0", UIMin="0.0", UIMax="1.0"))
	float Volume = 1.0f;

	UFUNCTION(BlueprintCallable, Category="LBVLC|音频")
	void SetMuted(bool bNewMuted);

	UFUNCTION(BlueprintCallable, Category="LBVLC|音频")
	void SetVolume(float NewVolume);

	UPROPERTY(EditAnywhere, Category="LBVLC")
	bool bLoop = false;

	UPROPERTY(EditAnywhere, Category="LBVLC")
	ELBVLCEndBehavior EndBehavior = ELBVLCEndBehavior::KeepLastFrame;

	UPROPERTY(EditAnywhere, Category="LBVLC", meta=(ToolTip="Start playback when the widget is constructed in a game world."))
	bool bAutoPlay = false;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="LBVLC|监控", meta=(DisplayName="监控片源"))
	TObjectPtr<ULBVLCMonitorSource> MonitorSource;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="LBVLC|监控", meta=(DisplayName="初始码流"))
	ELBVLCMonitorStream MonitorStream = ELBVLCMonitorStream::Sub;

	UFUNCTION(BlueprintCallable, Category="LBVLC|监控")
	void SetMonitorSource(ULBVLCMonitorSource* Source);

	// 切换页面或宫格/详情时，由持有控件的蓝图同步显示状态。
	UFUNCTION(BlueprintCallable, Category="LBVLC|监控")
	void SetMonitorView(bool bVisible, ELBVLCMonitorStream Stream);

	UFUNCTION(BlueprintPure, Category="LBVLC|监控")
	ELBVLCMonitorStream GetActiveMonitorStream() const;

	UFUNCTION(BlueprintCallable, Category="LBVLC")
	ULBVLCPlayer* GetPlayer();

	virtual void SetVisibility(ESlateVisibility InVisibility) override;
	virtual void ReleaseSlateResources(bool bReleaseChildren) override;

#if WITH_EDITOR
	virtual const FText GetPaletteCategory() override;
#endif

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;
	virtual void OnWidgetRebuilt() override;

	ULBVLCPlayer* GetExistingPlayer() const { return MonitorSource ? GetMonitorPlayer() : Player.Get(); }

private:
	ULBVLCPlayer* GetMonitorPlayer() const { return Monitor ? Monitor->GetPlayer() : nullptr; }
	void RefreshMonitorView();
	void DetachMonitor();

	UFUNCTION()
	void UpdateImage(UTexture2D* Texture);

	UPROPERTY(Transient)
	TObjectPtr<ULBVLCPlayer> Player;

	UPROPERTY(Transient)
	TObjectPtr<ULBVLCMonitorSession> Monitor;

	bool bMonitorRequested = false;
	bool bMonitorPageVisible = true;
	TSharedPtr<FSlateBrush> Brush;
	TSharedPtr<SImage> Image;
};
