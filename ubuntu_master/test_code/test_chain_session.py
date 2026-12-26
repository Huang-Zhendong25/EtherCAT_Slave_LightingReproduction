"""离线验证定向 SII 维护和双灯零占空比同步任务。只替换 Native，保留真实镜像校验。"""
from copy import deepcopy
from hashlib import sha256
from pathlib import Path
from struct import pack, pack_into
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "code"))
import session
import sii_codec


def original_sii():
    """合成序列号为零、旧映射为 6/2 字节的板级原件，仅保存在内存中。"""
    raw = bytearray(128)
    raw[:8] = bytes.fromhex("05 0E 03 44 0A 00 00 00")
    raw[14] = sii_codec.crc8(raw[:14])
    pack_into("<III", raw, 16, 0x10, 0x26483052, 0x10000)
    pack_into("<5H", raw, 48, 0x1000, 128, 0x1080, 128, 4)
    pack_into("<HH", raw, 124, 15, 1)
    general = bytearray(32)
    general[3], general[5], general[16] = 1, 3, 0x11
    sm = bytes.fromhex("00 10 80 00 26 00 01 01 80 10 80 00 22 00 01 02 "
                       "00 11 06 00 64 00 01 03 00 14 02 00 20 00 01 04")
    for tag, data in ((10, b"\x01\x04Lamp"), (30, general), (40, b"\x01\x02\x03\x00"), (41, sm)):
        raw.extend(pack("<HH", tag, len(data) // 2) + data)
    return bytes(raw).ljust(2048, b"\xff")


def flip(raw, offset):
    return raw[:offset] + bytes([raw[offset] ^ 1]) + raw[offset + 1:]


class OfflineSession(unittest.TestCase):
    def open_session(self, mode, bus):
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        with patch.object(session, "Native", return_value=bus):
            self.call = session.Session(mode, "mock", Path(directory.name)).call


class MaintenanceTests(OfflineSession):
    @classmethod
    def setUpClass(cls):
        cls.old = original_sii()
        esi = sii_codec.parse_esi((session.ROOT / "LustageLight.xml").read_bytes())
        cls.new = sii_codec.build(esi, cls.old).raw

    def setUp(self):
        self.images = [self.new, self.old]  # A 已匹配，B 保留旧映射。两站序列号相同。
        self.writes = []
        self.corrupt_after_write = None
        self.bus = Mock(n=2, sii=Mock(side_effect=self.sii))
        self.open_session("maintenance", self.bus)

    def sii(self, value=None, *, station=1):
        self.assertIn(station, range(1, self.bus.n + 1))
        if value is not None:
            self.writes.append((station, value))
            self.images[station - 1] = value
            i = self.corrupt_after_write
            if i is not None:
                self.images[i] = flip(self.images[i], 200)
        return self.images[station - 1]

    def prepare(self, station=2):
        backup = self.call("sii_read", {"station": station})
        return dict(station=station, chain_sha256=backup["chain_sha256"],
                    backup_sha256=backup["sha256"], hex=self.new.hex(), confirm="WRITE SII")

    def test_inventory_and_ordered_signature(self):
        inventory = self.call("hello", {})
        self.assertEqual(inventory["stations"], [1, 2])
        self.assertEqual(inventory["devices"], [])
        self.bus.read.assert_not_called()
        for n, image in enumerate(self.images, 1):
            self.assertEqual(self.call("sii_read", {"station": n}), dict(
                station=n, count=2, chain_sha256=sha256(self.new + self.old).hexdigest(),
                hex=image.hex(), sha256=sha256(image).hexdigest()))
        self.assertEqual(self.writes, [])

    def test_multistation_requires_explicit_integer_position(self):
        for p in [{}] + [{"station": v} for v in (None, 0, -1, 3, True, "1", 2.0)]:
            with self.subTest(payload=p), self.assertRaisesRegex(ValueError, "物理站号"):
                self.call("sii_read", p)
        self.bus.sii.assert_not_called()

    def test_write_only_b_and_consume_backup(self):
        request = self.prepare()
        self.assertEqual(self.call("sii_write", request), dict(verified=True, station=2))
        self.assertEqual(self.images, [self.new, self.new])
        with self.assertRaisesRegex(ValueError, "读取备份"):
            self.call("sii_write", request)
        self.assertEqual(self.writes, [(2, self.new)])

    def test_legacy_single_station_without_station_or_chain_fields(self):
        self.bus.n = 1
        self.images = [self.old]
        self.assertEqual(self.call("hello", {})["stations"], [1])
        backup = self.call("sii_read", {})
        self.assertEqual(backup["station"], 1)
        response = self.call("sii_write", dict(backup_sha256=backup["sha256"],
                                               hex=self.new.hex(), confirm="WRITE SII"))
        self.assertEqual(response, dict(verified=True, station=1))
        self.assertEqual(self.writes, [(1, self.new)])

    def test_station_change_rejected_even_when_originals_are_identical(self):
        self.images[0] = self.old
        request = self.prepare()
        self.call("sii_read", {"station": 1})
        with self.assertRaisesRegex(ValueError, "物理站"):
            self.call("sii_write", request)
        self.assertEqual(self.writes, [])

    def test_wrong_or_missing_authorization_invalidates_backup(self):
        for field, value in (("station", None), ("station", 1), ("chain_sha256", None),
                             ("chain_sha256", "a" * 64), ("backup_sha256", "b" * 64),
                             ("confirm", "write sii")):
            with self.subTest(field=field, value=value):
                valid = self.prepare()
                bad = dict(valid)
                if value is None:
                    del bad[field]
                else:
                    bad[field] = value
                with self.assertRaises(ValueError):
                    self.call("sii_write", bad)
                with self.assertRaisesRegex(ValueError, "读取备份"):
                    self.call("sii_write", valid)
        self.assertEqual(self.writes, [])

    def test_unchanged_matched_and_tampered_images_never_written(self):
        for n, image in ((1, self.new), (2, self.old), (2, self.new[:-1]),
                         (2, flip(self.new, 8)), (2, flip(self.new, 28)),
                         (2, flip(self.new, 64)), (2, flip(self.new, 200))):
            request = dict(self.prepare(n), hex=image.hex())
            with self.subTest(station=n, size=len(image)), self.assertRaises(ValueError):
                self.call("sii_write", request)
        self.assertEqual(self.writes, [])

    def test_recheck_whole_chain_before_write(self):
        for changed in ([self.old, self.old], [self.new, self.new], [self.old, self.new]):
            self.images = [self.new, self.old]
            request = self.prepare()
            self.images = changed
            with self.assertRaisesRegex(ValueError, "发生变化"):
                self.call("sii_write", request)
        self.assertEqual(self.writes, [])

    def test_readback_checks_both_stations_and_does_not_retry(self):
        for i in (0, 1):
            self.images = [self.new, self.old]
            self.corrupt_after_write = i
            request = self.prepare()
            with self.subTest(corrupt=i), self.assertRaisesRegex(ValueError, "写后整链校验失败"):
                self.call("sii_write", request)
            with self.assertRaisesRegex(ValueError, "读取备份"):
                self.call("sii_write", request)
        self.assertEqual(self.writes, [(2, self.new)] * 2)


class SyncTests(OfflineSession):
    def setUp(self):
        self.bus = Mock(n=2)
        self.bus.read.side_effect = lambda i: dict(
            station=i + 1, uid=f"{i + 1:024X}", lamp=2 - i, mode=0, display=True,
            fan=True, led=0, period=5, fault=0, ma=[100, 100, 100, 0, 0, 0])
        self.bus.status.return_value = dict(active=False, mode="idle", error=0)
        self.open_session("real", self.bus)
        inventory = self.call("hello", {})
        devices = inventory["devices"]
        self.task = dict(version=inventory["version"], active=[d["uid"] for d in devices],
                         bindings={d["uid"]: [d["lamp"], d["mode"], *d["ma"]] for d in devices},
                         provenance={"kind": "sync_test"},
                         frames=[dict(cycles=1250, duties={"1": [0] * 6, "2": [0] * 6})])

    def prepare(self):
        token = self.call("upload", self.task)["token"]
        return dict(token=token, repeat=False, confirm="ENABLE")

    def test_two_lights_zero_duty_once_and_immediate_stop(self):
        self.call("play", self.prepare())
        self.bus.play.assert_called_once_with([(1250, [0] * 12)], [True, True], False)
        self.bus.status.return_value.update(active=True, mode="playing")
        for op in ("run", "hold", "black"):
            with self.subTest(op=op), self.assertRaisesRegex(ValueError, "只允许立即禁光"):
                self.call(op, {})
        self.bus.lib.lm_command.assert_not_called()
        self.call("stop", {})
        self.bus.lib.lm_command.assert_called_once_with(3)

    def test_reject_nonzero_in_either_light_and_invalidate_prior_plan(self):
        for lamp in ("1", "2"):
            valid = self.prepare()
            bad = deepcopy(self.task)
            bad["frames"][0]["duties"][lamp][2] = 1
            with self.subTest(lamp=lamp), self.assertRaisesRegex(ValueError, "全零占空比"):
                self.call("upload", bad)
            with self.assertRaisesRegex(ValueError, "重新预装"):
                self.call("play", valid)
        self.bus.play.assert_not_called()

    def test_reject_wrong_duration_or_multiple_frames(self):
        for cycles in ([1249], [1251], [21600000], [625, 625]):
            bad = deepcopy(self.task)
            bad["frames"] = [dict(bad["frames"][0], cycles=n) for n in cycles]
            with self.subTest(cycles=cycles), self.assertRaisesRegex(ValueError, "1250 周期"):
                self.call("upload", bad)
        self.bus.play.assert_not_called()

    def test_reject_one_light_and_incomplete_frame(self):
        self.task["frames"][0]["duties"].pop("1")
        with self.assertRaisesRegex(ValueError, "完整覆盖"):
            self.call("upload", self.task)
        uid = self.task["active"].pop()
        self.task["bindings"].pop(uid)
        with self.assertRaisesRegex(ValueError, "至少需要两盏灯"):
            self.call("upload", self.task)
        self.bus.play.assert_not_called()

    def test_reject_repeat_or_unconfirmed_play(self):
        request = self.prepare()
        for override in (dict(repeat=True), dict(repeat=1), dict(confirm=""), dict(token="wrong")):
            with self.subTest(override=override), self.assertRaises(ValueError):
                self.call("play", {**request, **override})
        self.bus.play.assert_not_called()


if __name__ == "__main__":
    unittest.main()
