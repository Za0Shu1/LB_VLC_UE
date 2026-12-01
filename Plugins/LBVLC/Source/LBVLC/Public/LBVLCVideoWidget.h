#pragma once

#include "LBVLCPlayerWidget.h"
#include "LBVLCVideoWidget.generated.h"

UCLASS(meta=(DisplayName="LBVLC Video"))
class LBVLC_API ULBVLCVideoWidget final : public ULBVLCPlayerWidget
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, Category="LBVLC")
	bool bShowPlaybackControls = false;

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;

private:
	void OpenInput(const FString& Input);
	TSharedRef<SWidget> BuildControls(const TSharedRef<SWidget>& Video);
};
