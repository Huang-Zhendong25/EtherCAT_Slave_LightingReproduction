"""单个 SSH 会话承载有序请求。QProcess 全程异步，不在界面定时发送 PDO。"""
import json
import re
import time
from PySide6.QtCore import QObject, QProcess, QTimer, Signal


class Link(QObject):
    feedback=Signal(dict)
    online=Signal(dict)
    offline=Signal(str)
    error=Signal(str)
    configuration_failed=Signal(str,dict,str)

    def __init__(self,parent=None):
        super().__init__(parent)
        self.process=None
        self.pending={}
        self.number=0
        self.timer=QTimer(self)
        self.timer.setInterval(200)
        self.timer.timeout.connect(self.tick)
        self.mode=""
        self.ready=False
        self.writing=False

    def open(self,alias,mode,nic):
        if self.process:
            return
        if not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_.-]{0,90}",alias):
            self.error.emit("请填入有效的 SSH 配置别名")
            return
        if mode!="sim" and not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_.-]{0,14}",nic):
            self.error.emit("实机模式需要指定已核对的专用网口")
            return
        self.mode=mode
        self.buffer=bytearray()
        self.stderr=""
        self.reason=""
        self.closing=False
        self.last=time.monotonic()
        p=self.process=QProcess(self)
        p.readyReadStandardOutput.connect(self.read)
        p.readyReadStandardError.connect(self.diagnostics)
        p.started.connect(lambda:self.request("hello",{},self.accept))
        p.finished.connect(self.done)
        p.errorOccurred.connect(lambda code:self.done() if code==QProcess.FailedToStart else None)
        command="cd /home/firefly/LUSTER/EtherCAT/code && exec python3 -B server.py --mode "+mode
        if mode!="sim":
            command+=" --nic "+nic
        p.start("ssh.exe",["-T","-o","BatchMode=yes","-o","ConnectTimeout=7",
                           "-o","ServerAliveInterval=3","-o","ServerAliveCountMax=2",alias,command])
        self.timer.start()

    def accept(self,inventory):
        if (inventory.get("protocol"),inventory.get("cycle_ns"),inventory.get("mode"))!=(512,4000000,self.mode):
            self.close("协议、模式或 DC 周期不匹配")
            return
        self.ready=True
        self.online.emit(inventory)

    def request(self,op,data,callback=None):
        if not self.process or self.closing or (not self.ready and op!="hello"):
            self.error.emit("请先连接主站")
            return
        self.number+=1
        rid=self.number
        packet=json.dumps(dict(v=1,id=rid,op=op,data=data),allow_nan=False,separators=(",",":")).encode()+b"\n"
        if len(packet)>16*1024*1024:
            self.error.emit("场景超过 16 MiB，请拆分")
            return
        self.pending[rid]=(op,callback)
        if len(self.pending)==1:
            self.last=time.monotonic()
        if op=="sii_write":
            self.writing=True
        if self.process.write(packet)!=len(packet):
            self.close("命令发送失败")

    def read(self):
        if not self.process:
            return
        self.buffer.extend(self.process.readAllStandardOutput().data())
        while b"\n" in self.buffer:
            line,_,self.buffer=self.buffer.partition(b"\n")
            try:
                r=json.loads(line)
                op,callback=self.pending.pop(r["id"])
            except (ValueError,TypeError,KeyError):
                self.close("服务响应无法识别，请检查远端版本")
                return
            self.last=time.monotonic()
            if op=="sii_write":
                self.writing=False
            if not r.get("ok"):
                if op=="hello":
                    self.close(r["error"])
                elif op in ("configure","refresh") and isinstance(r.get("inventory"),dict):
                    if not self.closing:
                        self.configuration_failed.emit(op,r["inventory"],r["error"])
                else:
                    self.error.emit(r["error"])
            elif callback and not self.closing:
                callback(r["data"])

    def diagnostics(self):
        if self.process:
            self.stderr=(self.stderr+self.process.readAllStandardError().data().decode("utf8","replace"))[-1200:]

    def tick(self):
        if not self.process or self.closing:
            return
        # PRE-OP 下配置、刷新与心跳共用串行通道，等待读回时使用下方请求超时。
        reading=any(op in ("configure","refresh") for op,cb in self.pending.values())
        if self.ready and self.mode!="maintenance" and not reading and time.monotonic()-self.last>2.5:
            self.close("管理心跳中断，主站需重新连接。输出状态未知")
            return
        if self.pending and time.monotonic()-self.last>(120 if self.writing else 30):
            reason="EEPROM 写入结果未知，请勿断电或重试，核实远端状态" if self.writing else ("维护读取超时" if self.mode=="maintenance" else "主站无响应，输出状态未知")
            self.writing=False
            self.close(reason)
            return
        if self.ready and self.mode!="maintenance" and not any(op=="status" for op,cb in self.pending.values()):
            self.request("status",{},self.feedback.emit)

    def close(self,reason=""):
        p=self.process
        if not p or self.closing or self.writing:
            return
        self.reason=reason
        if self.ready and self.mode!="maintenance":
            self.request("stop",{})
        self.closing=True
        self.timer.stop()
        p.closeWriteChannel()
        QTimer.singleShot(4000,lambda: p.kill() if self.process is p else None)

    def done(self,*unused):
        if not self.process:
            return
        self.timer.stop()
        self.diagnostics()
        p=self.process
        message=self.reason or (self.stderr.strip() or p.errorString() if not self.closing else "")
        if self.writing:
            message="EEPROM 写入结果未知，请保持供电，核实远端状态，勿直接重试。"+message
        self.ready=self.writing=False
        self.pending.clear()
        self.process=None
        p.deleteLater()
        self.offline.emit(message)
