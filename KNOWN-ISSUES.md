# Known issues

Read this before reporting a problem with Xlipse. If you have something new about one of these, add
it with your logs to the issue that is there. Numbers and links to `tiann/iDroid` lead to iDroid,
the project Xlipse is a fork of: please do not report Xlipse's problems there.

## iOS gets slower when the phone is hot

Under constant heavy use a Galaxy S24 reaches 45 °C and Android slows the processor and the GPU
down. There are then short hitches when a swipe or an app starts. Let the phone cool, and take it
off the charger while you use iOS. 0.12-xlipse48 fixed most of the slowdown that came before it:
update if you have an older version.

## Camera

iOS's Camera uses the phone's cameras, but its start can stall the GPU of an Exynos phone for a
moment. **Settings → Hardware and permissions** has a switch that turns the camera off.

## Faster GPU paths

**Settings → Display and graphics → Faster GPU paths (experimental)** is off at first. It allows
barriers inside a rendering, which Samsung's driver has to support: the Galaxy S24's does not, and
there the switch changes nothing. If iOS does not reach the Home Screen with it on, Xlipse turns it
off for the next start.

**GPU Driver → RADV (experimental)** in the same place runs iOS on
[radv-xclipse](https://github.com/JimVulkan/radv-xclipse) in place of Samsung's driver. It is never
chosen by itself and has not been proven with Xlipse: it can draw wrong, be slower, or freeze the
phone until you hold the power button. If iOS does not reach the Home Screen with it, the next start
goes back to Samsung's driver.

## Wine shared page on macOS

Wine needs a fixed mapping at `0x7ffe0000` for its shared user data
([#5390](https://github.com/tiann/iDroid/issues/5390)). An ordinary arm64
executable reserves the first 4 GiB with `__PAGEZERO`, which covers that address.
The [mapping test](tests/abi/vmfixed.c) gets `KERN_INVALID_ADDRESS` with this
layout on native Apple silicon macOS too.

Xlipse supports fixed mappings in the gap left by a macOS executable with
an explicit smaller `__PAGEZERO` and `__TEXT` at or above 4 GiB. This requires
the host range from 1 GiB to 4 GiB to be free at startup. If it is occupied,
Xlipse keeps the 4 GiB minimum. Check `TASK_VM_INFO.min_address` in the
loader process. A successful mapping at another address cannot satisfy Wine.

## Bluetooth stays off in macOS

Xlipse does not start its Bluetooth bridge for macOS. Granting Nearby devices access on
Android won't turn on Bluetooth in macOS ([#1453](https://github.com/tiann/iDroid/issues/1453#issuecomment-7873171247)).

The Bluetooth bridge is available to iPhone guests outside Safe Mode on Android 12
or later with Bluetooth LE. To pair headphones, put them in pairing mode. In iOS,
open **Settings → Bluetooth** and turn Bluetooth on. Allow Nearby devices access
when Android asks.

## Wi-Fi shows “Android Wi-Fi” or nearby networks are missing

Xlipse shares Android's Wi-Fi state with iOS ([#235](https://github.com/tiann/iDroid/pull/235)).
If you see “Android Wi-Fi” instead of the network name, check that Xlipse has precise
location access in Android Settings. With only approximate location access, Android
can hide the network name and scan results.
If macOS shows only the connected network even with permission granted, see
[#3806](https://github.com/tiann/iDroid/issues/3806).

## iOS 18.6.2

It is newer here than iOS 27.2.1 and less complete:

- Bluetooth, CarPlay, the Apple Watch link, AirDrop to Quick Share, packages and tweaks, the
  Dynamic Island and other screen sizes than the iPhone 14's are made for iOS 27.2.1 and not
  offered.
- The Weather widget can stay at "Weather Unavailable".
- iOS restarted itself once in iDroid's tests, minutes into a first boot, for a reason not found.

## Other open problems

From iDroid, and still open:

- **No cellular service.** iOS has no cellular modem. It can still use Android's
  Internet connection ([#96](https://github.com/tiann/iDroid/issues/96)). Try loading a page in Safari. **Mobile signal** in the app's
  Settings → Hardware and permissions (off at first) shows the phone's own signal in iOS's
  status bar, for display only.
- **No network in some apps, or in all of iOS**: [#210](https://github.com/tiann/iDroid/issues/210).
- **Photos draws a photo black at full size** (its thumbnail draws): [#193](https://github.com/tiann/iDroid/issues/193).
- **AirDrop and the stopwatch link with the watch** need parts that run inside iOS and are not in
  Xlipse's builds yet.
- **tvOS and HomeView** are not tested in Xlipse.
- **App Store downloads do not run.** They are encrypted. Unencrypted `.ipa` files do.

## What a phone needs

The setup guide checks these. A phone with a red item cannot run Xlipse, and needs no issue.

| Requirement | Notes |
| --- | --- |
| Exynos 2200, 2400, 2400e, 2500 or 2600 with its Xclipse GPU | Snapdragon versions of the same phones have another GPU and are refused. |
| 8 GB of memory recommended | Android may stop iOS when memory runs low. |
| 50 GB of free storage for iOS | Less with a firmware file you already have. |

Only the Galaxy S24 (SM-S921B, Exynos 2400, Android 15) is tested for each release.

## How to report

Right after the problem, before reopening the app (each boot overwrites the log), long-press
Xlipse's icon → **Settings** → **Feedback and diagnostics** → **Share logs**. Attach the ZIP to a
[bug report](https://github.com/MavrikSB/Xlipse/issues/new/choose).
