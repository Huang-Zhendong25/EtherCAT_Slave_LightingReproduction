"""控制会话，配置读回和场景编译。每个进程只服务一个 SSH 会话。"""
import hashlib
import json
import math
import os
import re
import secrets
import time
from pathlib import Path

from native_api import Native, FIELDS, ROOT


def require(valid, reason):
    if not valid:
        raise ValueError(reason)


def integer(v, low, high):
    return type(v) is int and low <= v <= high


def validate_device(d, directions):
    require(integer(d["lamp"], 0, 776) and (not d["lamp"] or d["lamp"] in directions), "灯号无有效方向")
    require(type(d["display"]) is bool and type(d["fan"]) is bool, "显示及风扇必须为开关量")
    require(integer(d["led"], 0, 2) and integer(d["period"], 2, 65535), "指示灯参数无效")
    require(integer(d["mode"], 0, 1) and type(d["ma"]) is list and len(d["ma"]) == 6, "模式或通道数量错误")
    for i, v in enumerate(d["ma"]):
        require(integer(v, 0, 1400) and (not v or v >= (100 if i < 3 else 110)), "电流超出模型范围")
    require(d["mode"] or not any(d["ma"][3:]), "HDR 模式 W/A/C 必须为零")
    require(d["lamp"] or not any(d["ma"]), "解除绑定前须将电流清零")


class Session:
    def __init__(self, mode, nic, output):
        self.mode = mode
        self.native = Native(mode, nic)
        self.maintenance = mode == "maintenance"
        self.backup = self.plan = None
        self.last_run = {}
        self.centers_sha = hashlib.sha256((ROOT / "directions.tsv").read_bytes()).hexdigest()
        self.version = secrets.token_hex(8)
        self.directions = {int(t.split()[0]) for t in (ROOT / "directions.tsv").read_text().splitlines()
                           if t and not t.startswith("#") and int(t.split()[-1]) > 0}
        self.devices = [] if self.maintenance else [self.native.read(i) for i in range(self.native.n)]
        self.path = output / ("bindings-" + mode + ".json")
        self.pending = None
        self.refresh_failed = False
        self.sampled = time.monotonic()
        if self.maintenance:
            return
        require(len({d["uid"] for d in self.devices}) == len(self.devices), "UID 重复")
        # 只恢复身份与显示设置。实机电流每次均重新由操作员提交。
        if self.path.exists():
            saved = json.loads(self.path.read_text())
            restored = []
            for d in self.devices:
                new = {**d, **{k: v for k, v in saved.get(d["uid"], {}).items()
                               if k in ("lamp", "display", "led", "period")}}
                if not new["lamp"]:
                    new["ma"] = [0]*6
                validate_device(new, self.directions)
                restored.append(new)
            self.check_unique(restored)
            for i, item in enumerate(restored):
                if item != self.devices[i]:
                    self.set_one(i, item)

    @staticmethod
    def check_unique(devices):
        ids = [d["lamp"] for d in devices if d["lamp"]]
        require(len(ids) == len(set(ids)), "灯号已占用，交换时请先解除一个绑定")

    @property
    def ready(self):
        return not self.pending and not self.refresh_failed

    def read_station(self, i):
        actual = self.native.read(i, True)
        require(all(actual[k] == self.devices[i][k] for k in ("uid", "calibration")),
                "设备身份或标定版本已变化，请重新连接")
        return actual

    def set_one(self, i, d):
        self.native.configure(i, d)
        actual = self.read_station(i)
        # 0x2005 暂存值逐项读回，0x2003 与 Configured 在原生驱动提交时复核。
        require(all(actual[k] == d[k] for k in FIELDS+["uid", "ma"]), "配置读回值不一致，保持禁光")
        self.devices[i] = actual

    def configure(self, p):
        require(not self.refresh_failed, "请先重新刷新读数，核对所有站的状态")
        require(self.pending in (None, p["uid"]), "请先重新提交待确认站的完整配置")
        i = next((idx for idx, d in enumerate(self.devices) if d["uid"] == p["uid"]), None)
        require(i is not None, "设备标识无效")
        d = {**self.devices[i], **{k:p[k] for k in FIELDS+["ma"]}}
        validate_device(d, self.directions)
        self.check_unique([d if j == i else old for j, old in enumerate(self.devices)])
        saved = json.loads(self.path.read_text()) if self.path.exists() else {}
        saved[d["uid"]] = {k:d[k] for k in ("lamp","display","led","period")}
        self.check_unique(saved.values())
        self.pending = d["uid"]
        self.plan = None
        self.version = secrets.token_hex(8)
        try:
            self.set_one(i,d)
            temp = self.path.with_suffix(".tmp")
            temp.write_text(json.dumps(saved, indent=2))
            os.replace(temp,self.path)
        except Exception as exc:
            # 可能仅有灯号、显示设置或部分暂存值落地。禁止自动重放写操作。
            reason = ""
            try:
                actual = self.read_station(i)
                self.devices[i] = actual
                if "0x2005:08" in str(exc) and "0x06090030" not in str(exc):
                    if actual.get("dac_error"):
                        reason = "，" + actual["dac_error"]
                    elif actual["fault"] == 7 or "0x06060000" in str(exc):
                        reason = "，从站 DAC 设置失败，请检查 I²C 及 DAC 供电"
            except Exception as read_error:
                reason = f"，状态读回失败（{read_error}）"
            self.devices[i] = dict(self.devices[i], ma=[0]*6)
            if isinstance(exc, (RuntimeError, ValueError)):
                raise type(exc)(f"{exc}{reason}。已禁光，请核对后重新提交本站") from exc
            raise
        self.pending = None
        return self.inventory()

    def inventory(self):
        return dict(mode=self.mode, devices=self.devices, version=self.version, protocol=0x0200,
                    cycle_ns=4000000, ready=self.ready, pending=[self.pending] if self.pending else [],
                    centers_sha256=self.centers_sha,
                    stations=list(range(1,self.native.n+1)) if self.maintenance else [])

    def compile(self, p):
        self.plan = None
        require(self.ready and p["version"] == self.version, "设备配置已改变，请重新核对")
        active = p["active"]
        require(type(active) is list and len(set(active)) == len(active) and len(active)>0, "参与组无效")
        enabled = [d["uid"] in active for d in self.devices]
        require(sum(enabled) == len(active), "存在未接入的设备")
        ids = {str(d["lamp"]) for d,b in zip(self.devices,enabled) if b}
        require("0" not in ids and len(ids)==len(active), "未绑定或重复的灯号")
        bindings={d["uid"]:[d["lamp"],d["mode"],*d["ma"]] for d,b in zip(self.devices,enabled) if b}
        require(p.get("bindings")==bindings,"灯号、模式或电流档与设备读回值不符")
        info=p["provenance"]
        kind=info["kind"]
        require(kind in ("demo","single","hdr","sync_test"),"场景来源无效")
        if kind=="single":
            require(len(active)==1,"单灯装调只能选择一个 UID")
        elif kind=="sync_test":
            require(len(active)>=2, "同步验证至少需要两盏灯")
        elif kind=="demo":
            require(self.mode=="sim","演示清单仅允许模拟模式")
        else:
            for key in ("centers","targets","calibration"):
                require(re.fullmatch(r"[0-9a-f]{64}",info[key]),"缺少方向表、目标或标定摘要")
            require(all(type(info[k]) is bool for k in ("verified","compress","equal"))
                    and math.isfinite(info["gain"]) and info["gain"]>=0,"验算参数错误")
            require(all(not v[1] and all(v[2:5]) for v in bindings.values()),"HDR 须配置三路 RGB 电流")
            if self.mode=="real":
                require(info["verified"],"实机需要已确认的实测验算")
                require(info["centers"]==self.centers_sha,"方向表与主站不一致，请核对 directions.tsv")
        require(len(json.dumps(info))<=1024,"场景来源字段过长")
        for d,b in zip(self.devices,enabled):
            if b:
                validate_device(d,self.directions)
                require(any(d["ma"]), "请先为参与灯具提交电流档")
                require(not d["fault"], f"站 {d['station']} 故障 {d['fault']}，请先恢复故障并刷新读数")
        frames = []
        require(type(p["frames"]) is list and 1 <= len(p["frames"]) <= 4096, "场景数量须为 1～4096")
        require(len(p["frames"])*len(self.devices)<=250000,"请缩短播放段")
        for f in p["frames"]:
            require(integer(f["cycles"],1,21600000),"驻留周期超出范围")
            require(type(f["duties"]) is dict and set(f["duties"])==ids, "每帧必须完整覆盖参与灯号")
            flat = []
            for d,b in zip(self.devices,enabled):
                values = f["duties"][str(d["lamp"])] if b else [0]*6
                require(type(values) is list and len(values)==6 and all(integer(x,0,65535) for x in values),
                        "每灯需六个 U16 占空比")
                require(all(not x or d["ma"][j] for j,x in enumerate(values)), "禁用电流档不能有占空比")
                flat.extend(values)
            frames.append((f["cycles"],flat))
        if kind=="sync_test":
            require(len(frames)==1 and frames[0][0]==1250 and not any(frames[0][1]),
                    "同步验证仅允许 1250 周期、单场全零占空比")
        token=secrets.token_hex(8)
        body=json.dumps([bindings,info,p["frames"]],sort_keys=True,separators=(",",":"),allow_nan=False)
        digest=hashlib.sha256(body.encode()).hexdigest()
        self.plan=token,frames,enabled,dict(plan_sha256=digest,provenance=info)
        return {"token":token, "frames":len(frames),"plan_sha256":digest}

    def read_chain(self):
        # 原生层对每份镜像独立双读，顺序与物理位置一致，每站固定 2048 字节。
        return tuple(self.native.sii(station=n) for n in range(1,self.native.n+1))

    def maintenance_call(self, op, p):
        saved, self.backup = self.backup, None
        count = self.native.n
        station = p.get("station", 1 if count == 1 else None)
        require(integer(station,1,count), "请选择有效物理站号，维护中请勿换线")
        i = station - 1
        if op == "sii_read":
            chain = self.read_chain()
            signature = hashlib.sha256(b"".join(chain)).hexdigest()
            self.backup = station, chain, signature
            return dict(station=station, count=count, chain_sha256=signature,
                        hex=chain[i].hex(), sha256=hashlib.sha256(chain[i]).hexdigest())
        require(op=="sii_write" and p.get("confirm")=="WRITE SII" and saved is not None,
                "须先读取备份并确认写入")
        previous, chain, signature = saved
        require(station==previous and p.get("chain_sha256",signature if count==1 else None)==signature,
                "物理站或整链摘要不符，请重新备份")
        original = chain[i]
        require(hashlib.sha256(original).hexdigest()==p["backup_sha256"], "备份摘要不符")
        data = bytes.fromhex(p["hex"])
        require(data!=original and len(data)==2048, "镜像无变化或大小错误")
        for lo,hi in [(0,16),(28,48),(58,128)]:
            require(data[lo:hi]==original[lo:hi],"候选修改了受保护的板级数据")
        from sii_codec import verify, parse_esi
        verify(parse_esi((ROOT/"LustageLight.xml").read_bytes()),original,data)
        require(self.read_chain()==chain,"站序或 SII 发生变化，请重新备份")
        self.native.sii(data, station=station)
        require(self.read_chain()==chain[:i]+(data,)+chain[i+1:],
                "写后整链校验失败，保持供电并核对各站，请勿重复写入")
        return dict(verified=True, station=station)

    def call(self, op, p):
        if op=="hello":
            return self.inventory()
        if self.maintenance:
            return self.maintenance_call(op, p)
        if op=="status":
            return dict(**self.native.status(), age=round(time.monotonic()-self.sampled,2),
                        plan_sha256=self.last_run.get("plan_sha256",""),
                        provenance=json.dumps(self.last_run.get("provenance",{}),sort_keys=True),
                        repeat=self.last_run.get("repeat",False))
        if op=="stop":
            self.plan=None
            self.native.lib.lm_command(3)
            return {}
        st=self.native.status()
        if op in ("run","hold","black"):
            require(self.plan is not None and st["active"] and st["mode"] in ("playing","holding","black"),
                    "当前没有播放任务或正在禁光")
            require(self.last_run.get("provenance",{}).get("kind")!="sync_test", "同步验证只允许立即禁光")
            require(self.last_run.get("provenance",{}).get("kind")!="single" or self.last_run.get("repeat"),
                    "限时试亮期间只允许立即禁光")
            self.native.lib.lm_command({"run":0,"hold":1,"black":2}[op])
            return {}
        require(not st["active"],"正在控制，请先禁光并等待退出 OP")
        if op=="refresh":
            self.refresh_failed=True
            self.plan=None
            self.version=secrets.token_hex(8)
            snapshot=[]
            for i,d in enumerate(self.devices):
                actual=self.read_station(i)
                if d["uid"] == self.pending:
                    actual=dict(actual, ma=[0]*6)
                else:
                    require(all(actual[k]==d[k] for k in FIELDS+["ma"]),"设备配置已变化，请重新连接核对")
                snapshot.append(actual)
            self.devices=snapshot
            self.sampled=time.monotonic()
            self.refresh_failed=False
            return self.inventory()
        if op=="configure":
            return self.configure(p)
        if op=="upload":
            return self.compile(p)
        if op=="play":
            require(self.plan is not None and p["token"]==self.plan[0] and self.ready,"请重新预装场景")
            require(type(p["repeat"]) is bool,"循环参数错误")
            require(not p["repeat"] or self.plan[3]["provenance"]["kind"]!="sync_test", "同步验证禁止循环")
            if self.mode=="real":
                require(p.get("confirm")=="ENABLE" and not st["error"],"须确认允许输出或先处理故障")
            self.native.play(*self.plan[1:3],p["repeat"])
            self.last_run=dict(**self.plan[3],repeat=p["repeat"])
            return {}
        if op=="reset":
            require(self.ready, "配置尚未完成")
            enabled=[bool(d["lamp"] and any(d["ma"])) for d in self.devices]
            require(any(enabled),"没有已完成电流配置的设备")
            self.plan=None
            self.native.play([(1,[0]*(6*len(enabled)))],enabled,False,True)
            self.last_run={}
            return {}
        raise ValueError("未知操作")
