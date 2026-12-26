"""No network devices required. Spawn the real service using isolated state."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time

BASE=Path(__file__).resolve().parents[1]
work=tempfile.TemporaryDirectory(dir=BASE/"output")
number=0


def start():
    return subprocess.Popen([sys.executable, "-B", str(BASE/"code/server.py"),"--mode","sim",
                             "--state-dir",work.name],stdin=subprocess.PIPE,stdout=subprocess.PIPE,text=True)


def call(op, data=None, ok=True):
    global number
    number+=1
    msg=dict(id=number,v=1,op=op,data=data or {})
    proc.stdin.write(json.dumps(msg)+"\n")
    proc.stdin.flush()
    resp=json.loads(proc.stdout.readline())
    assert resp["id"]==number and resp["ok"]==ok,resp
    return resp.get("data")


def wait(mode):
    for _ in range(150):
        st=call("status")
        if st["mode"]==mode:
            return st
        time.sleep(.02)
    raise AssertionError(st)


def finish():
    proc.stdin.close()
    assert proc.wait(timeout=4)==0


proc=start()
old=call("hello")
dev=old["devices"][1]
assert dev["lamp"]==480
call("configure",dict(dev,lamp=37),False)
call("configure",dict(dev,lamp=777),False)
call("configure",dict(dev,ma=[1]*6),False)
cfg=call("configure",dict(dev,lamp=482,display=False))
assert cfg["devices"][1]["lamp"]==482 and not cfg["devices"][1]["display"]
frame={"cycles":30,"duties":{"482":[13000,4000,10,0,0,0]}}
plan=dict(version=cfg["version"],active=[dev["uid"]],frames=[frame,dict(frame,cycles=55)],
          bindings={dev["uid"]:[482,0,300,300,300,0,0,0]},provenance={"kind":"single"})
call("upload",dict(plan,bindings={}),False)
call("upload",dict(plan,provenance={"kind":"unknown"}),False)
call("upload",dict(plan,version=old["version"]),False)
call("upload",dict(plan,frames=[dict(frame,duties={"482":[1,0,0,1,0,0]})]),False)
def go(loop=True):
    data=call("upload",plan)
    call("play",dict(token=data["token"],repeat=loop))
    st=wait("playing")
    time.sleep(.035)
    st=call("status")
    assert st["wkc"]==st["expected"] and st["tx"][1][0]&12==12
    assert st["plan_sha256"]==data["plan_sha256"] and st["repeat"]==loop
    assert 0<st["first_target"]<=st["last_checked"]==st["dc_ns"]//4000000
    assert st["tx"][0][0]&12==0 and st["tx"][1][1]==(st["target"]-1)%65536


go()
call("configure",dev,False)
for command,mode in [("hold","holding"),("black","black"),("run","playing"),("stop","idle")]:
    call(command)
    if command=="stop":
        call("run",ok=False)
    wait(mode)
assert call("status")["confirmed"]
go(False)
for op in ("hold","black","run"):
    call(op,ok=False)
ended=wait("idle")
assert ended["confirmed"] and not ended["setup_preop"]
assert ended["last_checked"]-ended["first_target"]+1==85
go()
time.sleep(2.1)
assert wait("fault")["error"]==2
call("reset")
assert wait("idle")["confirmed"]
finish()
proc=start()
assert call("hello")["devices"][1]["lamp"]==482
finish()
print("PASS binding/readback/restart, invalid config, stale plan, PDO, hold/black/stop, end, timeout/reset")
