#!/system/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later

BIN=$1; DIR=$2; LIST=$3; OUT=$4; LIMIT=${5:-180}
ROOT=${BIN%/bin/*}
mkdir -p "$OUT/logs" "$ROOT/tmp" "$ROOT/home"
cd "$DIR" || exit 2
export CARGO_MANIFEST_DIR="$DIR" TMPDIR="$ROOT/tmp" HOME="$ROOT/home" RUST_BACKTRACE=1
export NEXTEST=1 NEXTEST_EXECUTION_MODE=process-per-test
n=0
while IFS= read -r name; do
    n=$((n + 1))
    log="$OUT/logs/$n.log"
    start=$(date +%s)
    timeout -s KILL "$LIMIT" "$BIN" --exact "$name" --nocapture > "$log" 2>&1
    status=$?
    echo "$status $(($(date +%s) - start)) $name" >> "$OUT/results.txt"
    if [ "$status" -eq 0 ]; then
        rm -f "$log"
    else
        echo "# $name: exit $status" >> "$log"
    fi
done < "$LIST"
echo done > "$OUT/finished"
