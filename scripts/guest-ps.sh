#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

wanted=$1
for p in /proc/[0-9]*; do
  for t in "$p"/task/*; do
    case "$(readlink "$t/exe" 2>/dev/null)" in
      */ikernel*|*/libikernel.so|*/"libikernel.so (deleted)")
        name=$(cat "$p/comm" 2>/dev/null) || break
        [ -z "$wanted" ] || [ "$name" = "$wanted" ] || break
        stat=$(cat "$p/stat" 2>/dev/null) || break
        set -- ${stat##*) }
        printf '%s %s cpu %s thr %s\n' "${p#/proc/}" "$name" "${12}" "${18}"
        break ;;
    esac
  done
done
