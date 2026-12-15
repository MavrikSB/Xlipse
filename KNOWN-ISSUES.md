# Known issues

Read this before reporting. If something here is what you see, there is no need for a new issue;
if you have something new about it, add it with your logs.

## Still open

- **No cellular service.** iOS has no cellular modem; it reaches the Internet through Android's
  connection either way.
- **The Wi-Fi network's name** shows in iOS only after you allow Settings → **iOS Wi-Fi scan
  permission** (precise location) and restart iOS. iOS cannot join or change networks itself.
- **The lock screen asks for a passcode** that was never set (Settings → Lock screen at start,
  on by default); any code opens it.
- **Android's navigation gestures** take swipes that start at the very bottom or top edge. Use
  **Home** in the quick actions (Settings → Quick actions button), the Back gesture from the right
  edge, or keep Android's navigation bar shown (Settings).
- **Signing in with an Apple ID and the App Store** are not supported: they need Apple's device
  attestation and FairPlay, which Xlipse will not get around. Install unencrypted IPAs from
  Settings → Install IPA instead.
- **Photos draws a photo black at full size** (its thumbnail draws), and **video in Safari** does
  not play yet. iDroid v0.7.1's GPU driver may draw them, but it made iOS laggy on the S24, so Xlipse
  keeps the earlier one.
- **A widget extension crashes now and then** at the start (Calculator, World Clock and others);
  launchd starts it again. Logs of one help.

## Fixed in 0.7-xlipse21, to be confirmed

- **No network in apps that call `getaddrinfo()`** (libcurl, some game engines): Xlipse shipped
  iDroid v0.5's DNS helper, older than its fix for libc lookups. It now ships v0.7.1's.

## The Xclipse GPU paths

Settings → **Xclipse GPU paths** is off at first. On, iOS starts with Core Animation's
precompiled pipelines and SwiftUI's drawing on the GPU. If iOS cannot draw that way on your
phone, Xlipse turns the switch off by itself, shows a notice and restarts iOS: share the logs
afterwards (the previous boot's logs are in them) so it can be fixed.

## Faster GPU paths

Settings → **Faster GPU paths** is on by default since 0.7-xlipse28 (turn it off there if iOS
draws wrongly on your phone). The GPU uses iDroid's newest render pass
changes. Since 0.7-xlipse27 they only run on a Samsung Xclipse (920 or newer, by Vulkan vendor,
device and driver), and they were measured on a Galaxy S24: smoother, with the long hitches when
opening an app mostly gone. A `files/gpu-fast-mask` file with one number selects single paths for
testing. If iOS does not reach the Home Screen with them on,
Xlipse turns the switch off before the next start and Settings says so. Closing Xlipse before the
Home Screen shows counts the same way. If iOS draws wrongly with them on, turn the switch off and
share the logs.

## Fixed in 0.7-xlipse28, 29, 30, 31 and 32, to be confirmed

- **Buttons at the very top could not be tapped** (Home Screen edit mode's Cancel/Add pills):
  fixed in 28.
- **Sileo tweaks would not install** ("requires mobilesubstrate"): ElleKit is now staged in
  the bootstrap and injection enables itself when ElleKit is present. Fixed in 29.
- **Upstream merge (0.7-xlipse30) is untested on a phone.** The panel and speaker moved to
  private Unix sockets (the TCP port is kept beside them and recorded in `files/panel.port`
  when it is not the default), and the GPU host gained its peer watcher. If iOS does not
  draw after updating, share the logs: `files/ikernel.log` says which panel link listened,
  and `files/gpu-host.log` shows whether iOS opened the GPU.
- **A sideloaded app crashes at launch** (Discord, for one): 31 fixes two installer causes
  (symlinks inside the IPA unpacked as text files, and XML-only-entitlement signatures
  left without DER entitlements) — reinstall the IPA on 31 first. Still open upstream
  (#36): the installer creates no App Groups container for a sideloaded app's declared
  groups. If it still crashes, share the logs right after the crash (before reopening):
  the crash report separates a framework load failure from a missing-container abort.
- **The 32 cherry-picks are untested on a phone.** The network/DNS rework (#2224), the
  mach_vm reclamation ABI fix (#2245), the thread-identifier/vm_read changes (#2235), the
  macOS XPC consolidation (#2248) and the gpu-host retire-wake skip (#2256) were built
  and compile-verified here only. If networking, memory pressure or the macOS profile
  regresses after updating, share the logs from that boot.

## Fixed in 0.7-xlipse35, to be confirmed

- **Sileo installs died in dpkg** ("error creating new backup file
  var/jb/Library/dpkg/status-old: Permission denied"): the real cause was
  Android refusing dpkg's hard-link backup of its status file, fixed in
  0.7-xlipse36 (ikernel now falls back to a copy). The bootstrap's dpkg state
  is also writable now (35).
- **Respring froze the app.** Every respring path used to SIGKILL
  SpringBoard instantly; they now send SIGTERM first, wait two seconds,
  and only then SIGKILL what is left. If a respring still freezes your
  phone, share the logs from that moment (`ikernel.log` and
  `gpu-host.log`): they show whether SpringBoard exited cleanly and
  whether launchd brought it back.

- **Installs errored at the last step** ("Unable to register
  /var/jb/Applications/Sileo.app" from uikittools' uicache during dpkg
  trigger processing): uicache is now a stub that wakes the installer
  daemon, which registers jailbreak apps itself. Fixed in 37.

## Fixed in 0.7-xlipse26, to be confirmed

- **Sileo failed to install tweaks.** The installer's progress messages broke its connection to
  Sileo.
- **The lock screen clock was blank** over the wallpaper.

## How long it takes

Preparing the firmware takes a few minutes after the download. The first boot of a new system
moves iOS's system apps into place and takes several minutes, with the app in front or not; later
boots take under a minute. The first visit to each screen compiles its GPU pipelines, so it can
stutter once; the compiled pipelines are kept for every boot after.

A first boot still short of the Home Screen after ten minutes is stuck: report it with the logs.

## What a phone needs

The first-run guide checks these; a phone with a red item cannot run Xlipse.

| Requirement | Notes |
| --- | --- |
| A Samsung Exynos chip with an Xclipse GPU | Exynos 2200 (Xclipse 920), 2400 and 2400e (Xclipse 940), 2500 (Xclipse 950) and later. Xlipse does not start on anything else. Tested on the Galaxy S24 (Exynos 2400). |
| Linux 5.13 or later, or a 5.10 kernel with the PAC key-control prctl backported | Android's 5.10 kernels (the Galaxy S22's) have it; only a system update from Samsung can bring a newer kernel. |
| 8 GB of memory | |
| 50 GB of free storage | |

## The signing key

Xlipse's releases are signed with its own key and install as their own app (`dev.xlipse.panel`),
next to the original iDroid if you have it. Sign your own builds with your own key
([TRADEMARKS.md](TRADEMARKS.md)).

## How to report

Long-press Xlipse's icon → **Settings** → **Share logs**, after the problem, and attach the ZIP file
to a [bug report](https://github.com/MavrikSB/Xlipse/issues/new/choose). The current and the
previous boot's logs are both in it.
