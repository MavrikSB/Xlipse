# Xlipse 0.5-xlipse13

An experimental fix for the stutter when a screen opens for the first time.

## What's new

- **New "Fast pipeline linking" switch (experimental, off by default).** Every new screen makes the GPU build drawing pipelines, and on the Xclipse each one took about 9 ms. On a single boot that added up to 2 to 7 seconds of compiling. With the switch on, the GPU links new pipelines from shader pieces it already compiled, so opening new screens stutters less. Turn it on in Settings, start iOS, and if anything draws wrong, turn it off again.
- **Tip for more speed:** Settings → Display → Interface size 346, and keep Xclipse GPU paths off.

## Install

1. Download `Xlipse-0.5-xlipse13.apk` below and open it on your phone.
2. It updates Xlipse in place; iOS and your data stay.
3. Turn on Settings → Fast pipeline linking, then start iOS.

Needs a Samsung phone with an Exynos chip and an Xclipse GPU (Exynos 2200, 2400/2400e, 2500, 2600). On other phones Xlipse doesn't start.

Please share your logs from Settings → Share logs after trying it.

---

# Xlipse 0.5-xlipse13

针对首次打开界面时卡顿的实验性修复。

## 新功能

- **新增“快速管线链接”开关（实验性，默认关闭）。** 每个新界面都需要 GPU 构建绘制管线，在 Xclipse 上每条约需 9 毫秒，一次启动累计编译 2 到 7 秒。开启后，GPU 会用已编译的着色器片段链接新管线，打开新界面时卡顿更少。在设置中开启后启动 iOS；如有内容绘制错误，请再次关闭。
- **提速建议：** 设置 → 显示 → 界面尺寸设为 346，并保持 Xclipse GPU 路径关闭。

## 安装

1. 下载下方的 `Xlipse-0.5-xlipse13.apk` 并在手机上打开。
2. 它会就地更新 Xlipse，iOS 和你的数据都会保留。
3. 开启设置 → 快速管线链接，然后启动 iOS。

需要搭载 Exynos 芯片和 Xclipse GPU 的三星手机（Exynos 2200、2400/2400e、2500、2600）。在其他手机上 Xlipse 无法启动。

试用后请在设置 → 分享日志中分享你的日志。
