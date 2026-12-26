"""带方向预览的播放清单，以及采样与故障记录。"""
import csv
import math
from collections import deque
from datetime import datetime
from PySide6.QtCore import Qt,QPointF,QRectF,Signal
from PySide6.QtGui import QColor,QPainter,QPen,QIcon,QPixmap
from PySide6.QtWidgets import (QWidget,QHBoxLayout,QVBoxLayout,QListWidget,QCheckBox,QFileDialog,QComboBox)
from controls import panel,row,label,button,spin,table,cells,CHANNELS


class Field(QWidget):
    picked=Signal(int)
    def __init__(self,host):
        super().__init__()
        self.host=host
        self.setMinimumSize(360,190)
        self.targets={}
        self.selected=0
        self.points={}
        self.setToolTip("方向表等距投影。选中参与灯号查看当前预览值。")

    def paintEvent(self,event):
        p=QPainter(self)
        p.setRenderHint(QPainter.Antialiasing)
        p.setPen(Qt.NoPen)
        p.setBrush(QColor("#10243A"))
        p.drawRoundedRect(self.rect(),9,9)
        w,h=self.width(),self.height()
        cx,cy=w/2,h/2
        rx,ry=w*.43,h*.405
        def point(uv):
            u,v=uv
            r=v/.77
            a=(u-.5)*2*math.pi
            return QPointF(cx+rx*r*math.sin(a),cy-ry*r*math.cos(a))
        p.setPen(QPen(QColor("#29465F"),1))
        p.setBrush(Qt.NoBrush)
        for i in range(1,6):
            p.drawEllipse(QPointF(cx,cy),rx*i/5,ry*i/5)
        p.drawLine(QPointF(cx,cy-ry),QPointF(cx,cy+ry))
        p.drawLine(QPointF(cx-rx,cy),QPointF(cx+rx,cy))
        p.setPen(Qt.NoPen)
        p.setBrush(QColor("#4A6F91"))
        for uv in self.host.preview_directions.values():
            p.drawEllipse(point(uv),2.0,2.0)
        self.points.clear()
        occupied=[]
        for lamp in sorted(self.targets,key=lambda x:x==self.selected,reverse=True):
            if lamp not in self.host.preview_directions: continue
            xy=point(self.host.preview_directions[lamp])
            self.points[lamp]=xy
            rgb=self.targets[lamp][:3]
            color=QColor(*(int(255*(x/65535)**.45) for x in rgb))
            p.setPen(QPen(QColor("#6AF1D4" if self.selected==lamp else "#EDF6FF"),2))
            p.setBrush(color)
            p.drawEllipse(xy,6,6)
            if lamp!=self.selected and len(self.targets)>16:continue
            for dy in [-32,9,-58,34]:
                rect=QRectF(max(3,min(w-52,xy.x()-24)),xy.y()+dy,48,23)
                if rect.y()<0 or rect.bottom()>h or any(t.intersects(rect) for t in occupied):continue
                occupied.append(rect)
                p.setBrush(QColor("#89F1DC" if lamp==self.selected else "#DBE8F3"))
                p.setPen(Qt.NoPen)
                p.drawRoundedRect(rect,4,4)
                p.setPen(QColor("#10243A"))
                p.drawText(rect,Qt.AlignCenter,f"{lamp:04d}")
                break
        p.end()

    def mousePressEvent(self,event):
        if self.points:
            pos=event.position()
            k=min(self.points,key=lambda n:(self.points[n]-pos).manhattanLength())
            if (self.points[k]-pos).manhattanLength()<45:self.picked.emit(k)


class Playback(QWidget):
    def __init__(self,host):
        super().__init__()
        self.host=host
        self.scenes=[]
        self.verified=False
        self.source=""
        body=QHBoxLayout(self)
        left,l=panel()
        right,r=panel()
        body.addWidget(left,3)
        body.addWidget(right,2)
        self.lamps=QComboBox()
        self.lamps.setMinimumWidth(130)
        l.addLayout(row(label("光场预览","h"),None,self.lamps))
        self.map=Field(host)
        self.map.picked.connect(lambda k:self.lamps.setCurrentIndex(self.lamps.findData(k)))
        self.lamps.currentIndexChanged.connect(self.preview)
        l.addWidget(self.map,1)
        self.values=label("选择 HDR 验算结果或载入模拟场景")
        l.addWidget(self.values)
        self.meta=label("灰蓝色点为方向表，标记为目标灯号。预览不代表实测出光。","micro")
        l.addWidget(self.meta)
        r.addLayout(row(label("场景清单","h"),None,button("模拟示例",self.demo)))
        self.list=QListWidget()
        self.list.currentRowChanged.connect(self.preview)
        r.addWidget(self.list,1)
        self.duration=spin(1,21600000,250," 周期")
        self.duration.valueChanged.connect(self.retime)
        self.seconds=label("1.000 s","micro")
        r.addLayout(row(label("驻留"),self.duration,self.seconds))
        self.loop=QCheckBox("循环")
        self.loop.setChecked(True)
        self.only=QCheckBox("仅当前场")
        r.addLayout(row(button("上移",lambda:self.move(-1)),button("下移",lambda:self.move(1)),None,self.loop,self.only))
        self.live=label("尚未播放","micro")
        r.addWidget(self.live)
        r.addLayout(row(button("预装并播放",self.play,True),button("保持",lambda:host.control("hold")),
                        button("继续",lambda:host.control("run")),button("同步黑场",lambda:host.control("black"))))
        r.addWidget(label("保持会持续出光，黑场保持使能。停止请用顶部禁光。","micro"))

    def clear(self):
        self.load([],"",False)
        self.live.setText("尚未播放")

    def load(self,scenes,source,verified):
        self.scenes,self.source,self.verified=scenes,source,verified
        self.provenance={"kind":"demo"}
        self.list.clear()
        self.lamps.clear()
        if scenes:
            for lamp in scenes[0]["duties"]:
                self.lamps.addItem(f"灯号 {lamp:04d}",lamp)
        for i,s in enumerate(scenes):
            values=list(s["duties"].values())
            peak=max([max(v[:3]) for v in values]+[1])
            mean=[sum(v[j] for v in values)/max(len(values),1) for j in range(3)]
            chip=QPixmap(18,18)
            chip.fill(QColor(*(int(236*(v/peak)**.45) for v in mean)))
            self.list.addItem(f'{i+1:02d}　{s["name"]}')
            self.list.item(i).setIcon(QIcon(chip))
        if scenes:self.list.setCurrentRow(0)
        self.meta.setText(source+("  ·  已验算" if verified else "  ·  仅模拟") if scenes else "可从 RGB 混色页导入结果")
        self.preview()

    def demo(self):
        if not self.host.idle():return
        if self.host.real:return self.host.fail("模拟场景仅供模拟主站使用")
        active=self.host.group()
        if not active:return self.host.fail("请在设备页选择参与灯")
        scenes=[]
        for i,(name,length) in enumerate([("晨光 · 暖",500),("天光 · 冷",350),("同步黑场",100)]):
            duties={}
            for d in active:
                values=[[16000,8000,2800],[3800,8500,18000],[0,0,0]][i]
                factor=.45+.55*abs(math.sin(d["lamp"]*1.2+i))
                duties[d["lamp"]]=[int(x*factor) if d["ma"][j] else 0 for j,x in enumerate(values)]+[0]*3
            scenes.append(dict(name=name,cycles=length,duties=duties))
        self.host.preview_directions=self.host.directions
        self.load(scenes,"模拟序列 · 三场",False)

    def move(self,delta):
        i=self.list.currentRow()
        if self.host.busy or not 0<=i+delta<len(self.scenes):return
        self.scenes.insert(i+delta,self.scenes.pop(i))
        self.list.blockSignals(True)
        self.list.insertItem(i+delta,self.list.takeItem(i))
        self.list.blockSignals(False)
        for j in (i,i+delta):
            self.list.item(j).setText(f'{j+1:02d}　{self.scenes[j]["name"]}')
        self.list.setCurrentRow(i+delta)

    def retime(self,n):
        i=self.list.currentRow()
        if 0<=i<len(self.scenes):self.scenes[i]["cycles"]=n
        self.seconds.setText(f"{n*.004:.3f} s")

    def preview(self,*unused):
        i=self.list.currentRow()
        scene=self.scenes[i] if 0<=i<len(self.scenes) else {}
        self.map.targets=scene.get("duties",{})
        lamp=self.lamps.currentData()
        self.map.selected=lamp
        self.map.update()
        self.duration.setValue(scene.get("cycles",250))
        if lamp in self.map.targets:
            duty=self.map.targets[lamp]
            self.values.setText("     ".join(f"{ch}  {100*v/65535:.2f}%" for ch,v in zip(CHANNELS,duty)))
        else:self.values.setText("选择 HDR 验算结果或载入模拟场景")

    def play(self):
        if not self.scenes:return self.host.fail("请先选择场景")
        if self.host.real and not self.verified:
            return self.host.fail("实机 HDR 播放需要严格验算和实测标定确认")
        frames=[self.scenes[self.list.currentRow()]] if self.only.isChecked() else self.scenes
        self.host.arm(frames,self.host.group(),self.loop.isChecked(),self.source,self.provenance)


class Diagnostics(QWidget):
    def __init__(self,host):
        super().__init__()
        self.host=host
        self.records=deque(maxlen=18000)
        shell=QVBoxLayout(self)
        top,l=panel()
        shell.addWidget(top)
        self.sync_button=button("多灯同步验证 · 5 秒",self.sync_test)
        self.sync_button.setToolTip("在「灯具与标定」勾选至少两盏灯并提交电流档。验证期间六路占空比均为零，结束后自动禁光。")
        l.addLayout(row(label("周期与反馈","h"),None,self.sync_button,button("恢复故障",host.reset_fault),button("导出采样 CSV",self.export)))
        self.stats=label("等待主站")
        self.detail=label("—","micro")
        l.addWidget(self.stats)
        l.addWidget(self.detail)
        self.grid=table(["站序","LampID","状态字","Ready","同步","使能","AppliedCycle","故障"])
        shell.addWidget(self.grid,1)
        shell.addWidget(label("统计由主站逐周期累计。CSV 保留最近 18000 条管理采样，每条约 200 ms。提交号应与上一目标比较。光沿误差需外部实测。","micro"))

    def sync_test(self):
        if not self.host.idle():return
        group=self.host.group()
        if len(group)<2:
            return self.host.fail("请在「灯具与标定」勾选至少两盏灯参与同步验证")
        lamps={d["lamp"] for d in group}
        if len({d["uid"] for d in group})!=len(group) or len(lamps)!=len(group) or not lamps.issubset(self.host.directions):
            return self.host.fail("请核对参与灯具的 UID，并为每盏灯绑定互不重复的有效灯号")
        frame=dict(cycles=1250,duties={d["lamp"]:[0]*len(CHANNELS) for d in group})
        self.host.arm([frame],group,repeat=False,source="多灯同步验证 · 六路零占空比 · 5 秒",
                      provenance={"kind":"sync_test"})

    def show_snapshot(self,s):
        def bucket(k):
            return ("≥" if s[k]==2550 else "")+str(s[k])+" µs"
        idle = not s["active"] and not s["error"]
        summary = f'周期数  {s["cycles"]:,}     WKC  {s["wkc"]} / {s["expected"]}     目标  {s["target"]}     ' \
                  f'DC 相位  {s["phase_us"]} µs     漏期  {s["misses"]}     WKC 异常  {s["bad_wkc"]}'
        if idle and not s["cycles"]:
            summary = "PRE-OP · 当前仅配置和读回。启动周期控制后才会显示同步状态。"
        elif idle:
            summary = "PRE-OP · 周期控制已结束，以下为上次统计\n" + summary
        self.stats.setText(summary)
        self.detail.setText(f'唤醒延迟  P99 {bucket("p99")}  /  P99.9 {bucket("p999")}（10 µs 分桶下界）   最大 {s["max_us"]} µs'
                            f'     FIFO {s["fifo"]}    绑核 {s["pinned"]}    锁页 {s["locked"]}    温度采样距今 {s["age"]:.0f} s')
        self.grid.setRowCount(len(self.host.devices))
        for i,(d,(status,applied)) in enumerate(zip(self.host.devices,s["tx"])):
            if idle:
                cells(self.grid,i,[i+1,f'{d["lamp"]:04d}',"—","—","未启动","—","—",d["fault"] or "—"])
                continue
            cells(self.grid,i,[i+1,f'{d["lamp"]:04d}',f"0x{status:04X}",*["是" if status&k else "否" for k in [1,2,4]],
                               applied if status&8 else "—","锁存" if status&32 else d["fault"] or "—"])
        if s["cycles"] and (s["active"] or self.host.busy):
            self.records.append(dict(time=datetime.now().isoformat(timespec="milliseconds"),backend=self.host.link.mode,
                                lamp_ids=" ".join(str(d["lamp"]) for d in self.host.devices),
                                uids=" ".join(d["uid"] for d in self.host.devices),**s))

    def export(self):
        path,_=QFileDialog.getSaveFileName(self,"导出主站管理采样","lustage.csv","CSV (*.csv)")
        if not path:return
        if not self.records:return self.host.fail("尚无运行采样")
        try:
            with open(path,"w",encoding="utf-8-sig",newline="") as stream:
                writer=csv.DictWriter(stream,fieldnames=list(self.records[0]))
                writer.writeheader()
                writer.writerows(self.records)
            self.host.notify("已保存 "+path)
        except OSError as exc:self.host.fail(str(exc))
