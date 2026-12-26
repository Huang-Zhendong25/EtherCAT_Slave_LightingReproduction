"""同步诊断按钮的离屏回归。用内存收发器模拟主站，绝不启动 SSH。"""
import json
import os
import sys
import unittest
from pathlib import Path
from unittest.mock import Mock

os.environ["QT_QPA_PLATFORM"]="offscreen"
sys.path.insert(0,str(Path(__file__).resolve().parents[3]/"windows_app"/"code"))
from PySide6.QtCore import QByteArray,Qt
from main import QApplication,MainWindow


class Wire:
    def __init__(self):
        self.sent=[]

    def write(self,packet):
        self.sent.append(json.loads(packet))
        return len(packet)

    def readAllStandardOutput(self):
        return QByteArray(self.response)


class SyncUI(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.app=QApplication.instance() or QApplication([])

    def setUp(self):
        w=self.w=MainWindow()
        w.confirm=Mock(return_value=True)
        self.wire=w.link.process=Wire()
        w.link.buffer=bytearray()
        w.link.closing=False
        w.link.mode="real"
        devices=[dict(uid=f"{i:024X}",lamp=lamp,station=i,display=True,fan=False,mode=0,
                      led=1,period=500,ma=[100,0,0,0,0,0],fault=0,calibration=1,temp=None)
                 for i,lamp in enumerate((481,482,480),1)]
        w.link.accept(dict(mode="real",protocol=512,cycle_ns=4000000,devices=devices,
                           ready=True,pending=[],version="v1"))

    def tearDown(self):
        self.w.link.process=None
        self.w.close()

    def reply(self,data):
        packet=dict(id=self.wire.sent[-1]["id"],ok=True,data=data)
        self.wire.response=(json.dumps(packet)+"\n").encode()
        self.w.link.read()

    def test_two_selected_stations_ignore_existing_scene_and_repeat(self):
        w=self.w
        w.device_page.grid.item(1,0).setCheckState(Qt.Unchecked)
        w.playback.load([dict(name="原有场景",duties={481:[123]*6,480:[321]*6},cycles=20)],"测试",True)
        w.playback.loop.setChecked(True)
        w.diag.sync_button.click()
        w.confirm.assert_called_once()
        self.assertIn("零占空比",w.confirm.call_args.args[0])
        upload,=self.wire.sent
        self.assertEqual(upload["op"],"upload")
        a,_,b=w.devices
        self.assertEqual(upload["data"],dict(version="v1",active=[a["uid"],b["uid"]],
            bindings={a["uid"]:[481,0,100,0,0,0,0,0],b["uid"]:[480,0,100,0,0,0,0,0]},
            provenance={"kind":"sync_test"},frames=[dict(cycles=1250,duties={"480":[0]*6,"481":[0]*6})]))
        w.diag.sync_button.click()
        self.assertEqual(len(self.wire.sent),1)
        self.reply({"token":"zero"})
        self.assertEqual([r["op"] for r in self.wire.sent],["upload","play"])
        self.assertEqual(self.wire.sent[1]["data"],dict(token="zero",repeat=False,confirm="ENABLE"))
        self.reply({})
        self.assertTrue(w.busy)
        self.assertTrue(w.playback.loop.isChecked())
        self.assertEqual(w.playback.scenes[0]["duties"][481],[123]*6)

    def test_three_stations(self):
        self.w.diag.sync_button.click()
        frame,=self.wire.sent[0]["data"]["frames"]
        self.assertEqual(frame,dict(cycles=1250,duties={str(i):[0]*6 for i in (480,481,482)}))

    def test_two_station_feedback_then_idle(self):
        w=self.w
        w.inventory(dict(devices=w.devices[:2],ready=True,pending=[],version="v2"))
        w.diag.sync_button.click()
        self.reply({"token":"zero"})
        self.reply({})
        state=dict(active=True,mode="playing",frame=0,error=0,cycles=60,wkc=6,expected=6,target=61,
                   first_target=10,last_checked=60,phase_us=20,misses=0,bad_wkc=0,p99=10,p999=10,
                   max_us=12,fifo=1,pinned=1,locked=1,age=0,tx=[[15,60],[15,60]])
        w.on_state(state)
        self.assertIn("6 / 6",w.diag.stats.text())
        for i in (0,1):
            self.assertEqual(w.diag.grid.item(i,4).text(),"是")
            self.assertEqual(w.diag.grid.item(i,6).text(),"60")
        self.assertEqual(w.diag.records[-1]["target"],61)
        w.on_state(dict(state,active=False,mode="idle",cycles=1261,tx=[[3,0],[3,0]]))
        self.assertFalse(w.busy)
        self.assertIn("PRE-OP",w.diag.stats.text())
        self.assertEqual(w.diag.grid.item(1,4).text(),"未启动")

    def test_refuse_single_station_and_empty_group(self):
        for i in (0,1,2):
            self.w.device_page.grid.item(i,0).setCheckState(Qt.Unchecked)
            if i:
                self.w.diag.sync_button.click()
                self.assertIn("至少两盏",self.w.message.text())
        self.w.confirm.assert_not_called()
        self.assertFalse(self.wire.sent)

    def test_refuse_invalid_station(self):
        w=self.w
        for field,value in (("lamp",0),("lamp",9999),("lamp",481),("uid",w.devices[0]["uid"]),
                            ("ma",[0]*6),("fault",7)):
            with self.subTest(field=field,value=value):
                old=w.devices[1][field]
                w.devices[1][field]=value
                w.diag.sync_button.click()
                w.devices[1][field]=old
                w.confirm.assert_not_called()
                self.assertFalse(self.wire.sent)

    def test_refuse_pending_maintenance_and_busy(self):
        w=self.w
        for field,value in (("config_ready",False),("maintenance",True),("busy",True),("connected",False)):
            with self.subTest(field=field):
                old=getattr(w,field)
                setattr(w,field,value)
                w.diag.sync_button.click()
                setattr(w,field,old)
                w.confirm.assert_not_called()
                self.assertFalse(self.wire.sent)

    def test_cancel_before_upload(self):
        self.w.confirm.return_value=False
        self.w.diag.sync_button.click()
        self.w.confirm.assert_called_once()
        self.assertFalse(self.wire.sent)


if __name__=="__main__":
    unittest.main()
