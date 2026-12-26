"""Python 与 liblustage.so 的唯一边界。周期线程不回调 Python。"""
import ctypes as c
import os
from pathlib import Path

ROOT = Path(__file__).resolve().parent
FIELDS = "lamp display led period fan mode".split()
STATS = ("mode error frame cycles wkc expected target late_us max_us misses bad_wkc "
         "fifo pinned locked phase_us confirmed station feedback_errors dc_ns first_target last_checked").split()
FAILURES = ["", "启动未完成", "管理心跳超时", "错过发送窗口", "WKC 异常", "DC 周期错误",
            "从站未就绪或故障锁存", "提交周期不一致", "未确认全部禁光", "主站内部错误"]
MODES = ["idle", "starting", "playing", "holding", "black", "fault"]


def describe_dac(code, detail):
    if not code:
        return ""
    chip, stage, value = code >> 24, (code >> 16) & 255, code & 0xffff
    attempt, channel = detail >> 8, detail & 255
    location = f"DAC{chip} / I²C{chip}" + (f" 通道 {channel}" if channel else "")
    if stage in (1, 2):
        bits = {1: "总线错误", 2: "仲裁丢失", 4: "无应答 NACK", 8: "溢出", 32: "超时"}
        reason = "、".join(name for bit, name in bits.items() if value & bit)
        op = "写入" if stage == 1 else "读取"
        error = f"{op}失败 {reason} (HAL 0x{value:04X})"
    else:
        name = {3: "状态字节", 4: "高字节", 5: "低字节"}.get(stage, "数据")
        error = f"{name}校验失败，预期 0x{value >> 8:02X}，读到 0x{value & 255:02X}"
    return f"{location} 第 {attempt} 次{error}"


class Native:
    def __init__(self, mode, nic):
        self.lib = l = c.CDLL(str(ROOT / "build/liblustage.so"))
        ptr = c.POINTER
        l.lm_error.restype = c.c_char_p
        l.lm_setup_error.restype = c.c_char_p
        l.lm_open.argtypes = (c.c_char_p, c.c_int)
        l.lm_read.argtypes = (c.c_int, c.c_char_p, ptr(c.c_int), c.c_int)
        l.lm_dac.argtypes = (c.c_int, ptr(c.c_uint32))
        l.lm_set.argtypes = (c.c_int, ptr(c.c_int))
        l.lm_play.argtypes = (c.c_int, ptr(c.c_uint16), ptr(c.c_uint32), ptr(c.c_uint8),
                              c.c_int, c.c_int, c.c_int, c.c_int)
        l.lm_status.argtypes = (ptr(c.c_int64), ptr(c.c_uint16), ptr(c.c_uint32),ptr(c.c_uint16))
        l.lm_sii_station.argtypes = (c.c_int, ptr(c.c_uint8), c.c_int)
        l.lm_close.restype = l.lm_command.restype = None
        self.n = l.lm_open(nic.encode(), ["sim", "real", "maintenance"].index(mode))
        self.check(self.n > 0)
        self.cpu = int(os.getenv("LUSTAGE_CPU", "-1" if mode == "sim" else "7"))
        self.fifo = int(os.getenv("LUSTAGE_FIFO", "0" if mode == "sim" else "50"))

    def check(self, ok):
        if not ok:
            raise RuntimeError(self.lib.lm_error().decode(errors="replace") or "主站拒绝了本次操作")

    def read(self, i, refresh=False):
        uid, buf = c.create_string_buffer(25), (c.c_int * 20)()
        self.check(self.lib.lm_read(i, uid, buf, refresh))
        item = dict(zip(FIELDS, buf[:6]))
        item.update(uid=uid.value.decode(), station=i+1, ma=buf[6:12], temp=buf[12]/10 if buf[13] else None,
                    fault=buf[14], calibration=buf[15],counters=[int(x)&0xffffffff for x in buf[16:20]])
        for key in ("display", "fan"):
            item[key] = bool(item[key])
        diag = (c.c_uint32 * 3)()
        self.check(self.lib.lm_dac(i, diag))
        item.update(dac_version=diag[0], dac_code=diag[1], dac_detail=diag[2],
                    dac_error=describe_dac(diag[1], diag[2]))
        return item

    def configure(self, i, d):
        buf = (c.c_int * 12)(*[int(d[k]) for k in FIELDS], *d["ma"])
        self.check(self.lib.lm_set(i, buf))

    def sii(self, value=None, *, station=1):
        buf = (c.c_uint8 * 2048)()
        if value is not None:
            if len(value) != 2048:
                raise ValueError("镜像必须为 2048 B")
            buf[:] = value
        self.check(self.lib.lm_sii_station(station, buf, int(value is not None)))
        return bytes(buf)

    def play(self, frames, enabled, repeat, reset=False):
        duty = [x for f in frames for x in f[1]]
        self.check(self.lib.lm_play(len(frames), (c.c_uint16 * len(duty))(*duty),
                                   (c.c_uint32 * len(frames))(*(f[0] for f in frames)),
                                   (c.c_uint8 * self.n)(*enabled), repeat, reset, self.cpu, self.fifo))

    def status(self):
        stats, tx, hist = (c.c_int64 * len(STATS))(), (c.c_uint16 * (2*self.n))(), (c.c_uint32 * 256)()
        sent=(c.c_uint16*(8*self.n))()
        active = self.lib.lm_status(stats, tx, hist,sent)
        result = dict(zip(STATS, stats))
        result["active"] = bool(active)
        result["mode"] = MODES[result["mode"]]
        result["message"] = FAILURES[result["error"]]
        result["setup_preop"] = False
        if not active and result["error"] == 1:
            result["message"] += " " + self.lib.lm_setup_error().decode(errors="replace")
            result["setup_preop"] = bool(self.lib.lm_setup_preop())
        result["tx"] = [tx[2*i:2*i+2] for i in range(self.n)]
        result["last_command"] = [sent[8*i:8*i+8] for i in range(self.n)]
        total = sum(hist)
        for name, threshold in [("p99", .99), ("p999", .999)]:
            acc = 0
            for i, count in enumerate(hist):
                acc += count
                if acc >= total*threshold:
                    result[name] = i*10 if total else 0
                    break
        return result
