"""只在设备已读回后更新灯号和通道配置。组合框中的站序仅用于显示。"""
from PySide6.QtCore import Qt
from PySide6.QtWidgets import (QWidget,QVBoxLayout,QHBoxLayout,QComboBox,QCheckBox,QFormLayout,
                               QGridLayout,QSlider,QStackedWidget,QHeaderView,QAbstractItemView)
from controls import label,button,spin,decimal,row,table,cells,panel,CHANNELS


class Devices(QWidget):
    def __init__(self,host):
        super().__init__()
        self.host=host
        # 未确认的编辑仅供操作者复核，不能写回供预览和播放使用的 host.devices。
        self.drafts={}
        self.edit_uid=None
        self.submitted=None
        body=QHBoxLayout(self)
        left,l=panel()
        right,r=panel()
        right.setMinimumWidth(340)
        body.addWidget(left,2)
        body.addWidget(right,1)
        l.addLayout(row(label("已连接的灯具","h"),None,button("刷新读数",self.refresh)))
        self.grid=table(["参与","站序","灯号","UID 尾号","温度 °C","显示","故障"])
        self.grid.horizontalHeader().setSectionResizeMode(3,QHeaderView.ResizeToContents)
        self.grid.currentCellChanged.connect(self.select)
        self.grid.itemChanged.connect(self.members)
        l.addWidget(self.grid,1)
        self.uid=label("连接主站后选择要设置的光源","micro")
        l.addWidget(self.uid)
        l.addWidget(label("勾选参与 HDR 播放的光源。绑定按 UID 保存，编号决定取用的 HDR 方向。温度在停播后刷新。","micro"))
        self.head=label("灯号与数码管","h")
        r.addWidget(self.head)
        self.lamp=spin(0,776,0)
        self.lamp.setSpecialValueText("未绑定")
        self.display=QCheckBox("数码管亮")
        self.display.setChecked(True)
        self.fan=QCheckBox("风扇开")
        self.led=QComboBox()
        self.led.addItems(["灭","常亮","闪烁"])
        self.period=spin(2,65535,500," ms")
        self.mode=QComboBox()
        self.mode.addItems(["HDR · RGB","六色装调 · RGBWAC"])
        f=QFormLayout()
        f.addRow("光源编号",row(self.lamp,self.display))
        f.addRow("板载状态灯",row(self.led,self.period))
        f.addRow("辅助控制",self.fan)
        f.addRow("输出模式",self.mode)
        r.addLayout(f)
        r.addWidget(label("每支路导通电流  ·  mA","h"))
        ma=QGridLayout()
        self.ma=[]
        for j,ch in enumerate(CHANNELS):
            s=spin(0,1400,0)
            s.setSingleStep(10)
            self.ma.append(s)
            ma.addWidget(label(ch),j//2,2*(j%2))
            ma.addWidget(s,j//2,2*(j%2)+1)
        r.addLayout(ma)
        r.addWidget(label("0 禁用通道。非零值 RGB 至少 100，WAC 至少 110。请按实测安全档填写。解除绑定请将编号与电流均置零。","micro"))
        r.addStretch()
        self.save=button("保存配置并读回",self.apply,True)
        r.addWidget(self.save)
        self.mode.currentIndexChanged.connect(self.channels)
        self.channels()
        self.save.setEnabled(False)

    def channels(self):
        for s in self.ma[3:]:
            s.setEnabled(bool(self.mode.currentIndex()))
            if not s.isEnabled():
                s.setValue(0)

    def edited(self,uid):
        return dict(uid=uid,lamp=self.lamp.value(),ma=[s.value() for s in self.ma],
                    display=self.display.isChecked(),led=self.led.currentIndex(),period=self.period.value(),
                    mode=self.mode.currentIndex(),fan=self.fan.isChecked())

    def keep_edits(self):
        if self.submitted:
            self.drafts[self.submitted["uid"]]=self.submitted
        if self.edit_uid:
            self.drafts[self.edit_uid]=self.edited(self.edit_uid)

    def update_list(self):
        t=self.grid
        index=max(0,t.currentRow())
        if self.host.config_ready or not self.host.connected:
            self.drafts.clear()
        self.submitted=None
        t.blockSignals(True)
        t.setRowCount(len(self.host.devices))
        for i,d in enumerate(self.host.devices):
            if self.edit_uid==d["uid"]:index=i
            pending=d["uid"] in self.host.pending_uids
            cells(t,i,["",i+1,("%04d"%d["lamp"]) if d["lamp"] else "未绑定",d["uid"][-8:],
                       "—" if d["temp"] is None else "%.1f"%d["temp"],"开" if d["display"] else "关",
                       "待确认" if pending else d["fault"]])
            if pending:
                t.item(i,6).setToolTip(f'故障码 {d["fault"]}　'+(d.get("dac_error") or ""))
            t.item(i,0).setFlags(Qt.ItemIsSelectable|Qt.ItemIsEnabled|Qt.ItemIsUserCheckable)
            t.item(i,0).setCheckState(Qt.Checked if d["active"] else Qt.Unchecked)
            t.item(i,3).setToolTip(d["uid"])
        if t.rowCount():
            t.setCurrentCell(min(index,t.rowCount()-1),2)
        t.blockSignals(False)
        self.edit_uid=None
        self.select()
        self.save.setEnabled(bool(t.rowCount()))

    def members(self,item):
        if item.column()!=0:return
        d=self.host.devices[item.row()]
        if self.host.busy or self.host.arming:
            self.grid.blockSignals(True)
            item.setCheckState(Qt.Checked if d["active"] else Qt.Unchecked)
            self.grid.blockSignals(False)
            self.host.notify("请先停止播放再修改参与组")
            return
        d["active"]=item.checkState()==Qt.Checked
        self.host.invalidate("参与组已更新，需重新生成场景")

    def select(self,*unused):
        i=self.grid.currentRow()
        if i<0 or i>=len(self.host.devices):
            self.uid.setText("未选择设备")
            self.head.setText("灯号与数码管")
            self.save.setText("保存配置并读回")
            self.edit_uid=None
            return
        d=self.host.devices[i]
        if self.edit_uid==d["uid"]:return
        if self.edit_uid in self.drafts:
            self.drafts[self.edit_uid]=self.edited(self.edit_uid)
        self.edit_uid=d["uid"]
        pending=self.edit_uid in self.host.pending_uids
        detail=d.get("dac_error")
        self.uid.setText(f'UID　{d["uid"]}　　 电流模型　{d["calibration"]}\n'
                         '上次读回 · 漏期 / 失步 / 非法 / 通信　'+" / ".join(map(str,d.get("counters",[])))
                         +("\n"+detail if detail else ""))
        status="待提交草稿" if self.edit_uid in self.drafts else ("待确认" if pending else "编辑配置")
        self.head.setText(f'站 {i+1}　·　数码管 {d["lamp"]:04d}　·　{status}')
        self.save.setText("重新提交并读回" if pending else "保存配置并读回")
        d=self.drafts.get(self.edit_uid,d)
        self.mode.setCurrentIndex(d["mode"])
        self.lamp.setValue(d["lamp"])
        for obj,key in [(self.display,"display"),(self.fan,"fan")]:
            obj.setChecked(d[key])
        self.led.setCurrentIndex(d["led"])
        self.period.setValue(d["period"])
        for obj,v in zip(self.ma,d["ma"]):obj.setValue(v)
        self.channels()

    def apply(self):
        i=self.grid.currentRow()
        if i<0 or not self.host.idle(configuring=True):return
        d=self.host.devices[i]
        lamp=self.lamp.value()
        if lamp and lamp not in self.host.directions:
            return self.host.fail("该灯号不在当前方向表内")
        if lamp and any(x is not d and x["lamp"]==lamp for x in self.host.devices):
            return self.host.fail("灯号已被另一盏光源占用")
        config=self.edited(d["uid"])
        if self.host.real and not self.host.confirm(f'向站 {i+1} 写入灯号 {lamp:04d}，并设置导通电流 {config["ma"]} mA？请确认负载和散热条件。'):
            return
        def received(result):
            self.drafts.pop(config["uid"],None)
            self.host.inventory(result,configured=True)
            if not self.host.config_ready:return
            actual=next(x for x in self.host.devices if x["uid"]==config["uid"])
            locked=[str(x["station"]) for x in self.host.devices if x["fault"]==7 and any(x["ma"])]
            if locked:
                return self.host.notify("电流档已读回。站 "+"、".join(locked)+" 仍有故障 7，请到同步诊断→恢复故障（禁光），结束后刷新读数")
            if actual["fault"]==7:
                return self.host.notify("已禁用电流档。故障 7 仍锁存，请排查 DAC 后重提有效电流档")
            current="  ".join(f"{k} {v}" for k,v in zip(CHANNELS,actual["ma"]) if v)
            summary=f"已提交 {current} mA" if current else "电流档已禁用"
            self.host.notify(f'站 {actual["station"]} 已读回灯号 {actual["lamp"]:04d} · {summary} · PRE-OP 禁光')
        self.submitted=config
        self.host.request("configure",config,received)

    def refresh(self):
        if self.host.idle(configuring=True):
            self.submitted=None
            if self.edit_uid in self.drafts:
                self.drafts[self.edit_uid]=self.edited(self.edit_uid)
            self.host.request("refresh",{},self.host.inventory)


class Single(QWidget):
    def __init__(self,host):
        super().__init__()
        self.host=host
        body=QHBoxLayout(self)
        left,l=panel()
        right,r=panel()
        body.addWidget(left,2)
        body.addWidget(right,1)
        self.pick=QComboBox()
        self.type=QComboBox()
        self.type.addItems(["六色占空比","目标 xyY → RGB"])
        l.addLayout(row(label("单灯调试","h"),None,self.pick,self.type))
        self.pages=QStackedWidget()
        self.type.currentIndexChanged.connect(self.pages.setCurrentIndex)
        raw=QWidget()
        grid=QGridLayout(raw)
        self.values=[]
        for j,ch in enumerate(CHANNELS):
            grid.addWidget(label(ch,"h"),j,0)
            s=QSlider(Qt.Horizontal)
            s.setRange(0,10000)
            v=decimal(0,100,0,2)
            v.setSuffix(" %")
            v.setSingleStep(0.1)
            s.valueChanged.connect(lambda n,field=v:field.setValue(n/100))
            v.valueChanged.connect(lambda x,b=s:b.setValue(round(x*100)))
            grid.addWidget(s,j,1)
            grid.addWidget(v,j,2)
            self.values.append((v,s))
        self.pages.addWidget(raw)
        xy=QWidget()
        f=QFormLayout(xy)
        self.xy=[decimal(.00001,.99999,.3127,5),decimal(.00001,.99999,.3290,5),decimal(.001,200000,1,3)]
        for k,s in zip(["x","y","Y · 目标光通量 (lm)"],self.xy):f.addRow(k,s)
        f.addRow(label("使用 RGB 混色页的标定和误差容差。先计算预览，应用时再校验一次。","micro"))
        self.pages.addWidget(xy)
        l.addWidget(self.pages,1)
        l.addLayout(row(button("全部归零",self.zero),None,button("计算预览",self.preview)))
        r.addWidget(label("当前光源","h"))
        self.info=label("未连接")
        r.addWidget(self.info)
        r.addWidget(button("设置灯号与电流",self.edit))
        r.addWidget(label("待发送的六色 U16","h"))
        self.out=label("—")
        r.addWidget(self.out)
        r.addStretch()
        r.addWidget(label("仅所选灯参与。试亮由主站在 100 个周期后自动禁光。应用到所选灯会持续输出，需手动点立即禁光。","micro"))
        r.addWidget(button("限时试亮 0.4 秒",lambda:self.run(timed=True)))
        r.addWidget(button("应用到所选灯",self.run,True))
        self.pick.currentIndexChanged.connect(self.selected)
        for w in [v for v,s in self.values]+self.xy:
            w.valueChanged.connect(lambda *_:self.out.setText("待计算"))
        self.type.currentIndexChanged.connect(lambda *_:self.out.setText("待计算"))

    def update_list(self):
        i=self.pick.currentIndex()
        self.pick.blockSignals(True)
        self.pick.clear()
        self.pick.addItems([f'{d["lamp"]:04d}  ·  站 {d["station"]}' for d in self.host.devices])
        if 0<=i<self.pick.count(): self.pick.setCurrentIndex(i)
        self.pick.blockSignals(False)
        self.selected()

    def zero(self):
        for v,s in self.values:v.setValue(0)
        self.type.setCurrentIndex(0)

    def selected(self,*unused):
        self.zero()
        i=self.pick.currentIndex()
        self.out.setText("—")
        if i<0:
            self.info.setText("未连接")
            return
        d=self.host.devices[i]
        self.info.setText(f'UID　{d["uid"]}\n\n导通电流 (mA)\n'+"  ·  ".join(f"{k} {v}" for k,v in zip(CHANNELS,d["ma"])))
        for ma,(v,s) in zip(d["ma"],self.values):
            v.setEnabled(bool(ma))
            s.setEnabled(bool(ma))

    def edit(self):
        self.host.show_page(2)
        if self.pick.currentIndex()>=0:self.host.device_page.grid.setCurrentCell(self.pick.currentIndex(),2)

    def preview(self):
        if self.pick.currentIndex()<0:
            return self.host.fail("请先连接并选择已绑定灯具")
        d=self.host.devices[self.pick.currentIndex()]
        try:
            if self.type.currentIndex():
                result=self.host.rgb.solve_xyy(*(x.value() for x in self.xy),d["ma"],uid=d["uid"])
            else:
                result=[round(v.value()*65535/100) for v,s in self.values]
        except (OSError,ValueError,RuntimeError) as exc:
            return self.host.fail(str(exc))
        self.out.setText("  ·  ".join(map(str,result)))
        return result

    def run(self,*,timed=False):
        if not self.host.idle():return
        duty=self.preview()
        if duty is None:return
        if self.host.real and self.type.currentIndex() and not self.host.rgb.manual_measured:
            return self.host.fail("实机 xyY 模式须选用该灯的实测响应。直接给定占空比可用于标定。")
        d=self.host.devices[self.pick.currentIndex()]
        title="限时试亮 0.4 秒" if timed else "单灯装调 · 持续输出"
        self.host.arm([{"cycles":100 if timed else 250,"duties":{d["lamp"]:duty}}],[d],not timed,
                      f'{title} · 灯号 {d["lamp"]:04d} · 六路 U16 {duty}')
