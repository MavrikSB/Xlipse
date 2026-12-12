# Known issues

Read this before reporting. If something here is what you see, there is no need for a new issue;
if you have something new about it, add it with your logs.

## Still open

- **iOS shows Wi-Fi off and no cellular service.** iOS reaches the Internet through Android's
  connection whatever these show: try a page in Safari. iOS has no cellular modem.
- **No network in some apps.** Programs that resolve names with `getaddrinfo()` themselves (libcurl,
  some game engines) can fail where Safari and Network.framework work.
- **Photos draws a photo black at full size** (its thumbnail draws).
- **Android's navigation gestures get in the way of iOS's** swipe up from the bottom and swipes
  down from the top. For the Home Screen, a Back gesture from the right edge of the screen, or the
  Back button, works; switching One UI to the navigation buttons helps.
- **Video in Safari** does not play yet.
- **Signing in with an Apple ID and the App Store** are not supported: they need Apple's device
  attestation and FairPlay. Install unencrypted IPAs from Settings → Install IPA instead.
- **A widget extension crashes now and then** at the start (Calculator, World Clock and others);
  launchd starts it again.

## The Xclipse GPU paths

Settings → **Xclipse GPU paths** is off at first. On, iOS starts with Core Animation's
precompiled pipelines and SwiftUI's drawing on the GPU. If iOS cannot draw that way on your
phone, Xlipse turns the switch off by itself, shows a notice and restarts iOS: share the logs
afterwards (the previous boot's logs are in them) so it can be fixed.

## Fast pipeline linking

Settings → **Fast pipeline linking** is off at first. On, the GPU builds each new screen's
pipelines from shader pieces it already compiled, so new screens stutter less. It is new: if
anything draws wrong with it on, turn it off and share the logs. The log's
`metal2vulkan: fast link:` lines say whether the phone took it.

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
