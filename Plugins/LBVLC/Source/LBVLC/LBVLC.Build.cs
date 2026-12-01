using System.IO;
using System.Linq;
using UnrealBuildTool;

public class LBVLC : ModuleRules
{
	public LBVLC(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "UMG" });
		PrivateDependencyModuleNames.AddRange(new[] { "Projects", "RenderCore", "RHI", "Slate", "SlateCore" });
		if (Target.bBuildEditor)
		{
			PrivateDependencyModuleNames.Add("UnrealEd");
		}

		if (Target.Platform == UnrealTargetPlatform.Win64)
		{
			string LibVlcRoot = Path.Combine(PluginDirectory, "Source", "ThirdParty", "LibVLC");
			PrivateIncludePaths.Add(Path.Combine(LibVlcRoot, "include"));
			string RuntimeRoot = Path.Combine(LibVlcRoot, "Release");
			string[] HardwarePlaybackFiles =
			{
				"plugins/codec/libdxva2_plugin.dll",
				"plugins/d3d9/libdirect3d9_filters_plugin.dll",
				"plugins/video_chroma/libchain_plugin.dll",
			};
			bool HasHardwareFiles = System.Array.TrueForAll(HardwarePlaybackFiles,
				FileName => File.Exists(Path.Combine(RuntimeRoot, FileName)));
			// RTSP uses live555. This Win64 VLC build merges RTMP AVIO and FLV demux into libavcodec.
			string[] PlaybackFiles =
			{
				"libvlc.dll",
				"libvlccore.dll",
				"plugins/access/libfilesystem_plugin.dll",
				"plugins/access/liblive555_plugin.dll",
				"plugins/stream_filter/libcache_read_plugin.dll",
				"plugins/demux/libmp4_plugin.dll",
				"plugins/codec/libavcodec_plugin.dll",
				"plugins/packetizer/libpacketizer_h264_plugin.dll",
				"plugins/packetizer/libpacketizer_mpeg4audio_plugin.dll",
				"plugins/video_output/libvmem_plugin.dll",
				"plugins/video_chroma/libswscale_plugin.dll",
				"plugins/audio_output/libmmdevice_plugin.dll",
				"plugins/audio_output/libwasapi_plugin.dll",
				"plugins/audio_output/libdirectsound_plugin.dll",
				"plugins/audio_output/libwaveout_plugin.dll",
				"plugins/audio_output/libadummy_plugin.dll",
				"plugins/audio_filter/libaudio_format_plugin.dll",
				"plugins/audio_filter/libsimple_channel_mixer_plugin.dll",
				"plugins/audio_filter/libtrivial_channel_mixer_plugin.dll",
				"plugins/audio_filter/libsamplerate_plugin.dll",
				"plugins/audio_filter/libspeex_resampler_plugin.dll",
				"plugins/audio_filter/libugly_resampler_plugin.dll",
				"plugins/audio_filter/libscaletempo_plugin.dll",
				"plugins/audio_mixer/libfloat_mixer_plugin.dll",
			};
			if (HasHardwareFiles)
			{
				PlaybackFiles = PlaybackFiles.Concat(HardwarePlaybackFiles).ToArray();
			}
			foreach (string Relative in PlaybackFiles)
			{
				RuntimeDependencies.Add(
					Path.Combine("$(PluginDir)", "Binaries", "ThirdParty", "LibVLC", "Win64Local", Relative),
					Path.Combine(RuntimeRoot, Relative), StagedFileType.NonUFS);
			}
		}
	}
}
