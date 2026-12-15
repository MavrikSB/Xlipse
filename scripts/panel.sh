#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later







HERE=$(cd "$(dirname "$0")" && pwd)
PORT=${PANEL_PORT:-27142}
adb forward tcp:$PORT tcp:27042 > /dev/null
exec python3 -c '
import runpy, socket, sys
port, script = int(sys.argv[1]), sys.argv[2]
connect = socket.create_connection
socket.create_connection = lambda a, *k, **kw: connect((a[0], port), *k, **kw)
sys.argv = [script] + sys.argv[3:]
runpy.run_path(script, run_name="__main__")
' "$PORT" "$HERE/../tools/panel.py" "$@"
