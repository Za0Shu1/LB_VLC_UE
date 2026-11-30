#pragma once

#include "CoreMinimal.h"
#include "Components/Widget.h"
#include "LBVLCPlayer.h"
#include "Styling/SlateBrush.h"
#include "LBVLCVideoWidget.generated.h"

class UTexture2D;
class SImage;

UCLASS(meta=(DisplayName="LBVLC 视频"))
class LBVLC_API ULBVLCVideoWidget final : public UWidget
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category="LBVLC", meta=(DisplayName="视频路径", ToolTip="本地 MP4 文件的绝对路径，或相对于项目目录的路径。"))
	FString VideoFilePath;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="LBVLC", meta=(DisplayName="网络流地址", ToolTip="填写 RTSP 或 RTMP 地址时使用网络流，否则使用本地视频路径。"))
	FString StreamUrl;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="LBVLC")
	FLBVLCStreamOptions StreamOptions;

	UPROPERTY(EditAnywhere, Category="LBVLC", meta=(DisplayName="循环播放"))
	bool bLoop = false;

	UPROPERTY(EditAnywhere, Category="LBVLC", meta=(DisplayName="结束行为"))
	ELBVLCEndBehavior EndBehavior = ELBVLCEndBehavior::KeepLastFrame;

	UPROPERTY(EditAnywhere, Category="LBVLC", meta=(DisplayName="显示播放控件"))
	bool bShowPlaybackControls = false;

	UPROPERTY(EditAnywhere, Category="LBVLC", meta=(DisplayName="自动播放", ToolTip="在游戏或 PIE 中构建控件时播放视频，UMG 设计器中仅显示占位画面。"))
	bool bAutoPlay = false;

	UFUNCTION(BlueprintCallable, Category="LBVLC")
	ULBVLCPlayer* GetPlayer();

	virtual void ReleaseSlateResources(bool bReleaseChildren) override;

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;
	virtual void OnWidgetRebuilt() override;

private:
	void OpenInput(const FString& Input);
	TSharedRef<SWidget> BuildControls(const TSharedRef<SWidget>& Video);

	UFUNCTION()
	void UpdateImage(UTexture2D* Texture);

	UPROPERTY(Transient)
	TObjectPtr<ULBVLCPlayer> Player;

	TSharedPtr<FSlateBrush> Brush;
	TSharedPtr<SImage> Image;
};
