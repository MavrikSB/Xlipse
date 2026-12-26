#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

set -e
cd "$(dirname "$0")/.."
. scripts/device.sh

quote_args() {
  for arg do
    printf " '"
    while [ "${arg#*\'}" != "$arg" ]; do
      printf '%s' "${arg%%\'*}" "'\\''"
      arg=${arg#*\'}
    done
    printf "%s'" "$arg"
  done
}

case " $* " in
  *' /usr/local/bin/hidkeyboard '*|*' /usr/local/bin/hidmouse '*|*' /usr/local/bin/hidgamepad '*)
    case " $* " in
      *' --panel-port '*|*' --scratch '*) echo 'HID tests supply their own panel and scratch' >&2; exit 1 ;;
      *' /usr/local/bin/hidmouse '*) testname=hidmouse ;;
      *' /usr/local/bin/hidgamepad '*) testname=hidgamepad ;;
      *) testname=hidkeyboard ;;
    esac
    run=$DEV/run-$testname
    port=$((40000 + $$ % 20000))
    dsh "test -e '$D/root/sbin/launchd' && mkdir -p '$run' '$D/root/usr/local/bin'"
    dput build/android/ikernel "$run/ikernel"
    dput "build/guest/$testname" "$D/root/usr/local/bin/$testname"
    dsh "IDROID_PANEL_BIND=127.0.0.1 '$run/ikernel' --root '$D/root' --scratch '$run' --panel-port $port$(quote_args "$@") $port"
    exit ;;
esac
if [ "${IDROID_TARGET:-shell}" = app ]; then
  if [ "${IDROID_PREPARE:-}" != skip ]; then
    dsh "[ -e $D/root/sbin/launchd ]" || { echo "the app has no firmware on $ANDROID_SERIAL (scripts/demo.sh)" >&2; exit 1; }
    dstop $DEV/ikernel
    dsh "mkdir -p $DEV/run $D/root/usr/local/bin"
    dput build/android/ikernel $DEV/ikernel
    (
      archive=$(mktemp)
      trap 'rm -f "$archive"' EXIT
      (cd build/guest && COPYFILE_DISABLE=1 tar cf - --exclude '*.dSYM' .) > "$archive"
      adb exec-in $AS tar xf - -C $D/root/usr/local/bin < "$archive"
    )
    if [ "${IDROID_PREPARE:-}" = only ]; then exit 0; fi
  else
    dstop $DEV/ikernel
  fi
  adb shell "$AS $DEV/ikernel --root $D/root --scratch $DEV/run --panel-port 0$(quote_args "$@")"
  exit
fi
if [ "${IDROID_TARGET:-shell}" = local ]; then
  if [ "${IDROID_PREPARE:-}" != skip ]; then
    [ -e "$D/root/sbin/launchd" ] || { echo "no firmware in $D/root (fwprep install -root $D/root)" >&2; exit 1; }
    dkill
    dput build/android/ikernel "$IK"
    mkdir -p "$D/root/usr/local/bin"
    for f in build/guest/*; do
      case "$f" in *.dSYM) continue;; esac
      [ -f "$f" ] && cp "$f" "$D/root/usr/local/bin/"
    done
    resolve_island_fill "$@"
    island_fill="$IDROID_ISLAND_FILL"
    [ -n "$IDROID_ISLAND_SCRATCH" ] && island_fill=keep
    IDROID_ISLAND_FILL="$island_fill" scripts/prepare-data.sh >/dev/null
    if [ "${IDROID_PREPARE:-}" = only ]; then exit 0; fi
  else
    dkill
  fi
  exec "$IK" --root "$D/root" --panel-port 0 "$@"
fi
if [ "${IDROID_PREPARE:-}" != skip ]; then
  adb push -q scripts/kill-guests.sh $D/kill-guests.sh >/dev/null
  adb shell "sh $D/kill-guests.sh" || true
  adb push -q build/android/ikernel $D/ikernel >/dev/null
  for f in build/guest/*; do
    case "$f" in *.dSYM) continue;; esac
    adb push -q "$f" $D/root/usr/local/bin/ >/dev/null
  done
  resolve_island_fill "$@"
  island_fill="$IDROID_ISLAND_FILL"
  [ -n "$IDROID_ISLAND_SCRATCH" ] && island_fill=keep
  IDROID_ISLAND_FILL="$island_fill" scripts/prepare-data.sh >/dev/null
  if [ "${IDROID_PREPARE:-}" = only ]; then exit 0; fi
else
  adb shell "sh $D/kill-guests.sh" || true
fi
adb shell "$D/ikernel --root $D/root$(quote_args "$@")"
