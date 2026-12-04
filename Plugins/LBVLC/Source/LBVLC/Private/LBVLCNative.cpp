#include "LBVLCNative.h"

#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"

FLBVLCNative::~FLBVLCNative()
{
	Unload();
}

libvlc_instance_t* FLBVLCNative::GetInstance(FString& OutError)
{
	FScopeLock Lock(&InitMutex);
	if (!Instance && Load(OutError))
	{
		// DirectSound 按播放器的缓冲区调节音量和静音。禁止回退到共享音频会话的 WASAPI 输出。
		const char* Arguments[] = {"--ignore-config", "--no-video-title-show", "--no-plugins-cache",
			"--avcodec-hw=none", "--no-interact", "--aout=directsound,none", "--no-volume-save"};
		Instance = libvlc_new(UE_ARRAY_COUNT(Arguments), Arguments);
		if (!Instance)
		{
			OutError = TEXT("无法初始化 LibVLC。");
		}
	}
	return Instance;
}

bool FLBVLCNative::Load(FString& OutError)
{
	if (VLC)
	{
		return true;
	}

	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("LBVLC"));
	if (!Plugin)
	{
		OutError = TEXT("找不到 LBVLC 插件目录。");
		return false;
	}
	if (!FPlatformMisc::GetEnvironmentVariable(TEXT("VLC_PLUGIN_PATH")).IsEmpty())
	{
		OutError = TEXT("检测到 VLC_PLUGIN_PATH。请取消该环境变量后重新启动 UE，以使用 LBVLC 随附的模块。");
		return false;
	}
	const FString Runtime = FPaths::ConvertRelativePathToFull(Plugin->GetBaseDir() / TEXT("Binaries/ThirdParty/LibVLC/Win64Local"));
	const FString CorePath = Runtime / TEXT("libvlccore.dll");
	const FString VLCPath = Runtime / TEXT("libvlc.dll");

	Core = FPlatformProcess::GetDllHandle(*CorePath);
	if (!Core)
	{
		OutError = FString::Printf(TEXT("无法加载 LibVLC 运行时：%s"), *CorePath);
		return false;
	}
	VLC = FPlatformProcess::GetDllHandle(*VLCPath);
	if (!VLC)
	{
		OutError = FString::Printf(TEXT("无法加载 LibVLC 运行时：%s"), *VLCPath);
		Unload();
		return false;
	}

#define LBVLC_RESOLVE(Name) \
	Name = reinterpret_cast<decltype(Name)>(FPlatformProcess::GetDllExport(VLC, TEXT(#Name))); \
	if (!Name) \
	{ \
		OutError = TEXT("LibVLC 缺少必需导出：" #Name); \
		Unload(); \
		return false; \
	}
	LBVLC_NATIVE_FUNCTIONS(LBVLC_RESOLVE)
#undef LBVLC_RESOLVE

	const FString Version = UTF8_TO_TCHAR(libvlc_get_version());
	if (!Version.StartsWith(TEXT("3.0.20 ")))
	{
		OutError = FString::Printf(TEXT("LibVLC 版本不匹配，预期 3.0.20，实际 %s。"), *Version);
		Unload();
		return false;
	}
	bHasDXVA2Modules = FPaths::FileExists(Runtime / TEXT("plugins/codec/libdxva2_plugin.dll"))
		&& FPaths::FileExists(Runtime / TEXT("plugins/d3d9/libdirect3d9_filters_plugin.dll"))
		&& FPaths::FileExists(Runtime / TEXT("plugins/video_chroma/libchain_plugin.dll"));
	return true;
}

void FLBVLCNative::Unload()
{
	bHasDXVA2Modules = false;
	if (Instance)
	{
		libvlc_release(Instance);
		Instance = nullptr;
	}

#define LBVLC_RESET(Name) Name = nullptr;
	LBVLC_NATIVE_FUNCTIONS(LBVLC_RESET)
#undef LBVLC_RESET

	if (VLC)
	{
		FPlatformProcess::FreeDllHandle(VLC);
		VLC = nullptr;
	}
	if (Core)
	{
		FPlatformProcess::FreeDllHandle(Core);
		Core = nullptr;
	}
}
