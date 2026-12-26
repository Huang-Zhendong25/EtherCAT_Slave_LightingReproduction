"""离屏模拟协议响应，不启动 SSH 进程，不连接实机。"""
import json
import os
import sys
import unittest
from pathlib import Path

os.environ["QT_QPA_PLATFORM"]="offscreen"
sys.path.insert(0,str(Path(__file__).resolve().parents[3]/"windows_app"/"code"))
from PySide6.QtCore import QByteArray
from main import QApplication,MainWindow


class Wire:
    def __init__(self):
        self.sent=[]

    def write(self,b):
        self.sent.append(json.loads(b))
        return len(b)

    def readAllStandardOutput(self):
        return QByteArray(self.line)


class Retry(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.app=QApplication.instance() or QApplication([])

    def setUp(self):
        w=self.w=MainWindow()
        w.confirm=lambda text:True
        self.p=w.device_page
        self.wire=w.link.process=Wire()
        w.link.buffer=bytearray()
        w.link.closing=False
        w.link.mode="real"
        self.a,self.b=[dict(uid=f"{i:024X}",lamp=i,station=i,display=True,fan=False,mode=0,
                            led=1,period=500,ma=[100,0,0,0,0,0],fault=0,calibration=1,temp=None)
                       for i in (1,2)]
        # 以下为模拟后端的数据，不让 UI 改到测试数据。
        w.link.accept(json.loads(json.dumps(self.info("v1"))))

    def tearDown(self):
        self.w.link.process=None
        self.w.close()

    def info(self,version,pending=(),ready=True):
        return dict(mode="real",protocol=512,cycle_ns=4000000,devices=[self.a,self.b],
                    ready=ready and not pending,pending=list(pending),version=version)

    def reply(self,op,data,error="",rid=None):
        if rid is None:rid=self.wire.sent[-1]["id"]
        self.assertEqual(self.w.link.pending[rid][0],op)
        r=dict(id=rid,ok=not error)
        if error:r.update(error=error,inventory=data)
        else:r.update(data=data)
        self.wire.line=(json.dumps(r)+"\n").encode()
        self.w.link.read()

    def test_configure_drafts_multiple_pending_and_reset(self):
        w,p=self.w,self.p
        w.playback.load([dict(name="旧配方",duties={1:[1]*6},cycles=250)],"测试",True)
        w.rgb.result={"old":True}
        p.lamp.setValue(3)
        p.display.setChecked(False)
        p.led.setCurrentIndex(2)
        p.period.setValue(800)
        p.mode.setCurrentIndex(1)
        p.fan.setChecked(True)
        p.ma[0].setValue(150)
        p.ma[4].setValue(120)
        p.apply()
        original=self.wire.sent[-1]["data"]
        self.a.update(lamp=3,ma=[0]*6,dac_error="DAC 回读异常",fault=7)
        self.reply("configure",self.info("v2",[self.a["uid"]]),"SDO write 0x2005:08")
        self.assertTrue(w.connected and w.link.ready and not w.config_ready)
        self.assertIn("0x2005:08",w.message.text())
        self.assertIn("DAC 回读异常",p.uid.text())
        self.assertEqual(w.devices[0]["ma"],[0]*6)
        self.assertTrue(w.devices[0]["display"])
        self.assertEqual(p.grid.item(0,2).text(),"0003")
        self.assertEqual(p.grid.item(0,6).text(),"待确认")
        self.assertEqual(original,p.edited(self.a["uid"]))
        self.assertFalse(w.playback.scenes)
        self.assertIsNone(w.rgb.result)
        self.assertIsNone(w.version)
        w.single.pick.setCurrentIndex(1)
        w.single.run()
        w.reset_fault()
        self.assertEqual(len(self.wire.sent),1)
        self.assertIn("重新提交",w.message.text())
        w.stop()
        self.reply("stop",{})
        p.ma[0].setValue(160)
        p.refresh()
        self.reply("refresh",self.info("v3",[self.a["uid"]]))
        self.assertEqual(p.ma[0].value(),160)
        self.assertFalse(w.config_ready)
        p.grid.setCurrentCell(1,2)
        p.ma[0].setValue(130)
        p.apply()
        self.b.update(ma=[0]*6)
        self.reply("configure",self.info("v4",[d["uid"] for d in (self.a,self.b)]),"写入失败")
        p.grid.setCurrentCell(0,2)
        p.apply()
        sent=self.wire.sent[-1]["data"]
        original["ma"][0]=160
        self.assertEqual(sent,original)
        self.a.update(**sent,dac_error="")
        self.reply("configure",self.info("v5",[self.b["uid"]]))
        self.assertFalse(w.config_ready)
        self.assertIn("站 2",w.message.text())
        p.grid.setCurrentCell(1,2)
        self.assertEqual(p.ma[0].value(),130)
        p.apply()
        self.b.update(self.wire.sent[-1]["data"])
        self.reply("configure",self.info("v6"))
        self.assertEqual(w.version,"v6")
        self.assertTrue(w.config_ready)
        self.assertFalse(p.drafts)
        self.assertIn("同步诊断→恢复故障（禁光）",w.message.text())
        w.reset_fault()
        self.reply("reset",{})
        self.assertFalse(any(s["op"] in ("upload","play") for s in self.wire.sent))

    def test_refresh_timeout_without_pending(self):
        w,p=self.w,self.p
        p.ma[0].setValue(150)
        p.refresh()
        rid=self.wire.sent[-1]["id"]
        w.link.last-=3
        w.link.tick()
        self.assertFalse(w.link.closing)
        self.reply("refresh",self.info("v2",ready=False),"读回超时",rid)
        self.assertFalse(w.config_ready)
        self.assertEqual(p.ma[0].value(),150)
        self.assertIn("再次刷新",w.message.text())
        p.refresh()
        self.reply("refresh",self.info("v3"))
        self.assertTrue(w.config_ready)
        self.assertEqual(w.version,"v3")
        self.assertEqual(p.ma[0].value(),100)
        self.assertFalse(p.drafts)

    def test_refresh_timeout_with_pending_and_new_recipe(self):
        w,p=self.w,self.p
        p.ma[0].setValue(170)
        p.apply()
        self.a["ma"]=[0]*6
        pending=[self.a["uid"]]
        self.reply("configure",self.info("v2",pending),"提交失败")
        p.refresh()
        self.reply("refresh",self.info("v3",pending),"读回超时")
        self.assertIn("再次刷新",w.message.text())
        p.refresh()
        self.reply("refresh",self.info("v4",pending))
        self.assertIn("重新提交",w.message.text())
        self.assertEqual(p.ma[0].value(),170)
        p.ma[0].setValue(180)
        p.apply()
        self.a.update(self.wire.sent[-1]["data"])
        self.reply("configure",self.info("v5"))
        self.assertFalse(w.playback.scenes)
        self.assertEqual(w.single.values[0][0].value(),0)
        w.single.values[0][0].setValue(1)
        w.single.run()
        packet=self.wire.sent[-1]
        self.assertEqual(packet["op"],"upload")
        self.assertEqual(packet["data"]["version"],"v5")
        self.assertEqual(packet["data"]["bindings"][self.a["uid"]],[1,0,180,0,0,0,0,0])
        self.assertFalse(any(s["op"]=="play" for s in self.wire.sent))

    def test_idle_is_distinct_from_lost_sync_and_latched_fault(self):
        w=self.w
        self.a["fault"]=7
        w.inventory(self.info("v2"))
        state=dict(active=False,error=0,cycles=0,wkc=0,expected=0,target=0,phase_us=0,
                   misses=0,bad_wkc=0,p99=0,p999=0,max_us=0,fifo=0,pinned=0,locked=0,
                   age=1,tx=[[0,0],[0,0]])
        w.diag.show_snapshot(state)
        self.assertIn("PRE-OP",w.diag.stats.text())
        self.assertEqual(w.diag.grid.item(0,4).text(),"未启动")
        w.single.run()
        self.assertIn("故障 7",w.message.text())
        self.assertFalse(self.wire.sent)
        state.update(cycles=80,tx=[[3,0],[3,0]])
        w.diag.show_snapshot(state)
        self.assertIn("上次",w.diag.stats.text())
        self.assertEqual(w.diag.grid.item(0,4).text(),"未启动")

    def test_timed_single_forces_one_hundred_cycles_and_no_repeat(self):
        w=self.w
        w.single.values[0][0].setValue(1)
        w.single.run(timed=True)
        upload=self.wire.sent[-1]
        self.assertEqual(upload["op"],"upload")
        self.assertEqual(upload["data"]["frames"],[dict(cycles=100,duties={"1":[655,0,0,0,0,0]})])
        self.reply("upload",dict(token="finite"))
        playback=self.wire.sent[-1]
        self.assertEqual(playback["op"],"play")
        self.assertEqual(playback["data"],dict(token="finite",repeat=False,confirm="ENABLE"))


if __name__=="__main__":
    unittest.main()
