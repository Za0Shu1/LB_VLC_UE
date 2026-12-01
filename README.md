# LB_VLC_UE

LBVLC 是面向 Unreal Engine 5.4 / Win64 的 UMG 视频播放插件。它支持本地 MP4 和 RTSP、RTMP 直播，仓库包含 `VLCTestPJ` 测试工程及 UMG 示例。

## 准备 LibVLC

使用现有的 **LibVLC 3.0.20 x64** 第三方包。将完整的 `include` 和 `Release` 目录放到 `Plugins/LBVLC/Source/ThirdParty/LibVLC/`。最终目录结构至少包含：

```text
Plugins/LBVLC/Source/ThirdParty/LibVLC/
├── include/vlc/vlc.h
└── Release/
    ├── libvlc.dll
    ├── libvlccore.dll
    └── plugins/
```

第三方包可从原有工程的 LibVLC 第三方目录复制。构建会按 `LBVLC.Build.cs` 的清单部署运行时文件。LibVLC 头文件和二进制未提交，仓库的 MIT 许可证适用于本项目代码和文档。

## 在 UE 中试播

1. 用 UE 5.4 打开 `VLCTestPJ.uproject`。首次打开时按提示编译项目模块。
2. 在内容浏览器开启 **显示插件内容**，找到 LBVLC 下的 `LV_VLC_TestMap`（测试关卡）和 `WBP_VlcPlayer`（播放器界面）。
3. 打开测试关卡并启动 PIE。在播放器中可打开默认样片 `Scripts/Caminandes-3-Llamigos.mp4`，也可输入其他本地路径或 RTSP、RTMP 地址。进度条在媒体可定位时启用。自动化测试用素材可通过 `Scripts/New-LBVLCFixtures.ps1` 生成。
4. 在 Widget Blueprint 的 **LBVLC** 分类中拖入 **LBVLC Video**。勾选 **Show Playback Controls** 可显示地址栏、进度条和播放控制。可以在详情面板设置自动播放、循环、结束行为及网络连接参数。蓝图可通过 `Get Player` 调用 `Open File`、`Open Stream`、`Replay`、`Seek`、`Set Volume`、`Set Muted` 和 `Set Playback Rate`，并绑定 `On Playback Ended`、`On State Changed` 与 `On Playback Error`。

RTSP 默认走 TCP，可在 `Stream Options` 中选 UDP。该结构还可配置网络缓存、首帧和断流等待时限、重试次数和间隔。重试次数为 0 时持续重试，直到停止、切源或退出 PIE。

`Open File` 支持项目相对路径（如 `Scripts/Caminandes-3-Llamigos.mp4`）和本地绝对路径（如 `D:/Videos/Test.mp4`）。相对路径以 `FPaths::ProjectDir()` 为基准，默认样片会随测试工程打包。打开网络地址时使用 `Open Stream`。

测试样片为 Blender 的 *Caminandes 3: Llamigos*。[原片](https://www.youtube.com/watch?v=SkVqJ1SGeL0) · [下载来源](https://web1.fernandoruizrico.com/test-audio-and-video/) · [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/)

## 数字孪生画面接入

UMG 控件库的 **LBVLC → LBVLC Player** 只显示等比缩放的视频画面。填写 **Stream URL** 并启用 **Auto Play**，或从蓝图调用 `Get Player → Open Stream`。如果要把画面贴到三维场景的材质，可以直接使用蓝图的 `Create Player`，把 `On Texture Changed` 提供的纹理设置为动态材质的纹理参数。

两个 UMG 控件都可在 **Video Limits** 中设置分辨率。直接使用蓝图播放器时，先调用 `Set Video Limits`，再打开媒体。

- **Max Output Resolution** 默认 `1920 × 1080`。大画面按比例缩到上限内，小画面保留原尺寸。输出还有约 299 万像素的固定上限，用于控制帧缓冲和纹理上传。
- **Max Source Resolution** 默认 `4096 × 2304`。超出上限时返回 `Unsupported Video`。本地文件优先检查可见尺寸。网络流在 LibVLC 提供视频格式时检查，允许解码格式的 16 像素对齐。

输出限额减少帧缓冲和纹理上传。要降低多路流的源解码负载，可以在摄像机上选择低分辨率子码流。

## 用指定视频搭建本机测试流

准备 Windows 版 MediaMTX 和带 `libx264` 的 FFmpeg。[MediaMTX 下载](https://github.com/bluenviron/mediamtx/releases) · [FFmpeg 下载](https://ffmpeg.org/download.html)

双击 `Scripts/Start-LBVLCStreamServer.bat` 后直接回车，可用默认样片向测试关卡的 `rtsp://127.0.0.1:8554/lbvlc` 地址推流。也可以输入其他视频的完整路径，或把文件拖到 BAT 上。需要指定端口或工具路径时，可以从命令行传参，或在仓库根目录用 PowerShell 运行以下命令。

```powershell
.\Scripts\Start-LBVLCStreamServer.ps1 -SourceVideo 'D:\视频\测试片段.mp4' -FFmpegPath 'D:\Tools\ffmpeg\bin\ffmpeg.exe' -MediaMTXPath 'D:\Tools\MediaMTX\mediamtx.exe'
```

如果可执行文件已加入 `PATH`，可省略各自的路径参数。也可将 FFmpeg 和 MediaMTX 分别放在 `Saved/LBVLC/Tools/ffmpeg/ffmpeg.exe` 和 `Saved/LBVLC/Tools/mediamtx/mediamtx.exe`。

脚本会在源视频开始推送后显示两个地址。默认地址为 `rtsp://127.0.0.1:8554/lbvlc` 和 `rtmp://127.0.0.1:1935/lbvlc`，可以直接粘贴到 UE 示例播放器。FFmpeg 会转码成最高 1080p、30 fps 的 H.264，源文件带音轨时输出 AAC。源视频默认循环，按 Ctrl+C 停止。加 `-NoLoop` 可在播完一遍后退出。

可以通过 `-StreamName` 修改地址中的名称。端口占用时使用 `-RtspPort`、`-RtmpPort`、`-RtpPort` 和 `-RtcpPort` 选择其他端口。服务只监听本机，运行日志保存在 `Saved/LBVLC/StreamServer/`。

## 文档

- [使用说明](Plugins/LBVLC/Docs/使用说明.md)
- [需求文档](Plugins/LBVLC/Docs/需求文档.md)
- [技术路线](Plugins/LBVLC/Docs/技术路线.md)
- [实施与验证记录](Plugins/LBVLC/Docs/实施与验证.md)
- [后续计划](TODO.md)
