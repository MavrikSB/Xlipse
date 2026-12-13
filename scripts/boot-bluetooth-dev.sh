#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
umask 077
lib=$1
if [ "${6:-}" = iap ]; then
  export IDROID_IAP_IN=1
  case "${7:-}" in
    ""|none|*[!0-9A-Fa-f]*) ;;
    *)
      export IDROID_PAIRED_PHONE=$7
      export IDROID_CARPLAY_DISPLAY_UUID=b7e6c5a0-1111-4000-8000-000000000001
      ;;
  esac
fi
controller=${3:-android}
if [ "${4:-}" = wifi ]; then
  export IDROID_WIFI=1
  case "${5:-}" in [A-Z][A-Z]) export IDROID_WIFI_COUNTRY=$5 ;; esac
fi

case "$controller" in android|usb) ;; *) exit 2 ;; esac
case "${2:-normal}" in
  stop) controller=stop; set -- ;;
  normal) set -- ;;
  trace) set -- --log bluetooth ;;
  *) exit 2 ;;
esac
cd /data/user/0/dev.idroid.panel/files
base=$PWD
if [ "${IDROID_IAP_IN:-}" = 1 ] && [ -p "$base/dev/bt/cp-live" ]; then
  export IDROID_DISPLAY_PREVIEW="$base/dev/bt/cp-live"
fi
test -x "$lib/libgpuhost.so"
test -x dev/bt/btkernel
test -s ble.key
port=27042
if [ -s panel.port ]; then
  port=$(cat panel.port)
  case "$port" in ''|*[!0-9]*) exit 2 ;; esac
  [ "$port" -gt 1023 ] && [ "$port" -le 65535 ] || exit 2
fi
set -- --panel-port "$port" "$@"
test ! -s ikernel.args
test ! -s ikernel.run
rm -f dev/bt/wifi-start dev/bt/accessory.pid
for pid in $(pidof btkernel libgpuhost.so accessory-route || true); do
  exe=$(readlink "/proc/$pid/exe" || true)
  case "$exe" in
    "$base/dev/bt/btkernel"|"$base/dev/bt/btkernel (deleted)"|"$base/dev/bt/accessory-route"|"$base/dev/bt/accessory-route (deleted)"|"$lib/libgpuhost.so") kill -9 "$pid" 2>/dev/null || true ;;
  esac
done
rm -f "$base/wlan-state" "$base/wlan-state.new"
[ "$controller" != stop ] || exit 0
if [ -x dev/bt/fwprep ]; then
  dev/bt/fwprep job -root "$base/root" >dev/bt/fwprep-job.log 2>&1
fi
cd gpu
HOME=$PWD TMPDIR=$PWD/tmp nohup "$lib/libgpuhost.so" --no-batch --display "$lib/libidroidrelay.so" @dev.idroid.panel.gpu </dev/null >"$base/dev/bt/gpu.log" 2>&1 &
cd "$base"
for i in $(seq 1 100); do
  grep -q 'gpu-host: listening on' dev/bt/gpu.log && break
  sleep 0.1
done
grep -q 'gpu-host: listening on' dev/bt/gpu.log
if [ -n "${IDROID_WIFI:-}" ]; then
  test -x dev/bt/accessory-route
  echo "$$" > dev/bt/wifi-start
fi
IDROID_BT_CONTROLLER="$controller" nohup sh -c '
  token=$1
  shift
  if [ -n "${IDROID_WIFI:-}" ]; then
    for i in $(seq 1 50); do
      [ -s wlan-state ] && break
      sleep 0.1
    done
    [ "$(cat dev/bt/wifi-start 2>/dev/null)" = "$token" ] || exit 1
  fi
  exec "$@"
' idroid-start "$$" "$base/dev/bt/btkernel" --root "$base/root" \
  --battery-socket "$base/battery.sock" --torch-socket "$base/torch.sock" --gpu @dev.idroid.panel.gpu \
  --guest-env CA_DISABLE_PRECOMPILED_PIPELINES=1 --guest-env CA_DISABLE_COMPRESSED_CG_IMAGES=1 \
  --guest-env RB_DISABLE_GPU=1 --guest-env CA_DISABLE_COMPUTE_BLUR=1 \
  --guest-env CA_DISABLE_BACKDROP_COMPUTE=1 --refresh 120 "$@" /sbin/launchd \
  </dev/null >dev/bt/boot.log 2>&1 &
kernel=$!
if [ -x dev/bt/accessory-route ]; then
  nohup "$base/dev/bt/accessory-route" "$kernel" </dev/null >dev/bt/accessory.log 2>&1 &
  echo "$!" > dev/bt/accessory.pid
fi
echo "$kernel"
