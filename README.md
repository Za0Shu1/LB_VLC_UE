# LB_VLC_UE

LBVLC 是面向 Unreal Engine 5.4 / Win64 的 UMG 视频播放插件。当前支持本地 MP4（H.264，可选 AAC 音频）、自动播放、暂停、继续、停止和切换片源。仓库包含 `VLCTestPJ` 测试工程及 UMG 示例。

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
3. 打开 `WBP_VlcPlayer`，选中 **LBVLC 视频**控件，在 **详情 → LBVLC** 填写自己的本地 MP4 路径并勾选 **自动播放**。打开测试关卡后点击 **播放（Play）**。
4. 接入自己的界面时，把 **LBVLC 视频**拖进 Widget Blueprint。需要按钮控制时，用控件的 `Get Player` 调用 `Open File`、`Set Paused` 或 `Stop`。

测试关卡引用的本地媒体文件需要自行准备。可以在 UMG 中将路径改为自己的 MP4。

## 文档

- [需求文档](Plugins/LBVLC/Docs/需求文档.md)
- [技术路线](Plugins/LBVLC/Docs/技术路线.md)
- [实施与验证记录](Plugins/LBVLC/Docs/实施与验证.md)
- [后续计划](TODO.md)
