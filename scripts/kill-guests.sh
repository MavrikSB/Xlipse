#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

i=0; n=1
while [ $n -gt 0 ] && [ $i -lt 20 ]; do
  n=0; i=$((i + 1))
  for p in /proc/[0-9]*; do
    for t in "$p"/task/*; do
      case "$(readlink "$t/exe" 2>/dev/null)" in
        */ikernel*) kill -9 "${p#/proc/}" 2>/dev/null; n=$((n + 1)); break ;;
      esac
    done
  done
done
