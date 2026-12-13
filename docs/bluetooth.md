# iOS 蓝牙控制器

## 真实蓝牙

在 iPhone14,7 的 24B156 上，系统设置和 CoreBluetooth 使用原生 bluetoothd。ikernel 模拟芯片启动并处理 H4 命令与事件。Android 提供实际无线电和 GATT 连接。开发内核不会把普通广播伪装成耳机或键盘。

| 启动方式 | 无线电来源 | 验证情况 |
| --- | --- | --- |
| 新版主应用传入 `--android-bluetooth` | 同一应用内的 BluetoothLink，双方校验 UID，Android 12 及以上需要附近设备权限 | Java、DEX 和内核编译通过，未在原签名应用上安装 |
| 宿主设置 `IDROID_BT_CONTROLLER=android` | 已配套安装的 Android 服务，双向认证 | 手机实测发现、连接、服务和特征查询、读取 |
| 宿主设置 `IDROID_BT_CONTROLLER=BCM4387C2` | 合成数据 | 仅用于下方发现测试 |

兼容启动需要已配好的手机、相同安装密钥和开发版内核。当前手机停止整个 iDroid 后，原 APK 自行启动会使用自带内核。要重新进入开发版，运行 `scripts/Start-BluetoothDev.ps1 -Serial <ADB设备号>`。脚本会中断当前 iDroid，复用现有数据和 GPU。手机上的 `files/dev/bt/start.sh` 对应 `scripts/boot-bluetooth-dev.sh`，按该机现有 GPU、120 Hz 和 files/panel.port 指定的面板端口配置。已有隔离虚拟屏时加 -DisplayId <屏幕编号>，脚本仅向该屏启动界面。蓝牙和音频仍与 Android 共用。其他设备不能直接套用。恢复原版时在同一条命令末尾添加 `-RestoreOriginal`。单独强停主应用可能留下独立运行的开发内核和 GPU 进程。

## 原生设置排查

在已部署配套开发脚本和内核的手机上，开发启动脚本的 `-TraceBluetooth` 选项会记录蓝牙命令和事件。默认关闭。检查一次打开设置页面前后的增量，避免把开机时的后台 BLE 扫描误算成这次查询。

| 日志 | 能确认的阶段 |
| --- | --- |
| `kCBMsgIdDiscoveryAgentStartScanMsg` | 有客户端请求经典蓝牙扫描，需要结合客户端 PID 确认是否为设置 |
| `bt-hci inquiry mode=` | bluetoothd 已向控制器下发查询 |
| `bt-radio classic report` 和 `bt-radio class=` | Android 返回的经典蓝牙报告已经过控制器，类别来自 Android |
| `bt-hci inquiry complete reports=` | 本轮正常结束时的报告数，包含同一设备的名称或类别更新 |
| `kCBMsgIdDiscoveryAgentDiscoveryEvent` | bluetoothd 发出了发现事件，最终显示还需查看设置页面 |

电脑侧可以单独执行以下回归测试。测试不访问手机，也不改变电脑蓝牙设置。

```sh
javac --release 8 -encoding UTF-8 -d build/bt-tests app/src/dev/idroid/panel/BluetoothReports.java tests/android/BluetoothReportsTest.java
java -cp build/bt-tests dev.idroid.panel.BluetoothReportsTest
javac --release 8 -encoding UTF-8 -d build/bt-tests app/src/dev/idroid/panel/AttRead.java app/src/dev/idroid/panel/AttWrite.java tests/android/AttReadTest.java tests/android/AttWriteTest.java
java -cp build/bt-tests dev.idroid.panel.AttReadTest
java -cp build/bt-tests dev.idroid.panel.AttWriteTest
python3 tests/android/test_gatt_link.py
javac --release 8 -d build/bt-tests app/src/dev/idroid/panel/{BluetoothReports,ClassicSdp,Rfcomm,Avdtp}.java tests/android/ClassicTest.java
java -cp build/bt-tests dev.idroid.panel.ClassicTest
clang++ -std=c++20 -fsyntax-only tests/host/bluetooth_acl_test.cpp
```

最后两项分别使用临时 JVM 替身验证 GattLink 的回调顺序、使用 C++ 静态断言验证分片。两者均不连接真实外设。

## BLE 数据通道

ikernel 在连接句柄 1 上重组固定 ATT 通道的 ACL 分片。单个 L2CAP 包含头最多 251 字节。向 iOS 返回数据时遵守主机报告的单包长度上限。当前 ATT MTU 上限为 185 字节。

长读取使用 Android 返回的属性快照，只有同一句柄的连续 Read Blob 请求可复用。长写入支持从偏移零开始、按顺序替换一个可写特征，最多 512 字节。取消、跨句柄、越界和不连续偏移不会提交已缓存的前缀。Execute Write 提交时发起一次 Android 写入，等待回调后再返回结果。尚未支持多特征原子写入。Android 操作超过 25 秒未返回时断开，防止旧回调完成新请求。

## Windows 实测

1. 在支持外设模式的 Windows 电脑使用 Windows PowerShell 运行 `guest/bluetooth/Test-Peripheral.ps1`。仅在显示 Started 后测试。它发布一个无敏感内容的只读特征，115 秒后停止广播。
2. 在独立的 iOS UIKit 测试目标中使用 `guest/bluetooth/native-read.m`，链接 CoreBluetooth，并填写 NSBluetoothAlwaysUsageDescription。应用只匹配测试服务 UUID，收到回调后查询该服务和特征。它不使用 Android 服务的端口或密钥。
3. 确认屏幕显示从 Windows 特征读取的 `iDroid-Windows-42`。开启 `--log bluetooth` 可检查连接事件和 ATT 读取命令。报告条数不是唯一设备数，iOS 设置会过滤设备。

当前只有单条 BLE 中央角色连接。服务表由 Android 查询，虚拟句柄只在本次连接中有效。Android 实测返回 7 项服务，iOS 无过滤查询返回 5 项，差异尚未逐项核对。ACL 分片、长读取、写入、描述符和通知还需实机复验。内置通道未实现通用多连接、BLE 外设模式及完整的 LE 安全管理。Android 服务被冻结时可能中断，当前开发内核会重试连接。

## 经典蓝牙实测与限制

Android 返回已发现配件的 Wireless iAP [服务 UUID](https://wiomoc.de/misc/posts/mfi_iap.html) 时，控制器在 EIR 和 SDP 中传递该 128 位 UUID。配件使用尾缀 CAFF，手机使用 CAFE。iOS 可通过虚拟 RFCOMM 服务通道 2 发起连接，HFP 使用通道 1。两者的流控和队列独立。配件连接要求 Android 已绑定，真实通道由 Android 通过安全 RFCOMM 按 UUID 解析。桥接层只转发字节，未模拟 iAP2 协商或认证。尚未实测车机连接、iOS 服务识别和配件主动发起的回连。

2026-12-12 在当前手机上启动开发内核，将本机 Windows 临时设为可发现。多次重启后 iOS 原生设置可列出该电脑，类别为 0x2e4104。测试结束后恢复原有可发现状态。普通 BLE 广播和不可发现的电脑都不保证出现在设置中。

2026-12-13 在同一台手机上复测。Windows 与手机通过数字比较配对，Android 负责真实确认和密钥保管。iOS 原生设置的“我的设备”在重启后保留电脑和 AirPods Pro。绑定状态依赖 Android 提供的 getBondStatus、getEncryptionStatus 等接口。内置模式只在实际链路已绑定并加密时签发本地虚拟凭据，不导出蓝牙控制器的物理密钥。虚拟控制器的 LMP 能力只描述桥接端支持的功能。

AirPods Pro 已是 Android 的活动 A2DP 输出时，在 iOS 设置点选耳机，原生 bluetoothd 通过 SDP 及 AVDTP 协商 SBC 并注册音频设备，界面显示“已连接”。关闭详细跟踪、重新启动开发版后手动重连成功。一次启动遇到 launchd 报 asl fd already initialized，重试成功。尚未验证自动回连和从 Android 未连接状态直接唤起耳机。

内置模式一次仅处理一条活动链路。ClassicSdp、Rfcomm 和 Avdtp 处理有限的服务与信令。AudioNexus 仅向 bluetoothd 提供本进程的通道注册与空闲环映射。尚未实现与 coreaudiod 的跨进程 Skywalk 数据交换。离线 JNI 测试将 8 帧 48 kHz SBC 解出 4096 字节 PCM。未做 iOS 到耳机的实声验证。通话、麦克风、入耳检测、电量、降噪、空间音频、弹窗和跨设备切换都未通过实机验收。

构建前把 BlueZ [sbc-2.1](https://www.kernel.org/pub/linux/bluetooth/sbc-2.1.tar.xz) 解压至 work/bt/sbc-2.1。压缩包 SHA256 为 426633cabd7c798236443516dfa8335b47e004b0ef37ff107e0c7ead3299fcc2。scripts/build-bluetooth-sbc.sh 编译解码库并附带许可文件。Skywalk 接口布局参考 XNU bsd/skywalk 的 os_channel_private.h 和 os_nexus_private.h。

## 独立 USB 控制器

开发脚本的 `-UsbBluetooth` 使用配套服务的 `IDROID_BT_CONTROLLER=usb` 路径。自行编译的主应用使用 `--usb-bluetooth`。要求 Android USB Host、单独授权的标准蓝牙 USB 适配器和可认领的接口。不会强制解绑正在使用的驱动。H4 指令、事件、ACL 由原生 bluetoothd 与独立控制器交换。芯片厂商初始化命令在本地处理。语音通道采用独立文件描述符和 usbfs 等时传输，限一条同步连接，未支持 LE ISO。未连接专用适配器，未验证实际 USB 启动、配对、音频和通话。

```sh
javac --release 8 -d build/bt-tests app/src/dev/idroid/panel/HciTransport.java tests/android/HciTransportTest.java
java -cp build/bt-tests dev.idroid.panel.HciTransportTest
python3 tests/android/test_hci_interop.py
```

互操作测试依赖 Python 3.11、bumble 0.0.236、av 18.1.1 和 JDK。两个软件控制器经 Java 传输层测试 LE SMP、GATT、并发 BR/EDR、SDP、RFCOMM、HFP 控制、AVRCP、SBC 编解码及 RTP。未经过 iOS、Android USB 或真实射频。Bumble 不支持写入经典安全连接主机支持命令，测试未验证经典安全连接。

## 无射频测试

适用于 iPhone14,7 的 24B156。仅供独立开发启动使用。普通启动默认关闭，测试不会接入手机射频。

在已准备好固件的开发环境中，停止使用同一数据卷的系统，再从宿主 shell 启动开发版内核。ROOT 和 SCRATCH 分别指固件根目录和独立测试目录。

```sh
IDROID_BT_CONTROLLER=BCM4387C2 ./ikernel --root "$ROOT" --scratch "$SCRATCH" --log bluetooth /sbin/launchd
```

1. 在日志确认 bluetoothd 打开 /dev/idroid-bt-in 和 /dev/idroid-bt-out，随后出现 bt-hci op=0c03 和 bt-hci LE test report。
2. 打开 iOS 设置中的蓝牙，检查 bt-hci inquiry mode=2 和 kCBMsgIdDiscoveryAgentDiscoveryEvent。首次进入应能看到经典蓝牙 iDroid Test 和低功耗键盘 iDroid BLE。
3. 退出并重新进入。实测经典蓝牙重新出现，BLE 可能缺失，即使控制器继续发广播。改变广播序号未消除该现象。
4. 结束开发启动，去掉环境变量恢复原配置。不要用该模式判断附近是否有真实设备。

## 边界

IOKit 提供芯片标识、复位和 ROM 传输完成通知。ikernel 只给 bluetoothd 添加 BT_HCI_TRANSPORT，使用固件自带 VIRT 驱动。两个文件描述符连接同一进程的控制器线程，不监听网络端口。系统设置仍通过原生蓝牙服务获取结果。

此模式只模拟发现流程。厂商配置、统计计数和时序均为测试近似值。两个测试设备都不提供连接。

标准命令与事件格式参考 [Bluetooth Core Vol 4 Part E](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/Core-60/out/en/host-controller-interface/host-controller-interface-functional-specification.html)。厂商接口依据该固件运行期间观察的请求与响应行为。
