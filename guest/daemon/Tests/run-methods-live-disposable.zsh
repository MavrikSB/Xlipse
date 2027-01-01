#!/bin/zsh
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

root=${0:a:h:h:h}
version=${VPHONE_IPHONE_VERSION:-27.0.1}

if [ -n "${VPHONE_BUNDLE-}" ]; then
  bundle=$VPHONE_BUNDLE
elif [ -n "${VPHONE_SKIP_BUILD-}" ]; then
  bundle=$root/.build/XcodeBundle/Build/Products/Debug/VPhone.bundle
else
  bundle=$(zsh "$root/scripts/build-bundle.zsh")
fi
cli=$bundle/Contents/MacOS/vphone-cli
[ -x "$cli" ] || { print -u2 "no built bundle at $bundle"; exit 2; }
"$cli" host preflight > /dev/null 2>&1 || {
  print -u2 "host preflight failed; run $cli host preflight for the reason"
  exit 2
}

vm=live-$$
created=0
cleanup() {
  if [ $created = 1 ] && [ -z "${VPHONE_KEEP_VM-}" ]; then
    "$cli" vm stop "$vm" > /dev/null 2>&1 || true
    "$cli" vm delete "$vm" --force > /dev/null 2>&1 || print -u2 "could not delete $vm; remove it with: $cli vm delete $vm --force"
  fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

created=1
createlog=$root/.build/methods-create.log
if ! "$cli" vm create "$vm" --iphone-version "$version" --skip-first-boot 2>&1 | tee "$createlog"; then
  if grep -q 'needs root' "$createlog"; then
    created=0
    print -u2 "no template for this build yet; operator must build it once (kept as a cache), then rerun and delete the seed VM:"
    print -u2 "  sudo -E $cli vm create live-seed --iphone-version $version --skip-first-boot"
    print -u2 "  $cli vm delete live-seed --force"
  fi
  print -u2 "vm create failed"
  exit 2
fi
print -r -- "vm=$vm"
code=0
VPHONE_BUNDLE=$bundle VPHONE_VM=$vm zsh "$root/VPhoneDaemon/Tests/run-methods-live.zsh" || code=$?
[ -n "${VPHONE_KEEP_VM-}" ] && print -r -- "kept vm $vm"
exit $code
