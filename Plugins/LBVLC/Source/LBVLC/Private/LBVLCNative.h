#pragma once

#include "CoreMinimal.h"
#include <vlc/vlc.h>

// 使用函数地址表，使缺失的 DLL 或导出可以作为播放错误处理。
#define LBVLC_NATIVE_FUNCTIONS(X) \
	X(libvlc_get_version) \
	X(libvlc_new) \
	X(libvlc_release) \
	X(libvlc_media_new_path) \
	X(libvlc_media_new_location) \
	X(libvlc_media_add_option) \
	X(libvlc_media_parse_with_options) \
	X(libvlc_media_get_parsed_status) \
	X(libvlc_media_parse_stop) \
	X(libvlc_media_tracks_get) \
	X(libvlc_media_tracks_release) \
	X(libvlc_media_release) \
	X(libvlc_media_player_new_from_media) \
	X(libvlc_media_player_release) \
	X(libvlc_media_player_play) \
	X(libvlc_media_player_stop) \
	X(libvlc_media_player_set_pause) \
	X(libvlc_media_player_can_pause) \
	X(libvlc_media_player_get_time) \
	X(libvlc_media_player_get_length) \
	X(libvlc_media_player_is_seekable) \
	X(libvlc_media_player_set_time) \
	X(libvlc_media_player_set_rate) \
	X(libvlc_audio_set_volume) \
	X(libvlc_audio_get_volume) \
	X(libvlc_audio_set_mute) \
	X(libvlc_audio_get_mute) \
	X(libvlc_audio_get_track) \
	X(libvlc_audio_set_track) \
	X(libvlc_audio_get_track_description) \
	X(libvlc_track_description_list_release) \
	X(libvlc_media_player_event_manager) \
	X(libvlc_event_attach) \
	X(libvlc_event_detach) \
	X(libvlc_video_set_callbacks) \
	X(libvlc_video_set_format_callbacks)

class FLBVLCNative final
{
public:
	~FLBVLCNative();
	libvlc_instance_t* GetInstance(FString& OutError);
	bool CanTryDXVA2() const { return bHasDXVA2Modules; }

#define LBVLC_DECLARE(Name) decltype(&::Name) Name = nullptr;
	LBVLC_NATIVE_FUNCTIONS(LBVLC_DECLARE)
#undef LBVLC_DECLARE

private:
	bool Load(FString& OutError);
	void Unload();
	FCriticalSection InitMutex;
	libvlc_instance_t* Instance = nullptr;
	void* Core = nullptr;
	void* VLC = nullptr;
	bool bHasDXVA2Modules = false;
};
