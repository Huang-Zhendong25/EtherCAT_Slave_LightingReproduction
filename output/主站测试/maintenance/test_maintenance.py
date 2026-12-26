"""无套接字、无硬件。调用写入按钮时只记录请求，不访问主站。"""
import json
import os
from pathlib import Path
from struct import pack, pack_into, unpack_from
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

os.environ["QT_QPA_PLATFORM"] = "offscreen"
BASE = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(BASE / "windows_app" / "code"))
from maintenance import codec, MaintenancePage
from PySide6.QtWidgets import QApplication, QFileDialog, QInputDialog


def sample():
    """仅内存合成旧格式模板，不创建可供现场使用的镜像文件。"""
    out = bytearray(128)
    out[:8] = bytes.fromhex("05 0E 03 44 0A 00 00 00")
    pack_into("<H", out, 8, 23)
    out[14] = codec.crc8(out[:14])
    pack_into("<IIII", out, 16, 0x10, 0x26483052, 0x10000, 0xABCD1234)
    pack_into("<HHHHH", out, 48, 0x1000, 128, 0x1080, 128, 4)
    pack_into("<HH", out, 124, 15, 1)

    def category(num, data):
        out.extend(pack("<HH", num, len(data)//2) + data)

    category(10, b"\x01\x04Lamp")
    general = bytearray(32)
    general[3] = 1
    general[5] = 3
    general[16] = 0x11
    category(30, general)
    category(40, bytes([1, 2, 3, 0]))
    category(41, bytes.fromhex(
        "00 10 80 00 26 00 01 01 80 10 80 00 22 00 01 02 "
        "00 11 06 00 64 00 01 03 00 14 02 00 20 00 01 04"))
    return bytes(out).ljust(2048, b"\xff")


class CodecTests(unittest.TestCase):
    def setUp(self):
        self.xml = codec.ASSET.read_bytes()
        self.model = codec.parse_esi(self.xml)
        self.raw = sample()

    def test_header_crc(self):
        self.assertEqual(codec.crc8(b"123456789"), 0xfb)
        self.assertEqual(codec.inspect(self.raw).errors, ())
        self.assertEqual(codec.inspect(self.raw).serial, 0xabcd1234)

    def test_esi_matches_firmware_and_bad_inputs(self):
        device = BASE / "code" / "EtherCAT" / "Device" / "LustageLight.xml"
        if device.exists():
            codec.parse_esi(device.read_bytes())
        for key, value in [(b"4000000", b"1000000"), (b"#xFFFFFFFE", b"#x16"),
                           (b"050E03", b"050603"), (b'Fixed="true"', b'Fixed="false"'),
                           (b"DutyR", b"DutyB"), (b"<BitLen>16", b"<BitLen>8"),
                           (b"<Vendor>", b"<Vendor/><Vendor>"), (b"2048", b"4096"),
                           (b"PdoAssign=\"false\"", b"PdoAssign=\"true\"")]:
            self.assertIn(key, self.xml)
            with self.assertRaises(ValueError, msg=repr(key)):
                codec.parse_esi(self.xml.replace(key, value, 1))
        for raw in (b"<!DOCTYPE x><x/>", b"", b"\0", b"<x></z>", b"\xff"):
            with self.assertRaises(ValueError):
                codec.parse_esi(raw)

    def test_candidate_and_rollback_guards(self):
        result = codec.build(self.model, self.raw)
        self.assertEqual(len(result.raw), 2048)
        self.assertEqual(result.raw[:16], self.raw[:16])
        self.assertEqual(result.raw[28:128], self.raw[28:128])
        self.assertEqual(result.identity, (0xfffffffe, 0x4c495447, 0x20000))
        self.assertEqual(codec.build(self.model, result.raw), result)
        self.assertEqual(set(result.categories), {10, 30, 40, 41, 50, 51, 60})
        self.assertEqual(result.categories[41][16:24], bytes.fromhex("00 11 10 00 64 00 01 03"))
        self.assertEqual(result.categories[51][:8], bytes.fromhex("00 16 08 02 00 00 11 00"))
        self.assertEqual(result.categories[50][:8], bytes.fromhex("00 1a 02 03 00 00 11 00"))
        self.assertEqual(unpack_from("<I10xH", result.categories[60]), (4000000, 0x300))
        for key, value in codec.expected_fields().items():
            if key not in ("别名", "序列号"):
                self.assertEqual(value, codec.fields(result)[key])
        for off in (8, 10, 16, 28, 56, 70, 128, 220, 2047):
            bad = bytearray(result.raw)
            bad[off] ^= 1
            with self.assertRaises(ValueError, msg=str(off)):
                codec.verify(self.model, self.raw, bytes(bad))

    def test_reject_templates(self):
        for off in (0, 1, 2, 3, 6, 40, 48, 56, 124, 126, 128, 130, 142, 158,
                    186, 192, 202, 205, 206, 215, 2046):
            bad = bytearray(self.raw)
            bad[off] ^= 2
            bad[14] = codec.crc8(bad[:14])
            with self.assertRaises(ValueError, msg=str(off)):
                codec.build(self.model, bytes(bad))
        for data in (self.raw[:-1], bytes(2048), self.raw[:124], b"\xff"*2048):
            with self.assertRaises(ValueError):
                codec.build(self.model, data)


class FakeHost:
    connected = maintenance = True

    def __init__(self):
        self.calls = []
        self.raw = sample()
        self.bad_hash = self.mismatch = self.pending = False
        self.chain = "a" * 64
        self.pending_write = False

    def notify(self, text):
        self.last = text

    def request(self, operation, payload, callback):
        self.calls.append((operation, payload))
        if operation == "sii_read":
            if self.pending:
                self.stale_callback = callback
                return
            data = self.raw
            if self.mismatch and len(self.calls) % 2 == 0:
                data = bytes(len(data))
            reply = dict(hex=data.hex(), sha256="bad" if self.bad_hash else codec.digest(data))
            if getattr(self, "maintenance_stations", None):
                reply.update(station=payload["station"], count=len(self.maintenance_stations),
                             chain_sha256=self.chain)
            callback(reply)
        elif operation == "sii_write":
            if self.pending_write:
                self.write_callback = callback
                return
            reply = {"verified": True}
            if getattr(self, "maintenance_stations", None):
                reply["station"] = payload["station"]
            callback(reply)
        else:
            raise AssertionError(operation)


class PageTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.app = QApplication.instance() or QApplication([])

    def setUp(self):
        self.tmp = TemporaryDirectory()
        self.path = Path(self.tmp.name) / "saved.bin"
        self.host = FakeHost()
        self.page = MaintenancePage(self.host)
        self.page.refresh()

    def tearDown(self):
        self.tmp.cleanup()
        self.page.close()
        self.page.deleteLater()

    def _ready(self):
        self.page._read()
        self.assertTrue(self.page.online)
        self.page._generate()
        self.assertFalse(self.page.write.isEnabled())
        with patch.object(QFileDialog, "getSaveFileName", return_value=(str(self.path), "")) as save:
            self.page._save_backup()
        self.assertIn(f"station{self.page.read_station}_", save.call_args.args[2])
        self.assertEqual(self.path.read_bytes(), self.host.raw)
        self.assertTrue(self.path.with_suffix(".bin.json").exists())
        self.page.checked.setChecked(True)
        self.assertTrue(self.page.write.isEnabled())

    def test_confirmation_and_single_use_token(self):
        self._ready()
        with patch.object(QInputDialog, "getText", return_value=("write sii", True)):
            self.page._write()
        self.assertEqual(len(self.host.calls), 2)
        with patch.object(QInputDialog, "getText", return_value=("WRITE SII", True)):
            self.page._write()
            self.page._write()
        self.assertEqual([k for k, v in self.host.calls], ["sii_read", "sii_read", "sii_write"])
        payload = self.host.calls[-1][1]
        self.assertEqual(payload["backup_sha256"], codec.digest(self.host.raw))
        self.assertEqual(payload["confirm"], "WRITE SII")
        self.assertEqual(payload["station"], 1)
        self.assertIn("整片回读一致", self.host.last)
        self.assertEqual(bytes.fromhex(payload["hex"]), self.page.target.raw)
        self.assertFalse(self.page.write.isEnabled())

    def test_disk_tamper_blocks_write(self):
        self._ready()
        self.path.write_bytes(b"")
        with patch.object(QInputDialog, "getText", return_value=("WRITE SII", True)):
            self.page._write()
        self.assertEqual(len(self.host.calls), 2)
        self.assertFalse(self.page.write.isEnabled())

    def test_offline_files_and_reconnect(self):
        self._ready()
        self.host.connected = False
        self.page.refresh()
        self.host.connected = True
        self.page.refresh()
        self.assertFalse(self.page.write.isEnabled())
        with patch.object(QFileDialog, "getOpenFileName", return_value=(str(self.path), "")):
            self.page._import_backup()
        self.page._generate()
        self.assertIsNotNone(self.page.target)
        self.assertFalse(self.page.online)
        self.assertFalse(self.page.write.isEnabled())

    def test_stale_replies(self):
        self.host.pending = True
        self.page._read()
        self.host.maintenance = False
        self.page.refresh()
        self.host.maintenance = True
        self.page.refresh()
        self.host.stale_callback(dict(hex=self.host.raw.hex(), sha256=codec.digest(self.host.raw)))
        self.assertFalse(self.page.online)
        self.assertEqual(len(self.host.calls), 1)

    def test_bad_host_messages(self):
        self.host.mismatch = True
        self.page._read()
        self.assertFalse(self.page.online)
        self.host.mismatch = False
        self.host.bad_hash = True
        self.page._read()
        self.assertFalse(self.page.online)
        self.assertIsNone(self.page.source)

    def test_no_change_locked(self):
        self.host.raw = codec.build(self.page.esi, self.host.raw).raw
        self.page._read()
        self.assertIn("无需写入", self.host.last)
        self.page._generate()
        self.assertEqual(self.page.target.raw, self.page.source.raw)
        with patch.object(QFileDialog, "getSaveFileName", return_value=(str(self.path), "")):
            self.page._save_backup()
        self.assertFalse(self.page.checked.isEnabled())
        self.page.checked.setChecked(True)
        self.page._write()
        self.assertEqual(len(self.host.calls), 2)

    def _chain(self, station=2):
        self.host.maintenance_stations = [1, 2]
        self.page.refresh()
        self.assertIsNone(self.page.station.currentData())
        self.assertFalse(self.page.read.isEnabled())
        self.page._read()
        self.assertFalse(self.host.calls)
        self.page.station.setCurrentIndex(self.page.station.findData(station))
        self.assertTrue(self.page.read.isEnabled())

    def test_chain_write_only_selected_station(self):
        self._chain()
        self._ready()
        self.assertEqual(self.host.calls, [("sii_read", {"station": 2})] * 2)
        metadata = json.loads(self.path.with_suffix(".bin.json").read_text("utf-8"))
        self.assertEqual(metadata["station"], 2)
        self.assertEqual(metadata["count"], 2)
        self.assertEqual(metadata["chain_sha256"], self.host.chain)
        with patch.object(QInputDialog, "getText", return_value=("WRITE SII", True)) as dialog:
            self.page._write()
        prompt = dialog.call_args.args[2]
        self.assertIn("共 2 站", prompt)
        self.assertIn("仅写物理站 2", prompt)
        op, payload = self.host.calls[-1]
        self.assertEqual(op, "sii_write")
        self.assertEqual(payload["station"], 2)
        self.assertEqual(payload["chain_sha256"], self.host.chain)
        self.assertIn("物理站 2 整片回读一致", self.host.last)
        self.assertFalse(self.page.write.isEnabled())

    def test_switch_inside_confirmation_aborts_write(self):
        self._chain()
        self._ready()

        def switch(*args):
            self.page.station.setCurrentIndex(self.page.station.findData(1))
            return "WRITE SII", True

        with patch.object(QInputDialog, "getText", side_effect=switch):
            self.page._write()
        self.assertEqual(len(self.host.calls), 2)
        self.assertTrue(self.path.exists())
        self.assertIsNone(self.page.source)
        self.assertIsNone(self.page.saved)
        self.assertIsNone(self.page.target)
        self.assertFalse(self.page.online)
        self.assertFalse(self.page.checked.isChecked())
        self.assertFalse(self.page.write.isEnabled())

    def test_switch_and_back_drops_second_reply(self):
        self._chain()
        self.host.pending = True
        self.page._read()
        raw = self.host.raw
        reply = dict(station=2, count=2, chain_sha256=self.host.chain, hex=raw.hex(),
                     sha256=codec.digest(raw))
        self.host.stale_callback(reply)
        self.assertEqual(len(self.host.calls), 2)
        for station in [1, 2]:
            self.page.station.setCurrentIndex(self.page.station.findData(station))
        self.host.stale_callback(reply)
        self.assertFalse(self.page.online)
        self.assertIsNone(self.page.source)

    def test_chain_reply_validation(self):
        self._chain(1)
        self.host.pending = True
        raw = self.host.raw
        reply = dict(station=1, count=2, chain_sha256=self.host.chain, hex=raw.hex(),
                     sha256=codec.digest(raw))
        for changes in ({"station": 2}, {"station": True}, {"count": 1}, {"chain_sha256": None},
                        {"chain_sha256": "x" * 64}, {"chain_sha256": "b" * 64}):
            with self.subTest(changes=changes):
                self.page._read()
                self.host.stale_callback(reply)
                self.host.stale_callback({**reply, **changes})
                self.assertFalse(self.page.online)
                self.assertIsNone(self.page.source)
        self.page._read()
        self.host.stale_callback(dict(hex=raw.hex(), sha256=codec.digest(raw)))
        self.assertFalse(self.page.online)
        self.assertIn("返回物理站", self.host.last)

    def test_pending_write_blocks_read_and_rejects_wrong_reply(self):
        self._chain()
        self._ready()
        self.host.pending_write = True
        with patch.object(QInputDialog, "getText", return_value=("WRITE SII", True)):
            self.page._write()
        self.assertFalse(self.page.station.isEnabled())
        self.page._read()
        self.assertEqual(len(self.host.calls), 3)
        self.host.write_callback(dict(station=1, verified=True))
        self.assertIn("未确认物理站 2", self.host.last)
        self.assertTrue(self.page.read.isEnabled())
        self.assertFalse(self.page.write.isEnabled())

    def test_write_error_releases_page_but_not_authorization(self):
        self._chain()
        self._ready()
        self.host.pending_write = True
        with patch.object(QInputDialog, "getText", return_value=("WRITE SII", True)):
            self.page._write()
        self.page._write_failed("原始 SII 已变化")
        self.assertFalse(self.page.write.isEnabled())
        self.assertTrue(self.page.read.isEnabled())
        self.host.write_callback(dict(station=2, verified=True))
        self.assertIn("原始 SII 已变化", self.page.status.text())

    def test_chain_list_changes_reset_selection(self):
        self._chain()
        self._ready()
        self.host.maintenance_stations.append(3)
        self.page.refresh()
        self.assertIsNone(self.page.station.currentData())
        self.assertFalse(self.page.online)
        self.assertFalse(self.page.read.isEnabled())
        for invalid in ([2], [1, 1], [True, 2], ["1", "2"]):
            self.host.maintenance_stations = invalid
            self.page.refresh()
            self.assertFalse(self.page.read.isEnabled())
        self.host.maintenance_stations = [1]
        self.page.refresh()
        self.assertEqual(self.page.station.currentData(), 1)
        self.page._read()
        self.assertTrue(self.page.online)


if __name__ == "__main__":
    unittest.main()
