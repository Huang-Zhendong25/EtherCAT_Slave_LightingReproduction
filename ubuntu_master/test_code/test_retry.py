"""Exercise real-mode Session recovery without loading the native library or opening a NIC."""
from copy import deepcopy
import json
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "code"))
import session
from native_api import describe_dac


def lamp(station):
    return dict(uid=f"{station:024X}", station=station, lamp=station, display=True,
                led=0, period=5, fan=True, mode=0, ma=[0] * 6, fault=0,
                calibration=1, temp=25.0, counters=[0] * 4,
                dac_version=1, dac_code=0, dac_detail=0, dac_error="")


class FakeBus:
    """Keep SDO staging values separate from the session's confirmed inventory."""

    def __init__(self):
        self.items = [lamp(1), lamp(2)]
        self.n = len(self.items)
        self.status = Mock(return_value=dict(active=False, mode="idle", error=0))
        self.configure = Mock(side_effect=self.write)
        self.play = Mock()
        self.fail_commit = False
        self.fail_read = None

    def read(self, i, refresh=False):
        if refresh and self.fail_read == i:
            self.fail_read = None
            raise RuntimeError("SDO read timeout")
        return deepcopy(self.items[i])

    def write(self, i, d):
        for key in session.FIELDS + ["ma"]:
            self.items[i][key] = deepcopy(d[key])
        if self.fail_commit:
            self.fail_commit = False
            self.items[i].update(fault=7, dac_code=0x01010004, dac_detail=0x0201,
                                 dac_error=describe_dac(0x01010004, 0x0201))
            raise RuntimeError("slave 1: SDO write 0x2005:08")
        self.items[i].update(dac_code=0, dac_detail=0, dac_error="")


class RetryTests(unittest.TestCase):
    def setUp(self):
        state = TemporaryDirectory()
        self.addCleanup(state.cleanup)
        self.bus = FakeBus()
        native = patch.object(session, "Native", return_value=self.bus)
        native.start()
        self.addCleanup(native.stop)
        self.control = session.Session("real", "eth1", Path(state.name))
        self.first = dict(lamp(1), ma=[120, 0, 0, 0, 0, 0])
        self.changed = dict(self.first, ma=[210, 0, 0, 0, 0, 0])
        self.call("configure", self.first)
        self.bus.configure.reset_mock()

    def call(self, op, data=None):
        return self.control.call(op, data or {})

    def upload(self):
        current = self.call("hello")
        d = current["devices"][0]
        plan = dict(version=current["version"], active=[d["uid"]],
                    bindings={d["uid"]: [d["lamp"], d["mode"], *d["ma"]]},
                    provenance={"kind": "single"},
                    frames=[dict(cycles=1, duties={str(d["lamp"]): [1, 0, 0, 0, 0, 0]})])
        return self.call("upload", plan)["token"]

    def assert_token_rejected(self, token):
        with self.assertRaises(ValueError):
            self.call("play", dict(token=token, repeat=False, confirm="ENABLE"))
        self.bus.play.assert_not_called()

    def assert_pending(self):
        inventory = self.call("hello")
        self.assertFalse(inventory["ready"])
        self.assertEqual(inventory["pending"], [self.first["uid"]])
        self.assertEqual(inventory["devices"][0]["ma"], [0] * 6)
        self.bus.play.assert_not_called()

    def retry(self, desired):
        inventory = self.call("configure", desired)
        self.assertTrue(inventory["ready"])
        self.assertEqual(inventory["pending"], [])
        self.assertEqual(inventory["devices"][0]["ma"], desired["ma"])
        return inventory

    def test_failed_commit_requires_same_uid_and_explicit_fault_reset(self):
        token = self.upload()
        self.bus.fail_commit = True
        with self.assertRaisesRegex(RuntimeError, "0x2005:08.*DAC1.*NACK"):
            self.call("configure", self.changed)
        # Staged registers already match. They do not prove the DAC was committed.
        self.assertEqual(self.bus.items[0]["ma"], self.changed["ma"])
        self.assert_pending()
        self.assert_token_rejected(token)
        with self.assertRaises(ValueError):
            self.call("configure", lamp(2))
        with self.assertRaises(ValueError):
            self.call("reset")
        self.bus.configure.assert_called_once()
        self.call("refresh")
        self.assert_pending()
        confirmed = self.retry(self.changed)
        self.assertEqual(confirmed["devices"][0]["fault"], 7)
        self.assertEqual(confirmed["devices"][0]["dac_error"], "")
        self.assert_token_rejected(token)
        with self.assertRaisesRegex(ValueError, "故障 7"):
            self.upload()
        self.call("reset")
        self.bus.play.assert_called_once_with([(1, [0] * 12)], [True, False], False, True)
        self.bus.items[0]["fault"] = 0
        self.call("refresh")
        self.assertNotEqual(self.upload(), token)

    def test_legacy_firmware_keeps_fault_without_guessing_i2c_channel(self):
        self.bus.items[0].update(dac_version=0, fault=7)
        self.bus.configure.side_effect = RuntimeError("slave 1: SDO write 0x2005:08")
        with self.assertRaisesRegex(RuntimeError, "0x2005:08.*DAC") as failure:
            self.call("configure", self.changed)
        self.assertNotIn("NACK", str(failure.exception))
        self.assert_pending()

    def test_failed_refresh_preserves_pending_and_blocks_writes_until_retry(self):
        self.bus.fail_commit = True
        with self.assertRaises(RuntimeError):
            self.call("configure", self.changed)
        self.bus.fail_read = 1
        with self.assertRaises(RuntimeError):
            self.call("refresh")
        self.assert_pending()
        with self.assertRaises(ValueError):
            self.call("configure", self.changed)
        self.bus.configure.assert_called_once()
        self.call("refresh")
        self.assert_pending()
        self.retry(self.changed)

    def test_lost_readback_after_write_is_not_a_commit_confirmation(self):
        self.bus.fail_read = 0
        with self.assertRaises(RuntimeError):
            self.call("configure", self.changed)
        self.assert_pending()
        self.call("refresh")
        self.assert_pending()
        self.retry(self.changed)
        self.assertEqual(self.bus.configure.call_count, 2)

    def test_dac_status_words_show_device_stage_and_cause(self):
        self.assertEqual(describe_dac(0, 0), "")
        for code, detail, expected in (
            (0x01010004, 0x0201, ["DAC1", "NACK", "0x0004"]),
            (0x02020020, 0x0200, ["DAC2", "超时", "0x0020"]),
            (0x0103E0E1, 0x0203, ["DAC1", "0xE0", "0xE1"]),
            (0x02048687, 0x0202, ["DAC2", "0x86", "0x87"]),
            (0x0105D1D0, 0x0104, ["DAC1", "0xD1", "0xD0"]),
        ):
            with self.subTest(code=hex(code)):
                msg = describe_dac(code, detail)
                for part in expected:
                    self.assertIn(part, msg)

    def test_transient_refresh_failure_can_be_retried_without_writes(self):
        token = self.upload()
        self.bus.fail_read = 1
        with self.assertRaises(RuntimeError):
            self.call("refresh")
        self.assertFalse(self.call("hello")["ready"])
        self.assert_token_rejected(token)
        inventory = self.call("refresh")
        self.assertTrue(inventory["ready"])
        self.assertEqual(inventory["pending"], [])
        self.assertEqual(inventory["devices"][0]["ma"], self.first["ma"])
        self.bus.configure.assert_not_called()
        self.assert_token_rejected(token)

    def test_invalid_requests_preserve_confirmed_inventory_and_plan(self):
        token = self.upload()
        before = deepcopy(self.call("hello"))
        for invalid in (dict(self.first, ma=[1] * 6), dict(self.first, lamp=2),
                        dict(self.first, uid="missing")):
            with self.subTest(request=invalid), self.assertRaises(ValueError):
                self.call("configure", invalid)
            self.assertEqual(self.call("hello"), before)
        self.bus.configure.assert_not_called()
        self.call("play", dict(token=token, repeat=False, confirm="ENABLE"))
        self.bus.play.assert_called_once()

    def test_replace_failure_retries_binding_without_reconnection(self):
        path = self.control.path
        before = path.read_bytes()
        desired = dict(self.changed, lamp=3)
        with patch.object(session.os, "replace", side_effect=OSError("disk full")):
            with self.assertRaises(OSError):
                self.call("configure", desired)
        self.assertEqual(path.read_bytes(), before)
        self.assert_pending()
        self.retry(desired)
        saved = json.loads(path.read_text())[desired["uid"]]
        self.assertEqual(saved["lamp"], 3)
        self.assertNotIn("ma", saved)


if __name__ == "__main__":
    unittest.main()
