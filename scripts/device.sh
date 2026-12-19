# SPDX-License-Identifier: GPL-3.0-or-later

export ANDROID_SERIAL="${ANDROID_SERIAL:-emulator-5554}"
PKG=dev.idroid.panel
STAGE=/data/local/tmp/idroid
case "${IDROID_TARGET:-shell}" in
  shell|app|local) ;;
  *) echo "IDROID_TARGET=$IDROID_TARGET: shell, app or local" >&2; exit 1 ;;
esac
if [ "${IDROID_TARGET:-shell}" = local ]; then
  case "$(uname -sm)" in
    "Linux aarch64"|"Linux arm64") ;;
    *) echo "IDROID_TARGET=local needs arm64 Linux (this is $(uname -sm))" >&2; exit 1 ;;
  esac
  D="${IDROID_LOCAL_DIR:-$(pwd)/work/local}"
  mkdir -p "$D"
  D="$(cd "$D" && pwd)"
  STAGE=$D
  AS=
  IK=$D/ikernel
  DEV=$D
  dpush() { cp "$1" "$2"; }
elif [ "${IDROID_TARGET:-shell}" = app ]; then
  D=/data/user/0/$PKG/files
  AS="run-as $PKG"
  DEV=$D/dev
  IK="$(adb shell pm path $PKG | tr -d '\r' | sed -n 's|^package:\(.*\)/base.apk$|\1|p')/lib/arm64/libikernel.so"
  dpush() {
    adb push -q "$1" "/data/local/tmp/idroid-push.$$" >/dev/null
    dsh "cp /data/local/tmp/idroid-push.$$ '$2'"
    adb shell rm -f "/data/local/tmp/idroid-push.$$"
  }
else
  D=$STAGE
  AS=
  IK=$D/ikernel
  DEV=$D
  dpush() { adb push -q "$1" "$2" >/dev/null; }
fi
dsh() { printf '%s\n' "$1" | adb shell $AS sh; }
dput() {
  [ "$(dsh "md5sum '$2' 2>/dev/null" | cut -d' ' -f1)" = "$(md5 -q "$1" 2>/dev/null || md5sum "$1" | cut -d' ' -f1)" ] && return 0
  adb push -q "$1" "/data/local/tmp/idroid-push.$$" >/dev/null
  dsh "cp /data/local/tmp/idroid-push.$$ '$2.new' && chmod 755 '$2.new' && mv '$2.new' '$2'"
  adb shell rm -f "/data/local/tmp/idroid-push.$$"
}
dstop() {
  dsh 'for p in $(ps -o pid= -u $(id -u)); do e=$(readlink /proc/$p/exe 2>/dev/null); for x in '"$*"'; do case "$e" in $x|"$x (deleted)") kill -9 $p 2>/dev/null;; esac; done; done'
}
dsystem() {
  [ -n "$(dsh 'for p in $(ps -o pid= -u $(id -u)); do case "$(readlink /proc/$p/exe 2>/dev/null)" in */libikernel.so*|'"$STAGE"'/ikernel*) grep -q -a launchd /proc/$p/cmdline 2>/dev/null && echo $p;; esac; done' | head -1)" ]
}
dkill() {
  adb shell am force-stop $PKG
  for as in "" "run-as $PKG"; do
    printf '%s\n' 'i=0; n=1; while [ $n -gt 0 ] && [ $i -lt 20 ]; do n=0; i=$((i+1)); for p in $(ps -o pid= -u $(id -u)); do for t in /proc/$p/task/*; do case "$(readlink $t/exe 2>/dev/null)" in */ikernel*|*/libikernel.so) kill -9 $p 2>/dev/null; n=$((n+1)); break;; esac; done; done; done' | adb shell $as sh 2>/dev/null || true
  done
}
if [ "${IDROID_TARGET:-shell}" = local ]; then
  dsh() { printf '%s\n' "$1" | sh; }
  dput() {
    cmp -s "$1" "$2" && return 0
    cp "$1" "$2.new" && chmod 755 "$2.new" && mv "$2.new" "$2"
  }
  dkill() {
    dsh 'i=0; n=1; while [ $n -gt 0 ] && [ $i -lt 20 ]; do n=0; i=$((i+1)); for p in $(ps -o pid= -u $(id -u)); do for t in /proc/$p/task/*; do case "$(readlink $t/exe 2>/dev/null)" in "'"$IK"'"|"'"$IK"' (deleted)") kill -9 $p 2>/dev/null; n=$((n+1)); break;; esac; done; done; done' 2>/dev/null || true
  }
fi

# Scans ikernel CLI options up to the guest executable and sets:
#   IDROID_ISLAND_FILL     "1" when the last --dynamic-island is "always", else ""
#   IDROID_ISLAND_SCRATCH  "1" when --scratch is given (leave shared root plist alone)
#   IDROID_ISLAND_SILEO    "1" when --sileo is given
resolve_island_fill() {
  IDROID_ISLAND_FILL=""
  IDROID_ISLAND_SCRATCH=""
  IDROID_ISLAND_SILEO=""
  while [ $# -gt 0 ]; do
    opt=$1
    case "$opt" in
      -*) shift ;;
      *) break ;;
    esac
    case "$opt" in
      --sileo)
        IDROID_ISLAND_SILEO=1
        ;;
      --avc-decoder|--hevc-decoder|--vp9-decoder|--av1-decoder|--pacga-trap|--adaptive-phase|--no-frame-pace|--tweaks|--no-qos-nice)
        ;;
      --keyboard|--mouse|--gamepad)
        i=0
        while [ $i -lt 6 ] && [ $# -gt 0 ]; do shift; i=$((i + 1)); done
        ;;
      --dynamic-island)
        [ $# -gt 0 ] || break
        if [ "$1" = "always" ]; then IDROID_ISLAND_FILL=1; else IDROID_ISLAND_FILL=""; fi
        shift
        ;;
      --scratch)
        [ $# -gt 0 ] || break
        IDROID_ISLAND_SCRATCH=1
        shift
        ;;
      *)
        [ $# -gt 0 ] || break
        shift
        ;;
    esac
  done
}
