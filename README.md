# LB_VLC_UE

LBVLC 是面向 Unreal Engine 5.4 / Win64 的视频播放插件，支持本地 MP4、RTSP 和 RTMP。可在 UMG 显示画面，也可将视频纹理传给场景材质。软件解码默认开启，硬解优先可按播放器配置。

仓库根目录的 `VLCTestPJ.uproject` 是示例工程，插件位于 `Plugins/LBVLC/`。

## 准备 LibVLC

从 Git 新检出后，准备 **LibVLC 3.0.20 x64** 的 `include` 和 `Release`。如果已有正常运行的工程，可以直接复用它的同版本第三方包。将文件放到插件目录下，保留原有目录层级。

```text
Plugins/LBVLC/Source/ThirdParty/LibVLC/
├── include/vlc/vlc.h
└── Release/
    ├── libvlc.dll
    ├── libvlccore.dll
    └── plugins/
```

LibVLC 文件在本地准备，构建按 `LBVLC.Build.cs` 的清单复制并暂存运行时文件。仓库的 MIT 许可证适用于本项目代码和文档。

Windows DXVA2 硬解需要同一版本运行库中的 `plugins/codec/libdxva2_plugin.dll`、`plugins/d3d9/libdirect3d9_filters_plugin.dll` 和 `plugins/video_chroma/libchain_plugin.dll`。三项齐全时随插件部署。缺少硬解模块时仍可正常软解。

## 在 UE 中试播

1. 用 UE 5.4 打开 `VLCTestPJ.uproject`。首次打开时按提示编译项目模块。
2. 在内容浏览器开启 **显示插件内容**，找到 LBVLC 下的 `LV_VLC_TestMap`（测试关卡）和 `WBP_VlcPlayer`（播放器界面）。
3. 打开测试关卡并启动 PIE。在播放器中可打开默认样片 `Scripts/Caminandes-3-Llamigos.mp4`，也可输入其他本地路径或 RTSP、RTMP 地址。进度条在媒体可定位时启用。自动化测试用素材可通过 `Scripts/New-LBVLCFixtures.ps1` 生成。
4. 默认出画后控制栏显示 **Software**。勾选 **HW decode** 后点 **Open** 或 **Replay**。出画后显示 **DXVA2** 表示走硬解，显示 **Software** 表示走软解。详情面板也可设置 **优先硬件解码**，硬解不可用时自动回退。

测试样片为 Blender 的 *Caminandes 3: Llamigos*。[原片](https://www.youtube.com/watch?v=SkVqJ1SGeL0) · [下载来源](https://web1.fernandoruizrico.com/test-audio-and-video/) · [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/)

## 试播监控流

准备 MediaMTX 和 FFmpeg 后双击 `Scripts/Start-LBVLCStreamServer.bat`，回车选默认视频，输入 `y` 同时输出主、子码流。监控片源可以在编辑器里配置，也可以在接口返回地址后由蓝图创建。 [摄像头配置与验证](Plugins/LBVLC/Docs/使用说明.md#接入摄像头监控)

## 文档

- UMG、蓝图、场景材质和本机推流。 [使用说明](Plugins/LBVLC/Docs/使用说明.md)
- 功能范围、播放行为和验收要求。 [需求文档](Plugins/LBVLC/Docs/需求文档.md)
- 运行时依赖、线程模型、硬解回退和纹理上传。 [技术路线](Plugins/LBVLC/Docs/技术路线.md)
- 构建、回归、手动试播和性能对照。 [实施与验证记录](Plugins/LBVLC/Docs/实施与验证.md)
- 待验证和待实现事项。 [后续计划](TODO.md)
