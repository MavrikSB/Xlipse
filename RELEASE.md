# Xlipse 0.15-xlipse49

HOLY CRAP, this is the biggest Xlipse update yet! A whole new look, 514 changes from iDroid, 51 more that iDroid itself does not even have yet, and the Sileo bug that stopped iOS from starting is out of the way!

**Test build.** Only for Exynos phones with an Xclipse GPU.

## New in 49

- **A brand new look!** The setup guide, Settings, the start menu and every dialog are redrawn, in light and dark.
- **iOS 18 is here!** iOS 18.6.2 runs as a second iPhone next to iOS 27.2.1, with its own apps and data. Add it in **Settings → Device**. It starts and runs on the Galaxy S24. It is a 9 GB download and needs 39 GB free. Bluetooth, CarPlay, AirDrop, tweaks and the Dynamic Island are for iOS 27.2.1 only.
- **No more stuck Apple logo with a package manager!** Sileo's background jobs were written into the list iOS reads before anything else, and one bad job there keeps iOS at the Apple logo. Xlipse now cleans that list at every start and never writes to it again. Tested on a Galaxy S24: iOS 27.2.1 starts with the new package manager installed (tweaks off).
- **Irisin replaces Sileo.** Start iOS, then open **Settings → Device → Package environment** and press **Install Bootstrap**. It takes under a minute. If you had Sileo from 48, Xlipse may show it as an older one with a button to delete it: do that first. A Sileo icon that stays on the Home Screen no longer works, and you can remove it. Change the package account's password when Xlipse asks.
- **SBWC switch.** Samsung's own picture compression, like UBWC on Snapdragon phones, in **Settings → Display and graphics**. It lets the screen's pictures be compressed where the phone's GPU driver offers it. The Galaxy S24's driver on Android 15 does not offer it so far, so the switch changes nothing there yet.
- **Smoother where it counts!** iOS's background work now stays on the phone's small cores, so the fast ones are free for what you see. Apps open with less work, shaders load in the order they are needed, and GPU memory nobody uses goes back after 2 seconds.
- **The Dynamic Island sits right on the S24,** clear of the camera and the edge.
- **Pull your headphones out and iOS pauses,** like a real iPhone.
- **AirDrop, screen mirroring and controller rumble:** the parts inside iOS are now iDroid's newest, so these are finally in.
- **RADV, for the brave!** An open-source driver for Xclipse GPUs, as an experimental choice. It is off. It can draw wrong or freeze the phone until you hold the power button, so save your work first. If iOS does not reach the Home Screen with it, the next start goes back to Samsung's driver by itself.
- Everything else in iDroid's main branch up to v0.15.2.

## Good to know

- **Faster GPU paths** does nothing on the Galaxy S24 now. What it used to do is either always on, or needs something Samsung's driver does not have.
- Heat still matters. When the phone gets hot, Android slows it down. Xlipse never lowers the frame rate itself.
- The first start after this update takes longer: graphics caches are made again.
- In iOS 18, the brightness slider in Control Center does not change the screen yet. Use **Settings → Display and graphics** or Android's own slider.

Everything from 48 and earlier is included.

---

# Xlipse 0.15-xlipse49（中文）

太激动了，这是 Xlipse 迄今最大的一次更新！全新界面、iDroid 的 514 项改动、51 项连 iDroid 自己都还没合并的改动，而且 Sileo 导致 iOS 无法启动的问题也解决了！

**测试版。** 仅适用于搭载 Xclipse GPU 的 Exynos 手机。

## 49 的新内容

- **全新界面！** 设置向导、设置、启动菜单和所有对话框都重新设计，支持浅色和深色。
- **iOS 18 来了！** iOS 18.6.2 作为第二部 iPhone 与 iOS 27.2.1 并存，应用和数据各自独立。在 **设置 → 设备** 中添加，已在 Galaxy S24 上成功运行。下载约 9 GB，需要 39 GB 可用空间。蓝牙、CarPlay、隔空投送、插件和灵动岛仅限 iOS 27.2.1。
- **安装包管理器后不再卡在苹果标志！** 以前 Sileo 的后台任务会写进 iOS 最先读取的列表，只要有一个出错，iOS 就会停在苹果标志。现在 Xlipse 每次启动都会清理这个列表，并且不再写入。已在 Galaxy S24 上测试：安装新的包管理器后（未开启插件注入），iOS 27.2.1 正常启动。
- **Irisin 取代 Sileo。** 先启动 iOS，再打开 **设置 → 设备 → 软件包环境**，点按安装，不到一分钟即可完成。如果您用过 48 的 Sileo，Xlipse 可能会把它显示为旧版并提供删除按钮，请先删除。主屏幕上残留的 Sileo 图标已无法使用，可以移除。Xlipse 提示时，请修改软件包账户的密码。
- **SBWC 开关。** 三星自己的画面压缩，类似骁龙手机上的 UBWC，位于 **设置 → 显示与图形**。手机的 GPU 驱动支持时，屏幕画面可以压缩。Android 15 上 Galaxy S24 的驱动目前不提供，所以该开关在这款手机上暂时没有效果。
- **更流畅！** iOS 的后台工作现在留在小核心上，快核心留给您看到的内容。打开应用的工作更少，着色器按需要的顺序加载，闲置的显存 2 秒后归还。
- **灵动岛在 S24 上位置正确，** 避开摄像头和屏幕边缘。
- **拔下耳机时 iOS 会暂停，** 和真正的 iPhone 一样。
- **隔空投送、屏幕镜像和手柄振动：** iOS 内部的组件现在来自最新的 iDroid，这些功能终于可用。
- **RADV，勇者之选！** 面向 Xclipse GPU 的开源驱动，作为实验性选项，默认关闭。它可能画面出错，或让手机卡死直到长按电源键，请先保存工作。如果 iOS 用它没有进入主屏幕，下次启动会自动换回三星驱动。
- 以及 iDroid 主分支截至 v0.15.2 的其他全部改动。

## 须知

- **更快的 GPU 路径** 现在在 Galaxy S24 上不起作用。它原来的内容要么已始终开启，要么需要三星驱动没有的功能。
- 温度仍然重要。手机变热时 Android 会降低速度，Xlipse 自己从不降低帧率。
- 更新后第一次启动会更久：需要重新生成图形缓存。
- 在 iOS 18 中，控制中心的亮度滑块暂时不能改变屏幕亮度。请使用 **设置 → 显示与图形** 或 Android 自己的亮度滑块。

包含 48 及更早版本的全部内容。

---

# Xlipse 0.12-xlipse48

HOLY CRAP, this one goes after the big one: iOS that starts out smooth and then gets slower and slower! 48 brings 285 changes from iDroid, and the best of them are about exactly that.

**Test build.** Only for Exynos phones with an Xclipse GPU. Measured on a Galaxy S24 (Exynos 2400), 10 minutes of opening apps, scrolling and swiping without a break. In the last 4 minutes, with the phone at 45 °C:

| | 47 | 48 |
|---|---|---|
| Swiping pages | 36 fps | **66 fps** |
| Scrolling | 42 fps | **74 fps** |
| Opening apps | 43 fps | **63 fps** |
| Time spent waiting for memory, whole run | 201 s | **39 s** |

Before the phone gets hot, dragging pages runs at up to 121 fps!

## New in 48

- **Apps you leave really stop!** Apps in the background kept using the processor even when iOS had paused them. The more you opened, the slower everything got. Now a paused app stops completely.
- **Low memory help!** When memory fills up, Xlipse closes the apps you have not used for the longest time and keeps the latest ones. iOS's own helper services are left alone while you use it: closing them made iOS restart them again and again, and lag. If Android itself runs out, it is told to pick a background app before the one you are using. A closed app starts fresh the next time you open it.
- **A faster iOS kernel!** Quicker file lookups and locks, fewer needless wake-ups, idle background services close by themselves, and apps get a push while they open.
- **A slow leak plugged!** iOS worker threads that had ended were still counted, for as long as an app ran.
- **Xlipse and the official iDroid can be installed side by side.** They claimed the same internal names, and Android refused the second one.
- Everything else in iDroid's main branch up to December 26.

## Good to know

- Heat still matters. Under constant heavy use the phone reaches 45 °C, Android slows the processor down, and there are still short hitches.
- AirDrop, the stopwatch link with the watch and some other new iDroid features need parts that run inside iOS. Those are not in this build.
- The graphics driver is the same as in 47, so the picture should stay as clean.

Everything from 47 and earlier is included.

---

# Xlipse 0.12-xlipse48（中文）

太激动了，这次直奔大问题：iOS 刚启动时很流畅，然后越来越慢！48 带来 iDroid 的 285 项改动，其中最棒的正是针对这一点。

**测试版。** 仅适用于搭载 Xclipse GPU 的 Exynos 手机。在 Galaxy S24（Exynos 2400）上测量：连续 10 分钟不停地打开应用、滚动和翻页。最后 4 分钟，手机温度 45 °C 时：

| | 47 | 48 |
|---|---|---|
| 翻页 | 36 帧/秒 | **66 帧/秒** |
| 滚动 | 42 帧/秒 | **74 帧/秒** |
| 打开应用 | 43 帧/秒 | **63 帧/秒** |
| 整个过程等待内存的时间 | 201 秒 | **39 秒** |

手机变热之前，拖动翻页最高可达每秒 121 帧！

## 48 的新内容

- **离开的应用真正停下来了！** 以前即使 iOS 已暂停后台应用，它们仍在占用处理器，打开得越多就越慢。现在暂停的应用会完全停止。
- **内存不足时自动处理！** 内存快满时，Xlipse 会关闭最久没用的应用，保留最近使用的。使用 iOS 时不会关闭它自己的后台服务：关闭后 iOS 会不断重启它们，反而造成卡顿。如果 Android 自身内存耗尽，也会先选择后台应用，而不是您正在使用的应用。被关闭的应用下次打开时会重新启动。
- **更快的 iOS 内核！** 文件查找和锁更快，减少不必要的唤醒，空闲的后台服务会自行关闭，应用打开时会得到加速。
- **堵住了一处缓慢的泄漏！** 已经结束的 iOS 工作线程，过去在应用运行期间会一直被计数。
- **Xlipse 可以和官方 iDroid 同时安装。** 以前两者占用相同的内部名称，Android 会拒绝安装第二个。
- 以及 iDroid 主分支截至 12 月 26 日的其他全部改动。

## 须知

- 温度仍然重要。持续高强度使用时手机会达到 45 °C，Android 会降低处理器速度，仍会有短暂的停顿。
- AirDrop、与手表联动的秒表等 iDroid 新功能需要在 iOS 内部运行的组件，本版本不包含这些组件。
- 图形驱动与 47 相同，画面应当同样干净。

包含 47 及更早版本的全部内容。

---

# Xlipse 0.12-xlipse47

HOLY CRAP, we found it! The noise and part of the lag came from the same place: the GPU's image compression. 47 stays clean AND gives the GPU less to do!

**Test build.** Only for Exynos phones with an Xclipse GPU. Tested on a Galaxy S24 (Exynos 2400).

## New in 47

- **Smoother swiping, no noise!** 46 got rid of the noise by turning off the GPU's image compression everywhere, which made every swipe heavier. It turns out only the images iOS stacks in the same memory go wrong. 47 keeps those uncompressed and compresses the rest, so each frame costs the GPU about 10% less than in 46. Slow page swipes on a warm Galaxy S24 ran at 92 frames a second, with no pause over 42 ms!
- **Shizuku works!** Xlipse was announcing itself to Shizuku under the wrong name, so Shizuku never saw it.
- **Direct Root works!** Settings no longer says there is no root before it has even asked, and root no longer needs the Wi-Fi link to be on.
- **The "Xclipse GPU paths" switch is gone.** It made iOS restart every time: it needs something the Xclipse GPU does not have. SwiftUI's GPU drawing, the useful half of it, is always on.

## Good to know

- **Heat matters a lot.** When the phone is very hot, Android slows the GPU to about a quarter of its speed and iOS slows down with it. Take the phone off the charger and let it cool for the smoothest iOS.
- Opening an app can still hitch once, for about 0.1 to 0.2 seconds.
- An icon that was drawn with noise by an older build, such as iTunes Store, can stay that way: iOS saved the picture.

Everything from 46 and earlier is included.

---

# Xlipse 0.12-xlipse47（中文）

太棒了，终于找到了！花屏和一部分卡顿来自同一处：GPU 的图像压缩。47 画面依然干净，而且 GPU 的负担更轻！

**测试版。** 仅适用于搭载 Xclipse GPU 的 Exynos 手机。已在 Galaxy S24（Exynos 2400）上测试。

## 47 的新内容

- **滑动更流畅，没有花屏！** 46 通过全面关闭 GPU 图像压缩来消除花屏，每次滑动因此更吃力。其实只有 iOS 叠放在同一块内存里的图像会出错。47 只让这些图像不压缩，其余全部压缩，每帧的 GPU 开销比 46 低约 10%。在温热的 Galaxy S24 上，慢速翻页达到每秒 92 帧，停顿不超过 42 毫秒！
- **Shizuku 可以用了！** 之前 Xlipse 向 Shizuku 报的名称不对，所以 Shizuku 一直看不到它。
- **Direct Root 可以用了！** 设置不会再在尚未请求时就显示没有 root 权限，root 也不再要求开启 Wi-Fi 连接。
- **移除了“Xclipse GPU 路径”开关。** 它需要 Xclipse GPU 没有的功能，每次都会让 iOS 重启。其中有用的部分，即 SwiftUI 的 GPU 绘制，始终开启。

## 须知

- **温度影响很大。** 手机很烫时，Android 会把 GPU 降到约四分之一的速度，iOS 也会随之变慢。拔掉充电器、让手机降温，iOS 最流畅。
- 打开应用时仍可能出现一次约 0.1 到 0.2 秒的停顿。
- 旧版本画花的图标（例如 iTunes Store）可能会保持原样，因为 iOS 保存了那张图片。

包含 46 及更早版本的全部内容。

---

# Xlipse 0.12-xlipse46

The fix for the graphics noise now takes effect on the Galaxy S24, and the boot chime plays 4 seconds after the Apple logo.

**Test build.** Only for Exynos phones with an Xclipse GPU.

## New in 46

- **The noise fix now runs.** The December graphics wanted driver features the Galaxy S24 does not have, and fell back to a method that draws noise on Xclipse. 45's fix was skipped for the same reason. Xlipse now asks only for what the phone has.
- **The boot chime plays 4 seconds after the Apple logo appears.**
- **Faster GPU paths** changes little on phones whose driver lacks the feature it needs, the Galaxy S24 among them.

Everything from 45 and earlier is included.

---

# Xlipse 0.12-xlipse46（中文）

花屏修复现在在 Galaxy S24 上真正生效，开机音效在苹果标志出现 4 秒后响起。

**测试版。** 仅适用于搭载 Xclipse GPU 的 Exynos 手机。

## 46 的新内容

- **花屏修复现已生效。** 12 月的图形更新需要 Galaxy S24 没有的驱动功能，因此退回到在 Xclipse 上会花屏的方式，45 的修复也因此被跳过。现在 Xlipse 只要求手机具备的功能。
- **开机音效在苹果标志出现 4 秒后响起。**
- **“更快的 GPU 路径”** 在驱动缺少所需功能的手机上（包括 Galaxy S24）作用很小。

包含 45 及更早版本的全部内容。

---

# Xlipse 0.12-xlipse45

iDroid's newest version with its smoother December graphics, a fix aimed at the noisy glass effects, and the Apple logo as soon as iOS draws it.

**Test build: not run on a phone yet.** Only for Exynos phones with an Xclipse GPU.

## New in 45

- **A fix for the graphics noise.** December's graphics used three driver features Xlipse had never tested on an Xclipse GPU. Xlipse is back to the proven way for all three.
- **Faster GPU paths works again.** It did nothing in the December test builds. It is off by default; if you turn it on and see noise, turn it off.
- **The Apple logo appears as soon as iOS draws it**, instead of when iOS has almost finished starting.
- **The boot chime plays with the Apple logo**, once each start, on iOS, iPadOS, watchOS and macOS.
- **iDroid 0.12:** steadier frame pacing, a Lock Screen option, tvOS and HomeView, many more languages, and a long list of fixes.
- **The GPU part now runs on Xclipse only.**

Everything from 44 and earlier is included.

---

# Xlipse 0.12-xlipse45（中文）

合并 iDroid 最新版本和更流畅的 12 月图形更新，针对玻璃效果花屏做了修复，苹果标志会在 iOS 画出时立即显示。

**测试版：尚未在手机上运行过。** 仅适用于搭载 Xclipse GPU 的 Exynos 手机。

## 45 的新内容

- **修复花屏。** 12 月的图形更新用了三项从未在 Xclipse 上测试过的驱动功能，现在全部改回已验证的方式。
- **“更快的 GPU 路径”重新生效。** 它在 12 月的测试版里不起作用。默认关闭；打开后如出现花屏，请关闭。
- **苹果标志在 iOS 画出时立即显示**，不再等到 iOS 快启动完。
- **开机音效与苹果标志同时响起**，每次启动一次，适用于 iOS、iPadOS、watchOS 和 macOS。
- **iDroid 0.12：** 更平稳的帧节奏、锁屏选项、tvOS 与 HomeView、更多语言以及大量修复。
- **GPU 部分现在只在 Xclipse 上运行。**

包含 44 及更早版本的全部内容。

---

# Xlipse 0.7-xlipse43

Faster app openings: iOS's own frame threads now get the same CPU boost as the GPU host's, and two Xclipse fast paths are on by default.

Still only for Exynos phones with an Xclipse GPU. Measured on a Galaxy S24 before release.

## New in 43

- **App-open animations spike less.** The thread that draws iOS's screen and each app's main thread now run under Android's performance hint alongside the GPU host's threads, so the slower cores boost while a page lays out at the start of a swipe or opening. On the S24 the worst single frame during app open/close dropped from 271 ms to 120 ms.
- **Glass passes do less work (Xclipse).** Scissored blur/glass passes no longer process the whole frame, and an empty restart on the framebuffer-fetch path is skipped; both fast-path bits are now on by default.
- **Smaller fixes:** AirPlay audio to HomePods, IPv6 addresses listed for the Wi-Fi interface, steadier DNS updates, dictation speech service available, and a batch of kernel correctness fixes from upstream.

Everything from 42 and earlier is included.

---

# Xlipse 0.11-xlipse44

Upstream iDroid v0.11.0 is merged, and the app gets back its Xlipse layer: the boot menu, its own dialogs, the Xlipse update center, edge touch zones and the GPU path switches.

Still only for Exynos phones with an Xclipse GPU.

## New in 44

- **Newer iDroid base.** All of v0.11.0's kernel, app and firmware-preparation fixes are in (none of them are Qualcomm-only), with Xlipse's Xclipse gating and layout kept.
- **The boot menu is back:** opening the app offers iOS or Settings.
- **GPU paths and Faster GPU paths switches are back** (Settings → Advanced graphics, and setup): each explains what it does and its side effects. Both are off by default, so iOS keeps its current feel; turn them on to compare. A boot that never reaches the Home Screen turns the fast paths off again, and refused pipelines turn the GPU paths off with a restart.
- **Sileo is on by default.** Turning it off now really removes it from iOS at the next boot.
- **The splash hands off at iOS's first frame** and the boot chime plays 2 seconds later.
- **The update center checks MavrikSB/Xlipse** again.
- **The privilege row says what it finds:** Shizuku not running, permission not granted, or no root; Root is tried as soon as you choose it.
- **Dialogs are the plain card style again**, without the blurred glass.

Everything from 43 and earlier is included.

---

# Xlipse 0.7-xlipse42

The app now says its own name: Xlipse, not iDroid.

This build was not tested on a phone yet. Still only for Exynos phones with an Xclipse GPU.

## New in 42

- **The welcome screen greets you as Xlipse**, and so do every other screen, dialog, notification, error message and translated string (all languages): after the app became Xlipse, the text still said iDroid.
- **Nothing else changed.** This is 0.7-xlipse40's kernel, GPU drivers and behavior with the rename only. The 41 experiment was rolled back.

Everything from 40 and earlier is included.

---

# Xlipse 0.7-xlipse40

A scanning-and-tuning pass: the kernel takes fewer side trips on your messages and timers, audio and touch threads get priority, and a new gated GPU-path optimization for Xclipse is ready to measure.

This build was not tested on a phone yet. Still only for Exynos phones with an Xclipse GPU.

## New in 40

- **Messages take a shortcut.** Short replies, notifications and timer expiries now ride inside the message itself instead of grabbing a second chunk of shared memory under the kernel lock, so Mach traffic under load grabs the lock less.
- **Timers are tracked smarter.** Arming a timer whose receive right came from another process no longer scans the whole timer list when a rebuild is already queued.
- **Audio and touch stop waiting.** The audio and panel threads now ask Android for urgent priority, and the kernel's touch and audio links run at a raised priority too.
- **Fewer idle GPU workers.** Returned GPU sockets are no longer pooled four deep per process; one warm socket is enough, and the rest close instead of holding a thread each in the GPU host.
- **A path check is stricter,** and a crash-dump buffer in the GPU host can no longer be overrun by a long symbol name.
- **GPU (Xclipse, opt-in for now).** A new fast-path bit skips an empty restart on the framebuffer-fetch split path that Xclipse always takes; it ships off until measured on a phone.

Everything from 39 and earlier is included. The GPU drivers are the proven ones on Xclipse; upstream's newest GPU rebase still misrenders there and stays out, as do system Apple ID sign-in and App Store downloads (they need real Apple hardware keys).

---

# Xlipse 0.7-xlipse39

Wi-Fi scan results now reach iOS, and a long list of small kernel and installer fixes from upstream and its open pull requests is in.

This build was not tested on a phone yet. Still only for Exynos phones with an Xclipse GPU.

## New in 39

- **iOS can see nearby Wi-Fi networks.** The Wi-Fi link now carries scan results into iOS, so networks show by name where location permission allows.
- **Smoother under load.** IOSurface work no longer blocks on the big surface lock during file I/O, stalled presents now feed the frame pacing hints, and several Mach, socket and lock calls answer more exactly like iOS (including sub-millisecond lock timeouts and locked threads starting suspended).
- **More correct apps.** mach_port_destroy and mach_port_peek work, task_threads answers for the calling task, trailing-slash paths require directories like on iOS, and sideloaded installs handle re-queued shares and bundle replacements more safely.
- **Firmware downloads are stricter** about ambiguous server replies, and a zero-filled preferences file (from an interrupted write) is set aside instead of failing every boot.

Everything from 38 and earlier is included. The GPU drivers are unchanged (the proven ones on Xclipse).

---

# Xlipse 0.7-xlipse38

A big upstream catch-up: touches and video feel quicker, the kernel sheds memory safer, and sideloaded apps can opt into shared app groups.

This build was not tested on a phone yet. Still only for Exynos phones with an Xclipse GPU.

## New in 38

- **Snappier input and video.** Panel input is now read in batches instead of one record at a time, video copying has a fast path, and on Exynos the hardware decoder no longer waits to reorder frames, so video starts sooner.
- **A safer kernel under memory pressure.** Reclaiming memory no longer scans every process's maps while holding the big kernel lock, idle background extensions can be shed earlier when the phone is short of memory, and several Mach and socket calls now answer exactly like iOS.
- **Smarter GPU host.** Display swaps are combined into one request, render threads are placed on the phone's fast cores right when they start, and stale shader caches are dropped automatically after updates instead of causing wrong draws.
- **Sideloaded apps can share an app group.** Unsigned IPAs can opt into one bundle-scoped app group, which helps apps that expect shared containers.
- **Turkish is a selectable interface language now**, and the location daemon sleeps instead of polling once a second.

Everything from 37 and earlier is included, including the Sileo fixes. The GPU drivers are unchanged from 32 (the proven ones on Xclipse); upstream's newest GPU rebase still misrenders on the Xclipse 940 and stays out.

---

# Xlipse 0.7-xlipse37

Tweak installs now finish: the app registration step that failed at the end of an install is handled by Xlipse's installer daemon instead.

This build was not tested on a phone yet. Still only for Exynos phones with an Xclipse GPU.

## New in 37

- **Installs complete cleanly.** After unpacking, dpkg runs the system app registration tool, which cannot work in Xlipse's iOS and errored out at the end of every install ("Unable to register Sileo.app"). That tool is now a stub that wakes Xlipse's own installer daemon, which registers jailbreak apps the supported way. The install ends without an error.
- **Quieter install logs.** dpkg no longer warns about missing package file lists for the built-in virtual packages on every install. With fewer junk lines, Sileo's log view should feel less heavy too.

Everything from 36 and earlier is included.

---

# Xlipse 0.7-xlipse36

The real fix for the Sileo install error. Sorry about the extra round: it took tracing dpkg's backup code to find.

This build was not tested on a phone yet. Still only for Exynos phones with an Xclipse GPU.

## New in 36

- **Sileo installs fixed properly.** dpkg backs up its package list by hard-linking it, and Android refuses hard links from apps, which dpkg reported as "Permission denied" when creating `status-old`. Xlipse's kernel now substitutes a copy when Android refuses the link, so dpkg gets its backup and the install continues. The writable package folders from 35 stay.

35's gentler respring and everything from 34 and earlier are included.

---

# Xlipse 0.7-xlipse35

Tweak installs in Sileo get past dpkg now, and respringing asks SpringBoard to exit politely before forcing it.

This build was not tested on a phone yet. Still only for Exynos phones with an Xclipse GPU.

## New in 35

- **Sileo tweak installs fixed.** Installing a tweak could fail with "error creating new backup file ... Permission denied" because dpkg could not write its package database backup. The jailbreak's package folders are writable now.
- **Respring is gentler.** Respringing used to kill SpringBoard instantly, which could freeze Xlipse. It now asks SpringBoard to shut down first, waits two seconds, and only forces it if it does not go. If a respring still freezes your phone, share the logs right after (Settings, Share logs), and say so in the report.

On Apple ID sign-in and the App Store: this is still not possible here, and it is a hardware limit, not a missing setting. App Store downloads are locked with keys that Apple's servers only give to genuine Apple hardware proving itself with Secure Enclave keys. Xlipse runs on Samsung hardware, so there is no way to pass that check in software. Unencrypted IPAs installed from Settings work as before, and apps installed that way can sign in to their own accounts.

The GPU drivers are unchanged from 32 (the proven ones).

---

# Xlipse 0.7-xlipse34

A big fix release built from your reports. The iDroid Assistant works again, Sileo tweaks install again, sideloaded apps get the current installer, and the Motion switch shows the right state. The boot screen also tells you about the normal first seconds of lag, in bigger text.

This is the public release for the 33 fix round plus this polish. It was not tested on a phone yet. Still only for Exynos phones with an Xclipse GPU.

## New in 34

- **iDroid Assistant works again.** It used to say it was not bundled with the app. The share helper is bundled now, taken from iDroid v0.9, together with the motion and map support libraries.
- **Sileo tweaks install again.** Installs used to fail with a missing mobilesubstrate because older installs never learned about the tweak injection package. That package now registers itself on the next start. Your installed tweaks and packages stay.
- **Sideloaded apps keep their logins.** The installer daemon inside iOS was out of date. It predated the v0.9 merge, so App Groups and keychain re-signing were missing. It is rebuilt from the current source now.
- **Motion switch fixed.** With full motion on, the switch showed off. It shows on now.
- **Boot screen note, bigger and plainer.** After the boot animation it says: iOS may lag a little when it first appears. It turns smooth about 5 to 15 seconds after the Home Screen.

## Install

Download `Xlipse-0.7-xlipse34.apk` below and install it over your current version. Your iOS and your data stay. On the first start, Sileo's package list fixes itself.

The GPU drivers are unchanged from 32. They are the proven ones on Xclipse. The newest upstream GPU rebase corrupts rendering on the Xclipse 940, so it stays out until that is fixed.

---

# Xlipse 0.7-xlipse33

Four fixes from your reports: the iDroid Assistant is bundled again, Sileo tweaks install again, the Motion switch shows the right state, and the boot screen explains the normal first-seconds lag.

This build was not tested on a phone yet. Still only for Exynos phones with an Xclipse GPU.

## New in 33

- **iDroid Assistant works.** It used to say it was not bundled with the app; the share-extension helper is bundled again, and motion/map support libraries that were missing are included now.
- **Sileo tweaks install again.** Tweaks failed with a missing "mobilesubstrate" because older installs never learned about the tweak-injection package added to the bootstrap. The missing package is now registered automatically on the next start — your installed tweaks and packages stay.
- **Motion switch fixed.** With full motion on, the switch wrongly showed off. It now shows on.
- **Boot screen note.** After the boot animation it says iOS may lag a little at first and turns smooth about 5–15 seconds after the Home Screen.

The GPU drivers are unchanged from 32 (the proven ones); the newest upstream GPU rebase still needs its on-Xclipse corruption fixed before it can ship.

---

# Xlipse 0.7-xlipse32

Latest upstream fixes plus the best of the still-open pull requests: faster DNS, a leaner macOS profile, and fewer GPU-host wakeups.

This build was not tested on a phone yet. Still only for Exynos phones with an Xclipse GPU.

## New in 32

- **Network stalls fixed.** Names that resolve through CNAME chains (many CDNs and music services) no longer fail, and apps no longer hang for up to a minute trying unreachable IPv6 on IPv4-only networks or VPNs.
- **macOS runs leaner:** four XPC services that used to spawn dozens of copies now share one instance (about 120 fewer guest processes and half the swap in upstream's Exynos measurement).
- **Kernel correctness:** the deferred-reclamation ring now matches your firmware's exact layout, `vm_read_overwrite` works, and thread-identifier queries answer like XNU.
- **GPU host:** retiring a surface no longer wakes every waiter, only the ones listening for it.

Not included, as before: iDroid's Adreno/Mali GPU drivers and its newest GPU library rebase, which still needs measuring on an Xclipse first.

---

# Xlipse 0.7-xlipse31

iDroid v0.9 is merged in, the on/off settings are real switches, and sideloaded apps install more reliably.

This build was not tested on a phone yet. Still only for Exynos phones with an Xclipse GPU.

## New in 31

- **Settings switches.** The camera, Liquid Glass, reduced motion, Xclipse GPU paths and Faster GPU paths settings are proper switches now, like the others.
- **Everything from iDroid v0.9:** a performance overlay, tall-screen and pixel-perfect display modes, safe mode, files shared both ways between iOS and Android, a serial-number setting, and many kernel and network fixes. iOS now follows Android's auto-rotate (with it off, iOS starts locked to portrait — unlock in Control Center).
- **Sideloaded apps install better.** Apps whose frameworks use links inside the IPA now unpack correctly, and already-signed apps are re-signed so they keep their login/keychain entitlements. If an app such as Discord still crashes on launch, reinstall it on this build and share the logs right after the crash.
- **Smoother GPU host:** the frame-hint reporter sleeps instead of waking ten times a second while idle, present diagnostics no longer run on the frame path, and the refresh rate is re-asserted when you return to iOS.

Not included, as before: iDroid's Adreno/Mali GPU drivers and its newest GPU library rebase, which still needs measuring on an Xclipse first.

---

# Xlipse 0.7-xlipse30

iDroid's latest upstream work is merged in: a private panel link, a smarter GPU host, and many kernel fixes.

This build was not tested on a phone yet. Still only for Exynos phones with an Xclipse GPU.

## New in 30

- **Everything from iDroid's latest main.** The panel and speaker now talk over private app-only sockets instead of network ports (the old port still works for tools and is recorded in `files/panel.port`).
- **A smarter GPU host.** When a guest app vanishes, only its own waiting calls wake up, and replies are still sent in batches. The host also picks the phone's fast CPU cores more carefully.
- **Microphone and camera switches in Settings**, orientation-lock sync, a Settings option to shut everything down, and cursor support for the Mac desktop.
- **Kernel fixes:** background apps are nicened like iOS usually does, closed event queues are cleaned up sooner, renames into sealed system paths are refused, and memory-pressure shedding reports to apps again.
- **First start after updating** re-applies the firmware patches once (a minute or two).

Not included, as before: iDroid's Adreno/Mali GPU drivers (Xlipse is Xclipse only) and its newest GPU library rebase, which needs to be measured on an Xclipse first.

---

# Xlipse 0.7-xlipse29

Sileo tweaks install again, icons stop being redrawn, and a dozen upstream fixes are in.

This build was not tested on a phone yet. Still only for Exynos phones with an Xclipse GPU.

## New in 29

- **Jailbreak tweaks install from Sileo.** ElleKit (the mobilesubstrate provider tweaks depend on) is now included, and tweak injection turns on by itself when ElleKit is present.
- **Icons are not redrawn.** Returning to the Home Screen no longer remakes every icon's GPU image after a minute away, and two slow leaks that forced re-uploads are fixed.
- **No more ten-minute freezes from a stuck shader compile.** A compile the Samsung driver never finishes is now given up on after thirty seconds.
- **The IPA install popup matches the app** — same background, buttons and progress bar as Settings, titled for installing, and it no longer stacks when opened twice.
- **Fixes from iDroid:** IPA files with `./` inside now install, shares that carry only a clip are accepted, firmware downloads resume correctly, and several kernel and touch fixes.

---

# Xlipse 0.7-xlipse28

Buttons at the very top can be tapped again, and the faster GPU paths are on by default.

Tested on a Galaxy S24 (Exynos 2400). Still only for Exynos phones with an Xclipse GPU.

## New in 28

- **Cancel/Add buttons at the top work.** Taps on buttons in the top row (like Home Screen edit mode's pills right under the clock) now reach the button instead of the status bar. Swiping down for Control Center or notifications still works — start the swipe just below the status bar, as before.
- **Faster GPU paths are on by default** (Settings → Faster GPU paths still turns them off). A boot that never reaches the Home Screen still turns them off by itself.

---

# Xlipse 0.7-xlipse27

Opening apps is smoother: iDroid's newest GPU speed-ups now run on the Xclipse GPU, measured one by one on a Galaxy S24.

Tested on a Galaxy S24 (Exynos 2400). Still only for Exynos phones with an Xclipse GPU.

## New in 27

- **Faster app opens (Settings → Faster GPU paths, still off by default).** The GPU speed-ups now check that the phone's GPU is an Xclipse (920 or newer) before running. On the S24 they measured smoother scrolling and mostly removed the long hitches when opening an app. The automatic fallback stays: a boot that never reaches the Home Screen turns them off again.
- **A quicker GPU host and kernel scheduling (always on).** The host no longer copies or waits on locks per frame and per reply, and new threads start on the right CPU cores instead of inheriting a background thread's.
- **Fewer recompiles and stalls in the GPU driver.** Compiled pipelines are kept across boots instead of being lost, render passes stall less at their edges, and texture-size questions during transitions are answered without waiting behind other work.

---

# Xlipse 0.7-xlipse26

Xlipse now has everything from iDroid v0.8, still only for Exynos phones with an Xclipse GPU.

This release has not been tested on a phone yet.

## New in 26

- **The lock screen clock shows** over the wallpaper again.
- **Sileo can install tweaks.** Installs failed partway because apt's progress messages broke the connection between Sileo and Xlipse's installer. Sileo now also shows install progress.
- **Faster GPU paths (experimental, off by default).** Settings → Faster GPU paths turns on iDroid's newest GPU speed-ups. They have not run on an Xclipse GPU yet. If iOS does not reach the Home Screen with them on, Xlipse turns them off by itself before the next start.
- **Wi-Fi in iOS** follows Android's Wi-Fi on every boot (the network's name still needs Settings → iOS Wi-Fi scan permission).
- **Location.** iOS apps get Android's location, if you allow it when asked.
- **Apple Pencil** input from a stylus, with pressure and tilt.
- **Landscape.** iOS can start and rotate in landscape.
- **Quick actions:** hold the button for Home, plus Back and App Switcher.
- Many fixes from iDroid: Safari images, Camera, apps that test `fork()`, memory and timing fixes, and more.

Not included: iDroid's drivers for Adreno and Mali GPUs (Xlipse is Xclipse only), its beta update channel, and installing IPAs from iOS's own share sheet (its iOS part needs a Mac to build).

## New in 25

Xlipse now has iDroid's latest fixes (20 changes after v0.7.1):

- **Typing no longer freezes** partway through a word (seen in Russian at the third letter).
- **Wallpaper previews** in PosterBoard no longer crash.
- **Faster kernel answers** to apps asking about their memory and network sockets, and better network change handling.
- **Smoother Home Screen drags** at 90 Hz and above.
- **macOS** fits the screen it starts on and follows display density changes.
- **Delete an installed system** from Settings, to free space.
- **Japanese** translation of the app.

iDroid's newest GPU change is not included: it uses a rendering path the Xclipse GPU has never run, and that kind of change has frozen the S24 before.

## New in 24

- **The lock screen shows at boot** (on by default, Settings → Lock screen at start). iOS still asks for a passcode there even though none is set; any code opens it.
- **Notification Center and Control Center from the top.** A swipe down that starts a little below the top edge (below Android's status bar) now goes to iOS, so you can pull down from under the clock or the battery without Android's bar showing.

## New in 23

- **The boot menu shows every time** you open Xlipse, with a **Settings** button. It still starts your last system after 5 seconds; touch the screen to stop the countdown.
- **Watch iOS start.** After the Xlipse animation, iOS appears as soon as it draws, instead of the screen cutting straight to the Home Screen.
- **Lock screen at start (optional).** Settings → Lock screen at start. iOS still asks for a passcode there even though none is set; any code opens it. This is why it is off by default.
- **Easier Home gesture.** A swipe up that starts a little above the bottom edge now counts as iOS's swipe up, so it reaches iOS instead of Android.

## New in 22

- **Boot menu.** With more than one system installed, opening Xlipse shows a menu of them; after 5 seconds it starts the one you used last. Touch the screen to stop the countdown.
- **Smooth again.** 21's newer iOS GPU driver made iOS laggy on the S24; 22 goes back to the driver from 18, which ran smoothly. The other fixes from 21 stay.
- **390 pt is the default interface size** (Settings → Display). A size you chose yourself is kept.

## New in 21

- **Apps that couldn't reach the network now can.** Programs that look up names themselves (libcurl, some game engines) had no DNS; Xlipse now ships the fixed DNS helper.
- **iOS's helpers updated to iDroid v0.7.1**, matching Xlipse's kernel: camera, sound and clipboard sharing.
- **Wi-Fi in iOS.** Allow Settings → iOS Wi-Fi scan permission and restart iOS: iOS shows the Wi-Fi network Android is on.
- **A cleaner quick actions menu** with labeled tiles and a **Home** button, for when Android's gesture takes the swipe up.

## New in 20

- **macOS gets its GPU driver.** Earlier Xlipse builds shipped without the macOS Metal driver, sound driver and DNS helper, so macOS had no GPU, the likely reason it failed to boot. They're included now.
- **watchOS** uses the GPU driver from iDroid v0.7.1, matched to the rest of Xlipse.

## New in 19

- **Rootless jailbreak with Sileo.** Sileo and the Procursus package tools (apt, dpkg) are installed into `/var/jb` at the first start after updating (about 36 MB, takes a moment). Tweaks stay off unless you turn them on; if SpringBoard keeps crashing after a tweak, Xlipse starts it in Safe Mode and tells you which tweak.
- **Wireless CarPlay (experimental).** Off by default. To try it: Settings → Wireless CarPlay → enter this phone's Bluetooth address → restart Xlipse, and allow Bluetooth and nearby devices when asked. Upstream only tested it with a Windows CarPlay receiver, not a real car, and Bluetooth music isn't included.
- **Smoother frames.** The GPU host now tells Android how long each frame took on the CPU and the GPU separately, so the phone can raise the right clocks sooner.
- Wi-Fi names and nearby networks in iOS (Settings → iOS Wi-Fi scan permission).

## Fixed

- **Closing Xlipse now shuts iOS down.** Swipe it away from Recents and iOS stops instead of running on in the background. Switching to another app still keeps it running.
- **Dark screen, red icons and no wallpaper after updating to 0.7-xlipse15.** iOS couldn't read Xlipse's GPU driver, so it drew everything without the GPU. Xlipse now installs the driver (and the audio driver) readable for iOS, and fixes the copy already on your phone at the next start.

## Faster

- **Fewer copies per frame.** Textures and buffers sync only the parts they use.
- **A quicker GPU host.** Its queue waits less, and the display and render threads stay on the fast cores.
- **A lighter kernel.** Fewer lock waits in iOS's event and message handling, and a faster clock.

## New

- **Refresh rate: Auto, 60 Hz or 30 Hz** (Settings). It replaces Steady 60 and starts at 60 Hz. Choose Auto for up to 120 Hz.
- iOS follows Android's language, region, clock format and dark mode.
- An optional floating button for iOS's quick actions.
- Recent iOS app crashes listed in Settings.
- An option that keeps Android's navigation bar shown.
- Faster camera frames, and many smaller fixes from iDroid v0.7.

## Kept

- Liquid Glass and Motion switches (on and full at first), iPhone-like haptics, and the Xclipse GPU fixes for Safari and Core Animation.
- **Tip:** keep Xclipse GPU paths off for the smoothest iOS; Interface size 346 is lighter than the default 390.

## Install

1. Download `Xlipse-0.7-xlipse22.apk` below and install it from your file manager.
2. It updates Xlipse in place; iOS and your data stay.
3. The first start after updating recompiles iOS's GPU pipelines once, so the first minute can stutter.

Needs a Samsung phone with an Exynos chip and an Xclipse GPU (Exynos 2200, 2400/2400e, 2500, 2600). On other phones Xlipse doesn't start.

If something looks wrong, share your logs from Settings → Share logs.

---

# Xlipse 0.7-xlipse43

应用打开更流畅：iOS 自己的帧线程现在和 GPU 主机线程一样能获得 CPU 加速，两个 Xclipse 快速路径默认开启。

仍然只支持搭载 Xclipse GPU 的 Exynos 手机。发布前已在 Galaxy S24 上实测。

## 43 新增

- **应用打开动画的卡顿尖峰更小。** 绘制 iOS 屏幕的线程和每个应用的主线程现在与 GPU 主机线程一起运行在 Android 性能提示之下，页面在滑动或打开之初开始布局时，慢核心会获得加速。在 S24 上，应用打开/关闭时的单帧最坏耗时从 271 ms 降到 120 ms。
- **玻璃效果少做无用功（Xclipse）。** 带剪裁的模糊/玻璃通道不再处理整帧，帧缓冲抓取路径上的一次空重启也被跳过；两个快速路径位现在默认开启。
- **小修复：** AirPlay 音频到 HomePod、Wi-Fi 接口列出 IPv6 地址、DNS 更新更稳定、听写语音服务可用，以及一批来自上游的内核正确性修复。

42 以及之前的所有内容都包含在内。

---

# Xlipse 0.11-xlipse44

合并了上游 iDroid v0.11.0，并把 Xlipse 自己的界面层找回来：启动菜单、自有对话框、Xlipse 更新中心、边缘触控区和 GPU 路径开关。

仍然只支持搭载 Xclipse GPU 的 Exynos 手机。

## 44 新增

- **更新的 iDroid 基础。** v0.11.0 的内核、应用和固件准备修复全部包含（没有一个是骁龙专属），同时保留 Xlipse 的 Xclipse 门控和布局。
- **启动菜单回来了：** 打开应用可以选择进入 iOS 或设置。
- **GPU 路径和更快的 GPU 路径开关回来了**（设置 → 高级图形，以及初始设置）：每个开关都说明作用和副作用。两者默认关闭，iOS 保持当前手感；想对比时再打开。一次启动如果没到主屏幕，快速路径会自动关闭；backboardd 的管线被拒绝时，GPU 路径会关闭并重启 iOS。
- **Sileo 默认开启。** 关闭后会在下次启动时真正从 iOS 删除。
- **启动画面在 iOS 第一帧时交接**，启动音效在 2 秒后播放。
- **更新中心重新检查 MavrikSB/Xlipse。**
- **权限一栏会说明检测到什么：** Shizuku 未运行、未授权，或没有 root；选择 Root 后会立即尝试。
- **对话框恢复简洁卡片样式**，不再有模糊玻璃背景。

43 以及之前的所有内容都包含在内。

---

# Xlipse 0.7-xlipse42

应用现在用自己的名字称呼自己：Xlipse，而不是 iDroid。

这个版本尚未在手机上测试。仍然只支持搭载 Xclipse GPU 的 Exynos 手机。

## 42 新增

- **欢迎界面以 Xlipse 问候你**，其他所有界面、对话框、通知、错误提示和翻译文本（所有语言）也一样：应用改名为 Xlipse 之后，文字里仍然留着 iDroid 的名字。
- **其他没有变化。** 这就是 0.7-xlipse40 的内核、GPU 驱动和行为，只改了显示名称。41 的实验已回滚。

40 以及之前的所有内容都包含在内。

---

# Xlipse 0.7-xlipse40

一次扫描与调优更新：内核处理消息和定时器时少走弯路，音频和触控线程优先级提高，另有一个新的、面向 Xclipse 的 GPU 路径优化（默认关闭，等待实测）。

这个版本尚未在手机上测试。仍然只支持搭载 Xclipse GPU 的 Exynos 手机。

## 40 新增

- **消息走捷径。** 短回复、通知和定时器到期消息现在直接放在消息本身里，不再在内核锁下额外申请一块共享内存，负载时 Mach 通信抢锁更少。
- **定时器跟踪更聪明。** 当重建已经排队时，给接收权来自其他进程的定时器上发条，不再扫描整个定时器列表。
- **音频和触控不再等待。** 音频和面板线程现在向 Android 申请紧急优先级，内核的触控与音频链路也提高了优先级。
- **空闲 GPU 工作线程更少。** 归还的 GPU 套接字不再每进程囤四个；留一个热套接字就够，其余直接关闭，不再每个在 GPU 主机里占一个线程。
- **路径检查更严格，**GPU 主机崩溃转储缓冲区也不会被过长的符号名写穿。
- **GPU（Xclipse，目前需手动开启）。** 新的快速路径位跳过帧缓冲抓取拆分路径上的一次空重启（Xclipse 必然走这条路径）；实测前默认关闭。

39 以及之前的所有内容都包含在内。GPU 驱动仍是 Xclipse 上已验证的版本；上游最新的 GPU 换版在 Xclipse 上仍会渲染错误，暂不引入。系统级 Apple ID 登录和 App Store 下载同样没有（需要真实 Apple 硬件密钥）。

---

# Xlipse 0.7-xlipse39

附近 Wi-Fi 网络现在能进入 iOS，另外还有一大批来自上游和其开放 PR 的内核与安装器小修复。

这个版本尚未在手机上测试。仍然只支持搭载 Xclipse GPU 的 Exynos 手机。

## 39 新增

- **iOS 可以看到附近的 Wi-Fi 网络。** Wi-Fi 链路现在会把扫描结果传进 iOS，在允许定位权限的情况下网络会显示名称。
- **负载时更流畅。** IOSurface 进行文件 I/O 时不再阻塞在大表面锁上；卡住的帧也会喂给帧节奏提示；若干 Mach、套接字和锁调用更接近 iOS 的行为（包括亚毫秒级锁超时和锁定线程的挂起启动）。
- **应用兼容性更好。** mach_port_destroy 和 mach_port_peek 可用，task_threads 会回答调用任务的线程，带尾斜杠的路径像在 iOS 上一样要求目录，侧载安装对重复排队分享和 bundle 替换处理更安全。
- **固件下载更严格。** 服务器回复含糊时会被拒绝；写入中断留下的全零偏好文件会被放到一边，不再让每次启动都失败。

38 以及之前的所有内容都包含在内。GPU 驱动没有变化（在 Xclipse 上验证过的版本）。

---

# Xlipse 0.7-xlipse38

一次大的上游同步：触控和视频更跟手，内核在内存紧张时回收更安全，侧载应用可以选择共享 App Group。

这个版本尚未在手机上测试。仍然只支持搭载 Xclipse GPU 的 Exynos 手机。

## 38 新增

- **输入和视频更跟手。** 面板输入改为批量读取，不再逐条处理；视频复制有了快速路径；Exynos 硬件解码不再等待重排序帧，视频启动更早出画面。
- **内存紧张时内核更安全。** 回收内存时不再拿着大锁扫描所有进程的映射；内存不足时可更早释放空闲的后台扩展；若干 Mach 和套接字调用现在与 iOS 返回完全一致。
- **GPU 主机更聪明。** 显示交换合并为一个请求，渲染线程在启动的瞬间就被放到手机的快速核心上，更新后会自动丢弃过期的着色器缓存，不会再画错。
- **侧载应用可以选择共享 App Group。** 未签名的 IPA 可以选择一个绑定自身 bundle 的共享组，方便需要共享容器的应用。
- **土耳其语现在是可选的界面语言**，定位守护进程改为休眠等待，不再每秒轮询。

37 以及之前的所有内容都包含在内，包括 Sileo 的修复。GPU 驱动与 32 相同（在 Xclipse 上验证过的版本）；上游最新的 GPU 重基仍会在 Xclipse 940 上画错，所以暂时不加入。

---

# Xlipse 0.7-xlipse37

插件安装现在可以完整结束：安装末尾失败的应用注册步骤改由 Xlipse 的安装守护进程处理。

这个版本尚未在手机上测试。仍然只支持搭载 Xclipse GPU 的 Exynos 手机。

## 37 新增

- **安装干净结束。** 解包之后，dpkg 会运行系统应用注册工具，这个工具在 Xlipse 的 iOS 里无法工作，每次安装最后都会报错（“无法注册 Sileo.app”）。现在这个工具被换成了小桩程序，它会唤醒 Xlipse 自己的安装守护进程，用受支持的方式注册越狱应用。安装不会再报错结束。
- **安装日志更安静。** dpkg 不再在每次安装时为内置的虚拟包警告缺少文件列表。杂讯行少了，Sileo 的日志视图也应该更轻快一些。

36 以及之前的所有内容都包含在内。

---

# Xlipse 0.7-xlipse36

Sileo 安装报错的真正修复。抱歉多花了一轮：是追踪了 dpkg 的备份代码才找出来的。

这个版本尚未在手机上测试。仍然只支持搭载 Xclipse GPU 的 Exynos 手机。

## 36 新增

- **Sileo 安装真正修复。** dpkg 会用硬链接备份它的软件包列表，而 Android 拒绝应用创建硬链接，于是报出创建 `status-old` 时“权限被拒绝”。Xlipse 的内核现在会在 Android 拒绝链接时自动改用复制，dpkg 就能拿到备份并继续安装。35 里可写的软件包目录仍然保留。

35 里更温和的重新启动桌面，以及 34 和之前的所有内容都包含在内。

---

# Xlipse 0.7-xlipse35

Sileo 里的插件安装现在可以走完 dpkg 了，重新启动桌面（respring）也会先礼貌地请 SpringBoard 退出，实在不行才强制结束。

这个版本尚未在手机上测试。仍然只支持搭载 Xclipse GPU 的 Exynos 手机。

## 35 新增

- **Sileo 插件安装修复。** 安装插件时可能报“无法创建新备份文件……权限被拒绝”，因为 dpkg 写不了它的软件包数据库备份。现在越狱环境里的软件包目录可以正常写入了。
- **重新启动桌面更温和。** 以前重新启动桌面会瞬间杀死 SpringBoard，可能把 Xlipse 卡住。现在会先请 SpringBoard 自行退出，等两秒，还不退出才强制结束。如果你的手机重新启动桌面时仍然卡住，请马上分享日志（设置，分享日志），并在反馈里说明。

关于 Apple ID 登录和 App Store：这里仍然无法实现，这是硬件限制，不是少了某个设置。App Store 下载的软件用一种只有真 Apple 硬件、凭安全隔区（Secure Enclave）密钥证明身份后，苹果服务器才肯交出的密钥加密。Xlipse 运行在三星硬件上，没有任何软件办法能通过这个检查。用设置安装未加密的 IPA 仍然可用，这样安装的软件可以登录它们自己的账号。

GPU 驱动与 32 相同，都是验证过的版本。

---

# Xlipse 0.7-xlipse34

一个根据你的反馈做的大版本修复。iDroid 助手恢复可用，Sileo 插件可以再次安装，侧载应用使用最新版安装守护进程，动态效果开关显示正确状态。启动画面还会用更大的文字告诉你最初几秒的卡顿是正常的。

这是 33 修复轮次加本次打磨后的公开版本。这个版本尚未在手机上测试。仍然只支持搭载 Xclipse GPU 的 Exynos 手机。

## 34 新增

- **iDroid 助手恢复可用。** 之前它会提示未随应用打包。现在已重新 bundled，助手来自 iDroid v0.9，同时包含运动和地图支持库。
- **Sileo 插件可以再次安装。** 之前安装会报缺少 mobilesubstrate，因为旧安装从未登记插件注入包。现在该包会在下次启动时自动登记。已安装的插件和软件包都会保留。
- **侧载应用保留登录状态。** iOS 内的安装守护进程已经过期，早于 v0.9 合并，所以缺少 App Groups 和钥匙串重签名。现在已用当前源码重新构建。
- **动态效果开关修复。** 完整动态效果开启时，开关之前显示关闭，现在会显示开启。
- **启动画面提示，字更大，表达更平白。** 动画之后会说明：进入主屏幕后的头几秒 iOS 可能会有点卡，大约 5 到 15 秒后就会流畅起来。

## 安装

下载下方的 `Xlipse-0.7-xlipse34.apk` 并覆盖安装当前版本。你的 iOS 和数据都会保留。首次启动时，Sileo 的软件包列表会自动完成修复。

GPU 驱动与 32 相同，都是在 Xclipse 上验证过的版本。上游最新的 GPU 重基会让 Xclipse 940 渲染损坏，所以等那个问题修复后才能加入。

---

# Xlipse 0.7-xlipse33

根据你的反馈修复了四处问题：iDroid 助手再次随应用 bundled、Sileo 插件可以再次安装、动态效果开关显示正确状态，启动画面会说明最初几秒的正常卡顿。

这个版本尚未在手机上测试。仍然只支持搭载 Xclipse GPU 的 Exynos 手机。

## 33 新增

- **iDroid 助手可用了。** 之前它会提示未随应用打包；分享扩展助手已重新 bundled，之前缺失的运动/地图支持库也已包含。
- **Sileo 插件可以再次安装。** 之前安装插件会报缺少 "mobilesubstrate"，原因是旧安装没有登记后来加入 bootstrap 的插件注入包。现在下次启动时会自动登记缺失的包——已安装的插件和软件包都会保留。
- **动态效果开关修复。** 完整动态效果开启时，开关之前错误地显示关闭，现在会正确显示开启。
- **启动画面提示。** 动画之后会说明 iOS 最初可能有点卡，大约在主屏幕出现 5–15 秒后变流畅。

GPU 驱动与 32 相同（已验证的版本）；上游最新的 GPU 重基仍需先修复其在 Xclipse 上的渲染损坏，之后才能发布。

---

# Xlipse 0.7-xlipse32

合入上游最新修复和仍在审阅的 PR 中最好的部分：更快的 DNS、更精简的 macOS 配置，以及更少的 GPU 主机唤醒。

这个版本尚未在手机上测试。仍然只支持搭载 Xclipse GPU 的 Exynos 手机。

## 32 新增

- **网络卡顿修复。** 通过 CNAME 链解析的域名（许多 CDN 和音乐服务）不再失败；在纯 IPv4 网络或 VPN 上，应用也不会再因尝试不可达的 IPv6 而挂起长达一分钟。
- **macOS 运行更精简：**四个原本会spawn几十个副本的 XPC 服务现在共享单个实例（上游在 Exynos 设备上的测量显示，访客进程减少约 120 个，交换空间减半）。
- **内核正确性修复：**延迟回收环现在与固件的准确布局一致，`vm_read_overwrite` 可用，线程标识查询按 XNU 方式回答。
- **GPU 主机进程：**退役 surface 时不再唤醒每一个等待者，只唤醒正在监听的那一个。

与以往一样不包含：iDroid 的 Adreno/Mali GPU 驱动，以及它的最新 GPU 库重基——后者仍需要先在 Xclipse 上实测。

---

# Xlipse 0.7-xlipse31

合入了 iDroid v0.9，开关设置变成了真正的开关，侧载应用的安装也更可靠了。

这个版本尚未在手机上测试。仍然只支持搭载 Xclipse GPU 的 Exynos 手机。

## 31 新增

- **设置开关是真正的开关了。** 相机、Liquid Glass、减弱动态效果、Xclipse GPU 路径和更快的 GPU 路径设置现在和其他设置一样是开关。
- **iDroid v0.9 的全部内容：**性能浮层、长屏幕和高清 1:1 显示模式、安全模式、iOS 与安卓双向文件共享、序列号设置，以及许多内核和网络修复。iOS 现在会跟随安卓的自动旋转（关闭时 iOS 启动后锁定竖屏——可在控制中心解锁）。
- **侧载应用安装得更可靠了。** 框架内使用符号链接的应用现在能正确解包，已签名的应用会重新签名以保留登录/钥匙串权限。如果某个应用（例如 Discord）打开就崩溃，请在这一版上重新安装，并把崩溃后立即分享的日志发来。
- **更流畅的 GPU 主机进程：**帧提示报告线程在空闲时改为睡眠，不再每秒醒十次；呈现诊断不再跑在帧路径上；回到 iOS 时会重新设置刷新率。

与以往一样不包含：iDroid 的 Adreno/Mali GPU 驱动，以及它的最新 GPU 库重基——后者仍需要先在 Xclipse 上实测。

---

# Xlipse 0.7-xlipse30

合入了 iDroid 上游主线的最新工作：私有的面板连接、更聪明的 GPU 主机进程，以及许多内核修复。

这个版本尚未在手机上测试。仍然只支持搭载 Xclipse GPU 的 Exynos 手机。

## 30 新增

- **iDroid 主线的全部最新内容。** 面板和扬声器现在通过应用专有的套接字通信，不再使用网络端口（旧端口仍可供工具使用，并记录在 `files/panel.port` 中）。
- **更聪明的 GPU 主机进程。** 某个访客应用消失时，只唤醒它自己等待的调用；回复仍然成批发送。主机挑选手机快速 CPU 核心的方式也更可靠了。
- **设置里新增麦克风和相机开关**、方向锁同步、关机全部的选项，以及 Mac 桌面的光标支持。
- **内核修复：**后台应用会像 iOS 通常那样被降低优先级，关闭的事件队列会被更早清理，改名到密封系统路径会被拒绝，内存压力回收也会再次报告给应用。
- **更新后首次启动**会重新应用一次固件补丁（一两分钟）。

与以往一样不包含：iDroid 的 Adreno/Mali GPU 驱动（Xlipse 只支持 Xclipse），以及它的最新 GPU 库重基——后者需要先在 Xclipse 上实测。

---

# Xlipse 0.7-xlipse29

Sileo 插件可以安装了，图标不再重复重绘，并合入了上游的十余项修复。

这个版本尚未在手机上测试。仍然只支持搭载 Xclipse GPU 的 Exynos 手机。

## 29 新增

- **Sileo 里可以安装越狱插件了。** 现在内置了 ElleKit（插件所依赖的 mobilesubstrate 提供者），安装了 ElleKit 后会自动启用插件注入。
- **图标不再重绘。** 回到主屏幕时，不再因为离开一分钟就把每个图标的 GPU 图像重新生成；两个导致重复上传的缓慢泄漏已修复。
- **卡住的着色器编译不再冻结十分钟。** Samsung 驱动永远编译不完的着色器现在三十秒后放弃。
- **IPA 安装弹窗与应用风格统一了**——与设置相同的背景、按钮和进度条，标题改为“正在安装”，连续打开两次也不会叠加。
- **来自 iDroid 的修复：**包含 `./` 的 IPA 现在能正确安装、只携带剪贴的分享可被接受、固件下载断点续传更可靠，以及若干内核与触摸修复。

---

# Xlipse 0.7-xlipse28

最顶部按钮又可以点了，更快的 GPU 路径改为默认开启。

已在 Galaxy S24（Exynos 2400）上测试。仍然只支持搭载 Xclipse GPU 的 Exynos 手机。

## 28 新增

- **顶部的取消/添加按钮可以点了。** 点按顶部那一行（例如主屏幕编辑模式里时钟正下方的按钮）现在会落到按钮本身，而不是状态栏。下拉控制中心或通知仍然可用——像以前一样从状态栏下方一点开始滑动即可。
- **更快的 GPU 路径默认开启**（设置 → 更快的 GPU 路径仍可关闭）。如果某次启动没有进入主屏幕，依然会自动关闭。

---

# Xlipse 0.7-xlipse27

打开应用更流畅了：iDroid 最新的 GPU 加速现在可以在 Xclipse GPU 上运行，并已在 Galaxy S24 上逐项实测。

已在 Galaxy S24（Exynos 2400）上测试。仍然只支持搭载 Xclipse GPU 的 Exynos 手机。

## 27 新增

- **打开应用更快（设置 → 更快的 GPU 路径，仍默认关闭）。** GPU 加速现在会先确认手机的 GPU 是 Xclipse（920 或更新）再运行。在 S24 上实测：滚动更顺滑，打开应用时的大卡顿基本消失。自动回退保留：如果某次启动没有进入主屏幕，它会自动关闭。
- **更快的 GPU 主程序与内核调度（始终开启）。** 主程序不再每帧、每条回复都拷贝和等待锁，新线程也会从一开始就落到正确的 CPU 核心，而不是继承后台线程的限制。
- **GPU 驱动里更少的重复编译与停顿。** 编译好的流水线会跨启动保留，不再丢失；渲染过程在边缘的停顿减少；过渡期间的纹理尺寸查询不再排在其它工作后面。

---

# Xlipse 0.7-xlipse26

Xlipse 现已包含 iDroid v0.8 的全部内容，仍然只支持搭载 Xclipse GPU 的 Exynos 手机。

这个版本尚未在手机上测试。

## 26 新增

- **锁屏时钟**重新显示在壁纸上。
- **Sileo 可以安装插件了。**之前 apt 的进度信息会打断 Sileo 与 Xlipse 安装程序之间的连接，导致安装中途失败。现在 Sileo 也会显示安装进度。
- **更快的 GPU 路径（实验性，默认关闭）。**设置 → 更快的 GPU 路径 可开启 iDroid 最新的 GPU 加速。它们尚未在 Xclipse GPU 上运行过。如果开启后 iOS 没有进入主屏幕，Xlipse 会在下次启动前自动将其关闭。
- **iOS 中的 Wi-Fi** 每次启动都会跟随 Android 的 Wi-Fi（网络名称仍需在设置中开启 iOS Wi-Fi 扫描权限）。
- **定位。**在提示时允许后，iOS 应用可以获得 Android 的位置。
- 手写笔可作为 **Apple Pencil** 使用，支持压感和倾斜。
- **横屏。**iOS 可以横屏启动和旋转。
- **快捷操作：**长按按钮回到主屏幕，并新增返回和多任务。
- 来自 iDroid 的大量修复：Safari 图片、相机、检测 `fork()` 的应用、内存与计时修复等。

未包含：iDroid 针对 Adreno 和 Mali GPU 的驱动（Xlipse 只支持 Xclipse）、测试版更新渠道，以及从 iOS 自带的分享菜单安装 IPA（其 iOS 部分需要 Mac 构建）。

## 25 新增

Xlipse 现已包含 iDroid 的最新修复（v0.7.1 之后的 20 项更改）：

- **打字不再卡住**（之前在俄语中输入到单词第三个字母时出现）。
- PosterBoard 的**壁纸预览**不再崩溃。
- **内核更快地回应**应用对内存和网络套接字的查询，网络变化处理更好。
- 90 Hz 及以上时**主屏幕拖动更流畅**。
- **macOS** 会适配启动时所在的屏幕，并跟随显示密度变化。
- 可在设置中**删除已安装的系统**以释放空间。
- 应用新增**日语**翻译。

未包含 iDroid 最新的 GPU 更改：它使用了 Xclipse GPU 从未运行过的渲染路径，此类更改曾导致 S24 卡死。

## 24 新增

- **启动时显示锁屏**（默认开启，设置 → 启动时显示锁屏）。虽然没有设置密码，锁屏仍会要求输入密码，输入任意密码即可打开。
- **从顶部打开通知中心和控制中心。** 从顶边稍下方（Android 状态栏下方）开始的下滑现在会交给 iOS，在时间或电池图标下方下拉时不会再弹出 Android 的状态栏。

## 23 新增

- **每次打开 Xlipse 都会显示启动菜单**，并带有**设置**按钮。5 秒后仍会启动上次使用的系统；触摸屏幕可停止倒计时。
- **看到 iOS 启动过程。** Xlipse 动画结束后，iOS 一开始绘制就会显示，而不是直接跳到主屏幕。
- **启动时显示锁屏（可选）。** 设置 → 启动时显示锁屏。虽然没有设置密码，iOS 锁屏仍会要求输入密码，输入任意密码即可打开。因此默认关闭。
- **更容易使用主屏幕手势。** 从底边稍上方开始的上滑现在也算作 iOS 的上滑，会交给 iOS 而不是 Android。

## 22 新增

- **启动菜单。** 安装了多个系统时，打开 Xlipse 会显示系统列表；5 秒内没有操作就启动上次使用的系统。触摸屏幕可停止倒计时。
- **重新变得流畅。** 21 中较新的 iOS GPU 驱动在 S24 上导致卡顿；22 改回 18 中运行流畅的驱动。21 的其他修复保留。
- **默认界面尺寸改为 390 pt**（设置 → 显示）。你自己选择过的尺寸会保留。

## 21 新增

- **之前无法联网的应用现在可以联网了。** 自行解析域名的程序（libcurl、部分游戏引擎）之前没有 DNS；Xlipse 现在附带已修复的 DNS 组件。
- **iOS 内的组件更新到 iDroid v0.7.1**，与 Xlipse 的内核一致：相机、声音和剪贴板共享。
- **iOS 中的 Wi-Fi。** 在设置 → iOS Wi-Fi scan permission 中允许并重启 iOS，iOS 会显示 Android 当前连接的 Wi-Fi。
- **更简洁的快捷操作菜单**，带文字标签的按钮和一个 **主屏幕** 按钮，可在 Android 手势占用上滑时使用。

## 20 新增

- **macOS 现在有 GPU 驱动了。** 之前的 Xlipse 缺少 macOS 的 Metal 驱动、音频驱动和 DNS 组件，导致 macOS 没有 GPU，这很可能是它无法启动的原因。现在已经包含。
- **watchOS** 使用来自 iDroid v0.7.1 的 GPU 驱动，与 Xlipse 其余部分匹配。

## 19 新增

- **带 Sileo 的无根越狱。** 更新后首次启动时，Sileo 和 Procursus 软件包工具（apt、dpkg）会安装到 `/var/jb`（约 36 MB，需要一点时间）。插件默认关闭，需要你手动开启；如果某个插件导致 SpringBoard 反复崩溃，Xlipse 会以安全模式启动它并告诉你是哪个插件。
- **无线 CarPlay（实验性）。** 默认关闭。试用方法：设置 → Wireless CarPlay → 填写本机蓝牙地址 → 重启 Xlipse，并在询问时允许蓝牙和附近设备权限。上游只用 Windows 上的 CarPlay 接收端测试过，没有在真车上测试，也不包含蓝牙音乐。
- **画面更流畅。** GPU 主机现在会分别向 Android 报告每帧的 CPU 和 GPU 耗时，让手机更快提升合适的频率。
- iOS 中可显示 Wi-Fi 名称和附近网络（设置 → iOS Wi-Fi scan permission）。

## 修复

- **关闭 Xlipse 现在会关闭 iOS。** 在最近任务中划掉它后，iOS 会停止，而不是继续在后台运行。切换到其他应用时 iOS 仍会保持运行。
- **更新到 0.7-xlipse15 后屏幕变暗、图标变红、没有壁纸。** iOS 无法读取 Xlipse 的 GPU 驱动，于是全部改用 CPU 绘制。现在 Xlipse 会以 iOS 可读取的权限安装该驱动（以及音频驱动），并在下次启动时修复手机上已有的副本。

## 更快

- **每帧拷贝更少。** 纹理和缓冲区只同步实际用到的部分。
- **GPU 主机更快。** 队列等待更少，显示和渲染线程保持在高性能核心上。
- **内核更轻。** iOS 的事件和消息处理中锁等待更少，时钟读取更快。

## 新功能

- **刷新率：自动、60 Hz 或 30 Hz**（设置中）。它取代了“稳定 60”，默认 60 Hz。选择“自动”可达 120 Hz。
- iOS 跟随 Android 的语言、地区、时间格式和深色模式。
- 可选的 iOS 快捷操作悬浮按钮。
- 在设置中列出最近的 iOS 应用崩溃。
- 可让 Android 导航栏保持显示的选项。
- 相机画面更快，以及来自 iDroid v0.7 的许多小修复。

## 保留

- 液态玻璃和动态效果开关（默认开启、完整）、接近 iPhone 的触感反馈，以及针对 Safari 和 Core Animation 的 Xclipse GPU 修复。
- **建议：** 保持 Xclipse GPU 路径关闭，iOS 最流畅；界面尺寸 346 比默认的 390 更省资源。

## 安装

1. 下载下方的 `Xlipse-0.7-xlipse22.apk`，通过文件管理器安装。
2. 它会就地更新 Xlipse，iOS 和你的数据都会保留。
3. 更新后首次启动会重新编译一次 iOS 的 GPU 管线，所以第一分钟可能会卡顿。

需要搭载 Exynos 芯片和 Xclipse GPU 的三星手机（Exynos 2200、2400/2400e、2500、2600）。在其他手机上 Xlipse 无法启动。

如有问题，请在设置 → 分享日志中分享你的日志。
