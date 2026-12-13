# SPDX-License-Identifier: GPL-3.0-or-later
import collections
import os
import shutil
import subprocess
import threading
import tkinter as tk

adb = shutil.which("adb") or os.path.expandvars(
    r"%LOCALAPPDATA%\Android\Sdk\platform-tools\adb.exe"
)
pipe = "files/dev/bt/cp-live"
latest = collections.deque(maxlen=1)
closed = threading.Event()


def read_frames():
    with subprocess.Popen(
        [adb, "exec-out", "run-as", "dev.idroid.panel", "cat", pipe],
        stdout=subprocess.PIPE, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
    ) as proc:
        try:
            while not closed.is_set():
                if proc.stdout.readline(32) != b"P6\n":
                    break
                size = proc.stdout.readline(32)
                w, h = map(int, size.split())
                if not (0 < w <= 1280 and 0 < h <= 720) or proc.stdout.readline(16) != b"255\n":
                    break
                data = proc.stdout.read(3 * w * h)
                if len(data) != 3 * w * h:
                    break
                latest.append(b"P6\n" + size + b"255\n" + data)
        finally:
            proc.terminate()


def update():
    global count
    if latest:
        image = tk.PhotoImage(data=latest.pop(), format="PPM")
        screen.configure(image=image)
        screen.image = image
        count += 1
        root.title(f"iDroid · CarPlay 预览 (ADB) · {count}")
    if not worker.is_alive() and not latest:
        root.title("iDroid · CarPlay 预览已断开")
        return
    root.after(16, update)


if __name__ == "__main__":
    root = tk.Tk()
    root.title("iDroid · 等待 CarPlay 画面 (ADB)")
    screen = tk.Label(root, text="等待 iOS 输出 CarPlay 画面", borderwidth=0)
    screen.pack()
    count = 0
    worker = threading.Thread(target=read_frames, daemon=True)
    worker.start()
    update()
    root.mainloop()
    closed.set()
