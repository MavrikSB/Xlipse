# 无线 CarPlay 的连接路径与验收

目标是让 iDroid 作为手机端，连接支持无线 CarPlay 的车机。已在 Windows 的 WinPlay 现有局域网模式下验证无线投屏和触控。实体车机、音频和持续 60 fps 仍需单独验证。AirPods 的连接结果不能证明车机能够配对或投屏。

按 Apple [开发无线 CarPlay 系统](https://developer.apple.com/videos/play/wwdc2017/717/) 描述的首次蓝牙配对流程，车机先通过蓝牙发现和 iAP2 完成协商。用户确认后，手机获得车机提供的热点信息并加入 Wi-Fi。Bonjour 发现完成后，由车机发起 CarPlay 会话。音视频及后续 iAP2 通信走 Wi-Fi。车机还需要提供定位信息。

## 当前手机上的开发版

2026-12-13 手机虚拟屏验证。使用开发内核的 `-Wifi` 参数后，原生 wifid 绑定 en0。授权后原生设置显示当前连接和附近热点，通用 → CarPlay 车载进入搜索页。冷启动时如果网络状态还未到达，仍可能提示 Wi-Fi 已关闭。尚未验证车机连接。详见 [虚拟网卡](wifi.md)。

手机彻底关闭开发版后，在项目目录运行以下命令。脚本会重启 iDroid，使用已配置的主应用、配套服务和开发内核。已有虚拟屏时可追加 -DisplayId 和屏幕编号。恢复原版可追加 -RestoreOriginal。

~~~powershell
./scripts/Start-BluetoothDev.ps1 -Serial <ADB设备号> -Wifi -IncomingIap
~~~

### 旧数据卷升级排查

若升级后 Android 已启动无线服务，但没有出现 `radio-events` 和 `iap-accept`，先检查虚拟控制器配置和客体文件权限。本次实测中，钥匙串及蓝牙数据库的旧 SQLite `-shm` 文件归属 root，模式为 0600，服务进程检查读写权限时收到 EACCES。信任服务、功耗及后台处理服务也出现了同类错误。

仅在确认上述错误后，停止该实例的所有数据库使用者，备份数据库及其附属文件，再将受影响的 `-shm` 文件移出原目录。保留原数据库和 `-wal`，让 SQLite 在下次启动时重建共享内存。复查新文件的客体属主和蓝牙监听，随后在 WinPlay 中确认实际画面及输入响应。不要在运行时移动这些文件或全局放宽权限。

### WinPlay 1.3.2

应用内启动使用手机模式。首次在 Android 中允许 iDroid 访问“附近的设备”，并为 iOS Wi-Fi 扫描开启仅使用期间的精确位置权限。Android 隐藏当前 Wi-Fi 名称时，蓝牙认证可能通过但网络交接会超时。在 iDroid 设置的“无线 CarPlay”中填写与 Windows 配对的这台手机的本机蓝牙地址，保存后重启 iDroid。地址保存在应用私有目录，不随安装包分发。清除地址并重启可关闭无线 iAP 来连。Android 和 Windows 需处于同一可互通的局域网，在 WinPlay 中选用现有局域网模式。请勿同时运行旧开发版蓝牙代理。

主应用通过 BluetoothLink 连接同 UID 的控制器，WlanLink 在内核启动前写入 Wi-Fi 快照并定时更新。GuestFiles 在旧系统第一次启动时调用内置 fwprep 更新屏幕编码支持。应用启动流程不调用下方的开发脚本。

若无法使用原版签名，可在构建好内核、fwprep、GPU 和来宾组件后运行 `IDROID_WINPLAY_VARIANT=1 scripts/build-apk.sh`。生成的 iDroid WinPlay 使用独立包名 `dev.idroid.winplay`、显示套接字和面板端口。两份应用的数据互相独立，新装的应用需单独准备固件。

已配好开发密钥的手机可以加 `-IncomingIap` 启用 Android 安全 RFCOMM 监听。仅允许已绑定的设备，一次一个连接。省略参数可关闭。启动脚本需与手机上的 start.sh、配套 APK 和内核一同更新。独立开发包里的 PowerShell 脚本在包根目录。

WinPlay 主动连接手机。开发内核把连接请求交给 bluetoothd，收到允许后通过 SDP 查询 iOS 的 Wireless iAP 通道并建立 RFCOMM DLC。链路传输真实字节，配件认证仍由通信双方处理。仅记录收发计数和状态。

启动开发版用 `./scripts/Start-BluetoothDev.ps1 -DisplayId <虚拟屏编号> -WinPlay`。该选项启用来连和 Wi-Fi，按 Android 设备名匹配 WinPlay 已配对的手机，使 iOS 与 Windows 看到相同的控制器地址。需要 fwprep v13 保留按需启动的 rapportd，以及带 0021 补丁的 reims-graphics。旧版驱动的本机验证使用附加的 idroid-event-queue.dylib 提供事件队列，单独更新内核不能替代这一修改。

独立 APK 在小米 15 上经启动器入口冷启动，WinPlay 1.3.2 在现有局域网模式下实测通过投屏、进入设置、上滑列表和返回桌面。测试时未运行开发内核或独立蓝牙代理，ADB 无端口转发。虚拟屏只用于隔离测试。

开发内核实机已通过 iAP2、MFi、pair-setup、pair-verify、SETUP 和 RECORD。在 iOS 设置中启用 Siri 后，合成器能输出原生 CarPlay 桌面。WinPlay 1.3.2 在现有局域网、1280×720、60 fps 配置下已验证原生视频、点击进入设置、上滑滚动列表和返回应用网格。60 fps 是协商值，静态桌面只在画面变化时发帧。音频、双指操作及真实车机未验收。

24B156 的 ftvc 处理依赖硬件编码器的参考帧统计。软件编码缺少这些统计时，视频处理会丢掉已经编码的参考帧。fwprep 为屏幕编码选择标准 AVC，要求共享 IOSurface 缓冲，并在送帧后完成到当前时间戳的编码。手工更新开发版时需先保留原缓存，在停止 iDroid 后用本版 `fwprep cache -patch-only DIR` 更新已准备好的手机共享缓存。DIR 是包含 `dyld_shared_cache_arm64e` 的目录。补丁检查目标指令摘要，版本不匹配时不要强行写入。正常运行不需要调试探针或 ADB 视频转发。

`-WinPlay` 仅为匹配的主显示器注册独立的 HID 触屏。WinPlay 主显示器标识变更时应同步核对启动配置。触控通过原生会话回传，未匹配的设备不会回退为手机主屏输入。

开发者可通过 ADB 检查编码前的画面，窗口只读，帧计数表示预览已显示的帧数。此功能需要可用的 run-as 和 Python 3 的 Tk。只在自己的设备上运行，使用同一 ANDROID_SERIAL。以下步骤需在启动 WinPlay 接收前执行。

```powershell
adb shell run-as dev.idroid.panel mkfifo -m 600 files/dev/bt/cp-live
# 使用当前已创建的虚拟屏编号替换 $displayId
./scripts/Start-BluetoothDev.ps1 -DisplayId $displayId -WinPlay
python tools/carplay_preview.py
```

已存在同名管道时跳过第一步。开发包内的脚本位于包根目录。关闭预览窗口后运行 `adb shell run-as dev.idroid.panel rm -f files/dev/bt/cp-live` 即可停止后续预览。管道内的数据不会写入录像文件。

电脑与手机在同一网络时选「现有局域网」，在 WinPlay 本机输入当前 Wi-Fi 名称和共享密码。热点模式要求 Windows 移动热点实际开启。不可把蓝牙握手当作视频接收成功。

1. 车辆停稳后，使用获准的车机网络。打开 Android 的「iDroid 车机 Wi-Fi」，选择已连接的 Wi-Fi。只有 Android 支持本地双 STA 时才提供「另连车机热点」，需要手动输入 WPA2 信息并经过 Android 授权。本机仅显示已连接网络。没有自动从 iAP2 获取热点信息。
2. 检查 AirPlay 候选的名称、地址与端口，仅选择自己的车机。普通电脑和音箱也可能出现。选择只向开发内核登记一个目标 TCP 端点，不会主动发起 CarPlay 会话。点击断开撤销目标。不会删除手机原有 Wi-Fi 配置。
3. 主应用直接集成时使用同 UID 的文件描述符传递和 Network.bindSocket。已安装的原版主应用签名不同，当前手机使用独立开发配套应用。其 AccessoryRelay 通过认证的本机 TCP 与开发内核交换指定端点的流量。开发脚本启动的 accessory-route 只处理登记与撤销。配套应用在指定 Android Network 上建连，网络丢失时关闭转发。跨应用模式下 getpeername 可能反映回环端点。仅支持一个确认的 TCP 目标，不支持通用 UDP、车机反向连接或多端口媒体传输。
4. 原版 APK 内置的 fwprep 会在自行启动时恢复旧清单。开发启动脚本在 launchd 启动前使用配套 fwprep 恢复按需服务。在手机上实测 carkitd、caraccessoryd、accessoryd 的 15、7、19 个 Mach 服务声明均保留。服务声明不代表已建立会话。

## 已执行的检查

- 手机实测 IPv4 和 IPv6 单播接口、IPv6 组播接口设置与读回、无效接口拒绝、撤销和回环 TCP。模拟 Wi-Fi 切到蜂窝数据后，旧接口读回失败。Android 默认网络为移动数据时，显式选择现有 Wi-Fi 的套接字测试仍通过。
- 手机真实 Bonjour 浏览能发现 AirPlay 候选。未连接未确认的设备。独立配套应用与主应用之间通过本机回环测试双向认证、错误会话拒绝、非阻塞连接、数据往返和撤销。没有用真实车机承载这些数据。
- 在手机隔离目录执行 fwprep 的 TestCarPlayJobsOnDemand、两次启动清单迁移和虚拟屏启动。测试代码见 tests/android/Accessory*Test.java 和 tests/host/accessory_*_test.cpp。开发配套应用与主应用必须事先配好相同的安装密钥，禁止把密钥放进包中。

## 现有实现与缺口

| 环节 | 代码与限制 | 验收条件 |
| --- | --- | --- |
| 蓝牙 | [ClassicSdp.java](../app/src/dev/idroid/panel/ClassicSdp.java) 根据 Android 提供的 UUID 构造有限的服务记录。[Rfcomm.java](../app/src/dev/idroid/panel/Rfcomm.java) 为 HFP 和真实公布 Wireless iAP 服务的已配对设备分配独立通道，支持 iOS 发起的安全 RFCOMM 字节传输。尚未验证 iAP2 会话与车机认证。 | 记录实际车机发现、服务查询、配对及 iAP2 会话建立的结果。iOS 出现启用无线 CarPlay 的提示。拒绝后不得继续加入热点。 |
| Wi-Fi | [NetworkLink.java](../app/src/dev/idroid/panel/NetworkLink.java) 跟踪 Android 默认网络。[bsd_if.cpp](../kernel/bsd_if.cpp) 将其映射到索引 4 的 en0。[iokit.cpp](../kernel/iokit.cpp) 仍提供以太网设备，未提供可由 wifid 控制的无线网卡。 | Android 获得指定车机热点的网络对象。即使热点无互联网，车机流量也走该网络。保留手机其他应用和普通上网流量原有的网络选择。 |
| Bonjour | [idroid-dns.c](../guest/dns/idroid-dns.c) 处理 IPv4 名称解析及配置发布，Android 侧 AccessoryDiscovery 在选定网络上浏览和解析 _airplay._tcp，尚未把候选注入 iOS 原生服务浏览，也未取得可供注册 _carplay-ctrl._tcp 的真实 iOS 端点。 | 在车机链路上双向验证服务公布、发现、解析及撤销。检查多播接口、IPv6 链路本地地址的作用域和服务端口可达性。 |
| 入站连接 | [bsd_net.cpp](../kernel/bsd_net.cpp) 仅接纳本机到访的 TCP 连接，车机无法按普通局域网方式访问 iOS 服务。 | 只为已确认的车机、车机网络及当前会话协商的端口建立受限通道。其他来源、无关系统服务及过期会话仍被隔离。 |
| 音视频与操作 | [现有屏幕和音频链路](architecture.md#host-links-panel--audio) 负责 Android 本机显示、触摸和扬声器输出。尚未验证车载显示、音频输入及车机控制链路。 | 车机显示独立 CarPlay 画面。触控、旋钮、导航播报、音乐、通话麦克风和 Siri 各自实测，并检查中断后的恢复。 |

## 测试顺序

1. 在已完成[开发环境配置](development.md)的主机上，指定设备的 `ANDROID_SERIAL`。准备好 Android 内核、iOS 测试程序和应用内固件后，在仓库根目录运行以下命令。使用 `app` 目标的独立测试目录，避免中断正在运行的 iOS。

   ```sh
   IDROID_TARGET=app scripts/test-guest.sh network loopdgram
   ```

   两项都应输出 `ok`。它们覆盖接口、路由及回环数据报等基础行为，不验证车机服务发现。单独确认 en0 存在、能解析公网域名或能访问互联网，都不足以判断车机热点可用。

2. 在隔离测试网络中，用受控对端验证指定接口的流量确实到达该对端。分别测默认 Wi-Fi、无互联网的车机热点与移动数据并存、热点断开和重新关联。断开时旧会话应停止，车机数据不得转发到其他网络。虚拟屏只隔离画面，无法隔离 Android 的真实网络、音频和蓝牙。

3. 在停车状态用授权车机逐项执行表中验收。分别记录首次配对、用户取消、车机重启、断线重连和结束会话。检查结束后已撤销服务、监听通道和网络请求。仅记录各阶段结果与错误码，不保存配对密钥、热点凭据或完整设备标识。

Android 侧通过 [WifiNetworkSpecifier](https://developer.android.com/reference/android/net/wifi/WifiNetworkSpecifier.Builder) 请求局域网热点。返回的网络需要单独管理，不能假定它会成为默认网络。切勿全局放开 iOS 的监听限制或把整个 Android 进程强制绑定到车机热点。
