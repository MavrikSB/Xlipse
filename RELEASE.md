# Xlipse 0.5-xlipse14

Liquid Glass is back as a choice, haptics feel more like an iPhone, and the experimental switch that could freeze 0.5-xlipse13 is gone.

## What's new since 0.5-xlipse10

- **Liquid Glass is on by default again.** iOS 27 looks the way it does on an iPhone. In Settings, "Liquid Glass" can be turned off: glass and blurs become solid tints (iOS's Reduce Transparency), which roughly halves the GPU work of iOS's window server and makes everything smoother.
- **New "Motion" switch.** Full keeps iOS's zooms and parallax; Reduced turns them into fades (iOS's Reduce Motion) for a lighter load. Full by default.
- **Haptics closer to an iPhone.** Sharp iOS taps play as crisp clicks and ticks, soft ones as the motor's softer low tick, and heavy soft taps as a fuller double tap, like iOS's heavy impact.
- **Better logs for performance work.** The GPU host now writes its counters every 10 seconds, so shared logs show where each frame's time goes.

## Fixes

- **Removed "Fast pipeline linking" from 0.5-xlipse13.** With it on, the phone could freeze to a black screen. It is gone from Settings and from the GPU code, so it can no longer turn on. If you installed 0.5-xlipse13, update to this version.

## Tips for the smoothest iOS

- Settings → Display → Interface size **346**. iOS then draws at 1038 px wide, which fits the S24's 1080-px screen, instead of 1170 px.
- Keep **Xclipse GPU paths** off: on, iOS builds about five times as many GPU pipelines and stutters more.
- The first visit to each screen can stutter once while its GPU pipelines are compiled; they are kept for every boot after.

## Install

1. If your phone is stuck on a black screen from 0.5-xlipse13, hold the side button and volume down for about 10 seconds to restart it.
2. Download `Xlipse-0.5-xlipse14.apk` below and install it from your file manager **before** opening Xlipse, since Xlipse starts iOS as soon as it opens.
3. It updates Xlipse in place; iOS and your data stay.

Needs a Samsung phone with an Exynos chip and an Xclipse GPU (Exynos 2200, 2400/2400e, 2500, 2600). On other phones Xlipse doesn't start.

If something looks wrong, share your logs from Settings → Share logs.

---

# Xlipse 0.5-xlipse14

液态玻璃回归为可选项，触感反馈更接近 iPhone，0.5-xlipse13 中可能导致卡死的实验性开关已移除。

## 自 0.5-xlipse10 以来的新功能

- **液态玻璃默认重新开启。** iOS 27 的外观与 iPhone 相同。在设置中可以关闭“液态玻璃”：玻璃和模糊变为纯色（iOS 的“降低透明度”），可让 iOS 窗口服务器的 GPU 负担大约减半，整体更流畅。
- **新增“动态效果”开关。** “完整”保留 iOS 的缩放和视差效果；“减弱”将其改为淡入淡出（iOS 的“减弱动态效果”），负担更轻。默认为“完整”。
- **触感反馈更接近 iPhone。** iOS 中清脆的轻触表现为干脆的点击，柔和的轻触使用马达更柔和的低频振动，较重的柔和轻触则是更饱满的双击，类似 iOS 的重度冲击反馈。
- **日志更适合性能分析。** GPU 主机现在每 10 秒写入一次计数，分享的日志能显示每一帧的时间花在哪里。

## 修复

- **移除 0.5-xlipse13 中的“快速管线链接”。** 开启后手机可能卡死并黑屏。它已从设置和 GPU 代码中移除，不会再被开启。如果你安装了 0.5-xlipse13，请更新到此版本。

## 让 iOS 最流畅的建议

- 设置 → 显示 → 界面尺寸设为 **346**。iOS 将以 1038 像素宽度绘制，正好适合 S24 的 1080 像素屏幕，而不是 1170 像素。
- 保持 **Xclipse GPU 路径**关闭：开启后 iOS 会构建约五倍数量的 GPU 管线，卡顿更多。
- 首次进入每个界面时可能会卡顿一次，因为需要编译其 GPU 管线；之后每次启动都会保留。

## 安装

1. 如果手机因 0.5-xlipse13 卡在黑屏，请同时按住侧边键和音量减键约 10 秒重启手机。
2. 下载下方的 `Xlipse-0.5-xlipse14.apk`，并在打开 Xlipse **之前**通过文件管理器安装，因为 Xlipse 一打开就会启动 iOS。
3. 它会就地更新 Xlipse，iOS 和你的数据都会保留。

需要搭载 Exynos 芯片和 Xclipse GPU 的三星手机（Exynos 2200、2400/2400e、2500、2600）。在其他手机上 Xlipse 无法启动。

如有问题，请在设置 → 分享日志中分享你的日志。
