#pragma once

#include "CoreMinimal.h"

namespace LBVLCDiagnostics
{
	extern TAtomic<int32> Sessions;
	extern TAtomic<int32> DecodeBuffers;
	extern TAtomic<int32> FrameSlots;
	extern TAtomic<int64> CpuFrameBytes;
	extern TAtomic<int32> Uploads;
	extern TAtomic<int64> PresentedFrames;
	extern TAtomic<int64> SubmittedFrames;
}
