# SPDX-License-Identifier: GPL-3.0-or-later
import argparse, json, os, re, subprocess, time, math
from pathlib import Path

def stats(values):
    d = sorted(x for x in values if x > 0)
    if not d:
        return {"intervals": 0}
    return dict(intervals=len(d), over20=sum(x > 20 for x in d),
                p95_ms=round(d[math.ceil(len(d)*.95)-1],2), max_ms=round(d[-1],2))

def adb(cmd):
    exe=Path(os.environ['LOCALAPPDATA'])/'Android/Sdk/platform-tools/adb.exe'
    return subprocess.check_output([str(exe),'shell',cmd],timeout=6,text=True)

def current():
    info=adb('pidof libgpuhost.so; dumpsys window | grep mCurrentFocus; dumpsys SurfaceFlinger --list | grep "iDroid panel"; pidof test-ikernel || true')
    lines=info.strip().splitlines()
    if len(lines)!=3 or not lines[0].isdigit() or "dev.idroid.panel/" not in lines[1]:
        raise SystemExit('跳过采样，iDroid 未处于标准 GPU 前台环境')
    return lines[0],re.search(r'iDroid panel#\d+',lines[2]).group()

def sample(seconds):
    pid,layer=current()
    seen=set()
    end=time.monotonic()+seconds
    baseline=True
    while time.monotonic()<end:
        if current()!=(pid,layer):
            raise SystemExit('图层或进程发生变化，丢弃本轮')
        raw=adb('dumpsys SurfaceFlinger --latency "'+layer+'"')
        stamps={int(row.split()[1]) for row in raw.splitlines() if len(row.split())==3 and row.split()[1].isdigit()}
        stamps={t for t in stamps if 0<t<2**63-1}
        if baseline:
            cutoff=max(stamps,default=0)
            baseline=False
        seen.update(t for t in stamps if t>cutoff)
        time.sleep(.35)
    ts=sorted(seen)
    ds=[(b-a)/1e6 for a,b in zip(ts,ts[1:])]
    return dict(layer=layer,stats=stats(ds),intervals_ms=ds)

if __name__=='__main__':
    arg=argparse.ArgumentParser()
    arg.add_argument('--seconds',type=float,default=8)
    arg.add_argument('--baseline',action='store_true')
    args=arg.parse_args()
    if args.baseline:
        runs=json.loads((Path(__file__).resolve().parents[1] / 'work/gpu-baseline/scene-raw.json').read_text())
        for name,indices in [('列表',[0,1]),('返回',[2]),('桌面',[3,4]),('打开设置',[5])]:
            print(name,stats([d for run in runs for i in indices for d in run[i]]))
    else:
        print(json.dumps(sample(args.seconds)))
