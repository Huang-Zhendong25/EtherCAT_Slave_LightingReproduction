#!/usr/bin/env python3
"""SSH 标准流服务。网络暴露由用户已有的 SSH 访问控制负责。"""
import argparse
import fcntl
import json
import os
import re
import subprocess
import sys
from pathlib import Path
from session import Session, require

BASE = Path(__file__).resolve().parents[1]
MAX_REQUEST = 16 * 1024 * 1024


def guard_nic(nic):
    require(re.fullmatch(r"[a-zA-Z0-9_.-]{1,15}",nic) and nic!="lo" and not nic.startswith("-"),
            "请指定 EtherCAT 专口")
    require((Path("/sys/class/net")/nic/"device").exists(),"无此物理网卡")
    def ip(*args):
        return json.loads(subprocess.check_output(["ip","-j",*args]))
    routes=ip("route","show","default")+ip("-6","route","show","default")
    peer=os.environ.get("SSH_CONNECTION","").split()
    if peer:
        routes+=ip(*(["-6"] if ":" in peer[0] else []),"route","get",peer[0])
    require(all(r.get("dev")!=nic for r in routes), "拒绝使用默认路由或 SSH 管理口")
    devices=ip("addr","show","dev",nic)
    require(len(devices)==1 and "master" not in devices[0] and
            not any(a.get("scope")=="global" for a in devices[0].get("addr_info",[])),
            "该接口仍承担普通网络，请核实专口")
    require("UP" in devices[0]["flags"] and "LOWER_UP" in devices[0]["flags"],
            "专口未启用或没有载波")


def serve():
    ap=argparse.ArgumentParser()
    ap.add_argument("--mode",choices=["sim","real","maintenance"],default="sim")
    ap.add_argument("--nic",default="")
    ap.add_argument("--state-dir",type=Path,default=BASE/"output")
    args=ap.parse_args()
    if args.mode!="sim":
        guard_nic(args.nic)
        endpoint=Path("/run")/f"lustage-{args.mode}-{args.nic}.sock"
        if os.getenv("LUSTAGE_SOCKET_SERVICE")!="yes" and endpoint.is_socket():
            from relay import bridge
            # SSH 桥接直接用 fd 1 回传 JSON。此进程不会加载 SOEM。
            return bridge(endpoint)
        mask=int(next(line.split()[1] for line in Path("/proc/self/status").read_text().splitlines()
                      if line.startswith("CapEff:")),16)
        if os.getenv("LUSTAGE_SOCKET_SERVICE") != "yes" and not (mask & 0x3000 == 0x3000):
            raise ValueError(f"未找到 {args.mode} 服务入口，请在 Ubuntu 执行 sudo systemctl start lustage-{args.mode}-{args.nic}.socket")
        require(mask & 0x3000 == 0x3000, "硬件服务缺少网卡权限，请核对服务配置")
    # 只有实际运行原生库的进程才需要将 SOEM 可能的诊断输出隔离到 stderr。
    reply=os.fdopen(os.dup(1),"w",encoding="utf-8")
    os.dup2(2,1)
    args.state_dir.mkdir(exist_ok=True, parents=True)
    lockdir=BASE/"output" if args.mode=="sim" else args.state_dir
    lockdir.mkdir(exist_ok=True)
    lock=(lockdir/("sim.lock" if args.mode=="sim" else "physical.lock")).open("a")
    service=None
    counter=0
    try:
        while True:
            raw=sys.stdin.buffer.readline(MAX_REQUEST+1)
            if not raw or len(raw)>MAX_REQUEST or not raw.endswith(b"\n"):
                break
            rid=0
            op=None
            try:
                msg=json.loads(raw)
                rid=msg["id"]
                require(type(rid) is int and rid>counter and msg["v"]==1,"协议版本或请求编号无效")
                counter=rid
                op=msg["op"]
                # 先消费首条请求。否则扫描失败时套接字仍有未读的 hello，
                # 系统关闭连接会让 SSH 桥接只收到 ECONNRESET，掩盖 SDO 错误。
                if service is None:
                    try:
                        fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
                    except BlockingIOError as exc:
                        raise ValueError("主站正被占用，请先断开另一控制或维护会话") from exc
                    service=Session(args.mode,args.nic,args.state_dir)
                result=service.call(op,msg.get("data",{}))
                answer={"id":rid,"ok":True,"data":result}
            except Exception as exc:
                answer={"id":rid,"ok":False,"error":str(exc)[:500]}
                if service is not None and op in ("configure", "refresh") and not service.ready:
                    answer["inventory"]=service.inventory()
                if service is None:
                    print(f"主站会话未建立 ({args.mode} {args.nic}): {exc}", file=sys.stderr, flush=True)
            reply.write(json.dumps(answer,ensure_ascii=False,separators=(",",":"))+"\n")
            reply.flush()
            if service is None:
                break
    finally:
        if service is not None:
            service.native.lib.lm_close()


if __name__=="__main__":
    try:
        serve()
    except (ValueError,RuntimeError,OSError) as exc:
        raise SystemExit(str(exc))
