"""Lustage 光场工作台入口。UI 只发管理消息，任何页面都不能直接驱动 PDO。"""
import re
import sys
from pathlib import Path
from PySide6.QtWidgets import (QApplication,QMainWindow,QWidget,QVBoxLayout,QComboBox,
                               QLineEdit,QTabWidget,QMessageBox,QScrollArea,QSizePolicy)
from PySide6.QtCore import Qt,QTimer
from PySide6.QtGui import QFont
from controls import label,button,row,STYLE
from transport import Link
from devices import Devices, Single
from playback import Playback, Diagnostics
from imaging import create_pages
from maintenance import MaintenancePage

TABS=["HDR 解析","RGB 混色","灯具与标定","场景播放","单灯调试","同步诊断","设备维护"]
PHASE={"starting":"同步准备","playing":"播放中","holding":"保持出光","black":"同步黑场",
       "fault":"故障","idle":"已禁光"}


def disconnect_reason(mode, connected, reason):
    if mode=="maintenance":
        return ("维护连接中断。" if connected else "未能进入设备维护。")+reason
    if connected:
        return "连接中断，输出状态未知。"+reason
    m=re.fullmatch(r"slave (\d+): (.+)",reason)
    if m:
        station,detail=m.groups()
        if detail.startswith("SII identity or mailbox mismatch"):
            return f"站 {station} 的 SII 身份或邮箱不匹配。请切换到「实机 · 维护」，核对该物理站的 EEPROM。"
        status=re.fullmatch(r"PRE-OP scan failed, AL state (0x[\da-fA-F]+), PDI errors=(\d+), check F407 and SPI wiring",detail)
        if status:
            al,count=status.groups()
            return f"站 {station} 未进入 PRE-OP（AL {al}，PDI 累计错误 {count}）。请检查该站 F407、SPI 飞线、供电和共地。"
    return "未能连接主站。"+reason


class MainWindow(QMainWindow):
    def __init__(self):
        super().__init__()
        self.devices=[]
        self.version=None
        self.config_ready=False
        self.pending_uids=set()
        self.refresh_failed=False
        self.maintenance_stations=[]
        self.connected=self.maintenance=self.real=self.busy=self.arming=False
        self.quitting=False
        self.ticket=0
        self.last_state={}
        self.play_names=[]
        self.directions={}
        path=Path(__file__).parent/"assets/directions.tsv"
        for line in path.read_text(encoding="utf8").splitlines():
            if line and not line.startswith("#"):
                f=line.split()
                if int(f[-1])>0:self.directions[int(f[0])]=tuple(map(float,f[1:3]))
        self.preview_directions=self.directions
        self.setWindowTitle("Lustage   ·   穹顶光场工作台")
        self.resize(1360,850)
        self.setMinimumSize(980,640)
        shell=QWidget()
        shell.setObjectName("shell")
        self.setCentralWidget(shell)
        main=QVBoxLayout(shell)
        main.setContentsMargins(17,12,17,10)
        self.link=Link(self)
        self.link.online.connect(self.on_open)
        self.link.offline.connect(self.on_close)
        self.link.feedback.connect(self.on_state)
        self.link.error.connect(self.on_error)
        self.link.configuration_failed.connect(self.on_configuration_failed)
        self.alias=QLineEdit("ec3588")
        self.alias.setToolTip("Windows OpenSSH 配置中的别名")
        self.alias.setMaximumWidth(110)
        self.nic=QLineEdit()
        self.nic.setMaximumWidth(110)
        self.nic.setPlaceholderText("专用网口")
        self.nic.hide()
        self.backend=QComboBox()
        self.backend.addItems(["模拟 · Ubuntu","实机 · 控制","实机 · 维护"])
        self.backend.currentIndexChanged.connect(lambda i:self.nic.setVisible(i!=0))
        self.connect_btn=button("连接主站",self.connect_toggle,True)
        self.state=label("离线","state")
        self.state.setWordWrap(False)
        self.all_off=button("■   立即禁光",self.stop)
        self.all_off.setObjectName("stop")
        self.count=label("4 ms  /  250 Hz","micro")
        self.count.setWordWrap(False)
        main.addLayout(row(label("Lustage","brand"),self.backend,self.alias,self.nic,self.connect_btn,
                           None,self.count,self.state,self.all_off))
        self.tabs=QTabWidget()
        self.hdr,self.rgb=create_pages(self)
        self.device_page=Devices(self)
        self.playback=Playback(self)
        self.single=Single(self)
        self.diag=Diagnostics(self)
        self.sii=MaintenancePage(self)
        for name,page in zip(TABS,[self.hdr,self.rgb,self.device_page,self.playback,self.single,self.diag,self.sii]):
            scroll=QScrollArea()
            scroll.setFrameShape(QScrollArea.NoFrame)
            scroll.setWidgetResizable(True)
            scroll.setWidget(page)
            self.tabs.addTab(scroll,name)
        main.addWidget(self.tabs,1)
        self.message=label("可离线解析 HDR。连接 ec3588 的模拟主站后，可用四盏模拟灯测试。","micro")
        footer=label("LUSTAGE　 /　协议 0x0200","micro")
        footer.setWordWrap(False)
        end=row(self.message,footer)
        end.setStretch(0,1)
        main.addLayout(end)
        self.show_page(3)

    def show_page(self,index):
        self.tabs.setCurrentIndex(index)

    def notify(self,text):
        self.message.setToolTip(str(text))
        self.message.setText(str(text)[:170])
        self.message.setStyleSheet("")

    def fail(self,text):
        self.notify(text)
        self.message.setStyleSheet("color:#A53034;font-weight:bold")

    def confirm(self,text):
        return QMessageBox.question(self,"请确认实机操作",text,QMessageBox.Yes|QMessageBox.No,
                                    QMessageBox.No)==QMessageBox.Yes

    def group(self):
        return [d for d in self.devices if d["active"]]

    def show_count(self):
        self.count.setText(f"参与 {len(self.group())} / {len(self.devices)}　·　4 ms" if self.devices else "4 ms  /  250 Hz")

    def idle(self,*,configuring=False):
        if not self.connected or self.maintenance:
            self.fail("请先连接模拟或实机控制主站")
            return False
        if self.busy or self.arming or any(op!="status" for op,cb in self.link.pending.values()):
            self.fail("请先禁光，等待主站操作结束")
            return False
        if not configuring and not self.config_ready:
            self.fail(self.retry_hint())
            return False
        return True

    def request(self,op,payload,callback=None):
        self.link.request(op,payload,callback)

    def connect_toggle(self):
        if self.link.process:
            if self.link.writing:
                return self.fail("正在写入 EEPROM，不能断开")
            self.connect_btn.setEnabled(False)
            self.ticket+=1
            self.link.close()
            return
        mode=["sim","real","maintenance"][self.backend.currentIndex()]
        if mode!="sim" and not self.confirm("确认使用独立 EtherCAT 网口，已核对物理接线及对端设备，且没有其他主站？"+("维护期间请保持接线和供电不变，按从主站起的物理顺序选站。" if mode=="maintenance" else "")):
            return
        self.link.open(self.alias.text().strip(),mode,self.nic.text().strip())
        if self.link.process:
            self.state.setText("正在连接")
            self.connect_btn.setText("取消连接")
            for w in [self.backend,self.alias,self.nic]:w.setEnabled(False)
            self.notify("正在通过 SSH 启动主站…")

    def retry_hint(self):
        if self.refresh_failed or not self.pending_uids:
            return "读数未确认，已禁止播放。请在「灯具与标定」再次刷新读数。"
        stations="、".join(str(d["station"]) for d in self.devices if d["uid"] in self.pending_uids)
        return f"站 {stations} 配置待确认，已禁止播放。请在「灯具与标定」逐站核对并重新提交。"

    def on_configuration_failed(self,op,result,error):
        self.device_page.keep_edits()
        self.inventory(result,failed=op)
        detail=result.get("dac_error")
        if detail and detail not in error:
            error+=" · "+detail
        self.fail(error+"　"+self.retry_hint() if not self.config_ready else error)

    def inventory(self,result,*,configured=False,failed=None):
        old={d["uid"]:d["active"] for d in self.devices}
        was_ready=self.config_ready
        self.devices=result["devices"]
        self.pending_uids=set(result.get("pending",[]))
        self.config_ready=result.get("ready") is True and not self.pending_uids
        if not failed or failed=="refresh":
            self.refresh_failed=failed=="refresh"
        self.version=result["version"] if self.config_ready else None
        for d in self.devices:
            d["active"]=old.get(d["uid"],True)
        self.device_page.update_list()
        self.single.update_list()
        self.show_count()
        if not self.config_ready:
            self.state.setText("配置待确认")
            self.invalidate(self.retry_hint(),error=True)
        elif configured or not was_ready:
            self.invalidate("设备参数已读回")
            if not self.maintenance:
                self.state.setText("配置已确认")
        else:
            self.notify("设备参数已读回")

    def on_open(self,result):
        self.connected=True
        self.maintenance=result["mode"]=="maintenance"
        self.maintenance_stations=result.get("stations",[]) if self.maintenance else []
        self.real=result["mode"]=="real"
        self.connect_btn.setText("断开主站")
        self.inventory(result)
        self.sii.refresh()
        if self.maintenance:
            self.show_page(6)
            self.state.setText("设备维护")
            self.notify("仅维护 · 未启动周期控制")
        elif self.real:
            self.show_page(2)
            if self.config_ready:self.notify("实机 PRE-OP · 请逐灯确认电流与编号")
        else:
            self.show_page(3)
            self.playback.demo()
            self.notify("Ubuntu 模拟 · 已载入三场演示。可编辑灯号、播放或解析 HDR。")

    def on_close(self,reason):
        was_connected=self.connected
        self.maintenance_stations=[]
        self.connected=self.maintenance=self.real=self.busy=self.arming=False
        self.devices=[]
        self.config_ready=False
        self.refresh_failed=False
        self.version=None
        self.pending_uids.clear()
        self.ticket+=1
        self.last_state={}
        self.invalidate("已断开。重新连接后请重新核对设备。")
        self.state.setText("离线 · 未确认" if reason else "离线")
        self.device_page.update_list()
        self.single.update_list()
        self.diag.grid.setRowCount(0)
        self.sii.refresh()
        self.connect_btn.setEnabled(True)
        self.connect_btn.setText("连接主站")
        for w in [self.backend,self.alias,self.nic]:w.setEnabled(True)
        if reason:
            self.fail(disconnect_reason(getattr(self.link,"mode",None),was_connected,reason))
            self.message.setToolTip(reason)
        if self.quitting:QTimer.singleShot(0,self.close)

    def invalidate(self,text,*,error=False):
        self.ticket+=1
        self.playback.clear()
        self.rgb.invalidate()
        self.show_count()
        if error:self.fail(text)
        else:self.notify(text)

    def on_error(self,text):
        self.arming=False
        self.fail(text)

    def on_state(self,s):
        self.diag.show_snapshot(s)
        self.busy=s["active"]
        self.state.setText(PHASE[s["mode"]] if s["cycles"] or s["active"] or s["error"] else "准备就绪")
        if not self.config_ready and not self.busy:
            self.state.setText("配置待确认")
        if s["error"] and any(s.get(k)!=self.last_state.get(k)
                              for k in ("error","message","station","confirmed","setup_preop")):
            where=f'站 {s["station"]} · ' if s["station"] else ""
            result="已确认禁光" if s["confirmed"] else "关断未确认"
            if s.get("setup_preop"):
                result="未发使能，已核实 PRE-OP"
            self.fail(where+s["message"]+" · "+result)
        if self.busy and s["frame"]<len(self.play_names):
            self.playback.live.setText(f'{PHASE[s["mode"]]}  ·  {self.play_names[s["frame"]]}    目标 {s["target"]}    WKC {s["wkc"]}/{s["expected"]}')
            if (s["mode"]=="playing" and s["first_target"] and s["last_checked"]>=s["first_target"]
                    and s["wkc"]==s["expected"] and not s["error"]
                    and (self.last_state.get("mode")!="playing" or not self.last_state.get("last_checked"))):
                self.notify(f'已收到同步执行反馈 · WKC {s["wkc"]}/{s["expected"]}')
            if len(self.play_names)>1 and len(self.playback.scenes)==len(self.play_names):
                self.playback.list.setCurrentRow(s["frame"])
        elif not self.busy:
            self.playback.live.setText("故障 · "+s["message"] if s["error"] else "已禁光 · PRE-OP")
        self.playback.duration.setEnabled(not self.busy)
        if self.last_state.get("active") and not self.busy and not s["error"]:
            self.notify("输出已禁光 · 主站返回 PRE-OP")
        self.last_state=s

    def set_scenes(self,scenes,source,verified):
        if not self.idle():return False
        group=self.group()
        ids={d["lamp"] for d in group}
        if not group or 0 in ids or any(set(s["duties"])!=ids for s in scenes):
            self.fail("参与灯号与计算结果不一致，请先绑定再重新计算")
            return False
        for f in scenes:
            if any(d["mode"]!=0 or f["ma"][d["lamp"]][:3]!=d["ma"][:3] for d in group):
                self.fail("电流档或 HDR 模式不一致，须重新配置")
                return False
        self.preview_directions=getattr(self.hdr,"directions",None) or self.directions
        self.playback.load(scenes,source,verified)
        data=self.rgb.dataset
        self.playback.provenance=dict(kind="hdr",centers=data["centers"],targets=data["digest"],
                                      calibration=self.rgb.result["digest"],verified=verified,
                                      gain=float(self.rgb.result["gain"]),equal=data["equal"],
                                      compress=self.rgb.request["compress"])
        self.notify("已将验算结果加入播放清单")
        return True

    def arm(self,frames,group,repeat,source,provenance=None):
        if not self.idle():return
        if not group or any(not d["lamp"] or not any(d["ma"]) for d in group):
            return self.fail("参与灯具须绑定有效灯号并提交非零电流档")
        for d in group:
            if d["fault"]:
                return self.fail(f'站 {d["station"]} 故障 {d["fault"]}，请排查后到同步诊断恢复故障，再刷新读数')
        if self.real and not self.confirm(f"{source}\n将使能 {len(group)} 盏实物灯具，确认已核对电流和散热？"):
            return
        self.arming=True
        self.ticket+=1
        ticket=self.ticket
        self.play_names=[x.get("name",source) for x in frames]
        def armed(_):
            self.arming=False
            if ticket==self.ticket:
                self.busy=True
                self.notify("预装完成 · 等待主站确认同步提交")
        def uploaded(result):
            if ticket==self.ticket:
                self.request("play",dict(token=result["token"],repeat=repeat,confirm="ENABLE"),armed)
        payload=dict(version=self.version,active=[d["uid"] for d in group],
                     provenance=provenance or {"kind":"single"},
                     bindings={d["uid"]:[d["lamp"],d["mode"],*d["ma"]] for d in group},
                     frames=[dict(cycles=f["cycles"],duties=f["duties"]) for f in frames])
        self.request("upload",payload,uploaded)

    def control(self,op):
        if self.connected and not self.config_ready:return self.fail(self.retry_hint())
        if not self.busy:return self.fail("请先开始播放")
        self.request(op,{})

    def stop(self):
        self.ticket+=1
        self.arming=False
        if self.connected and not self.maintenance:
            self.request("stop",{})
            self.notify("已请求禁光，等待主站确认")
        else:self.fail("当前无控制会话，不能通过本机确认输出")

    def reset_fault(self):
        if self.idle():
            self.request("reset",{})
            self.notify("请求禁光复位 · 不会自动恢复播放")

    def closeEvent(self,e):
        if self.link.process:
            e.ignore()
            if self.link.writing:
                self.fail("EEPROM 写入期间请保持供电和连接")
                return
            self.quitting=True
            self.ticket+=1
            self.link.close()
            return
        self.hdr.shutdown()
        e.accept()


if __name__=="__main__":
    app=QApplication(sys.argv)
    app.setStyle("Fusion")
    app.setFont(QFont("Microsoft YaHei UI",10))
    app.setStyleSheet(STYLE)
    window=MainWindow()
    window.show()
    sys.exit(app.exec())
