"""RGB optical transfer. A measured table uses full-channel XYZ averaged over 4 ms."""
import csv
import json
from dataclasses import dataclass
from pathlib import Path

import numpy as np

from .paths import DEFAULT_CALIB

CHANNELS = "RGB"
STEPS = np.arange(4001)
# The last 32 us are high above width 468, except at full aperture.
WIDTHS = np.diff((STEPS[:, None] * np.arange(9) + 4) // 8, axis=1)
PULSE = np.where(WIDTHS == 0, 4001, np.where(
    (WIDTHS > 468) & (WIDTHS < 500), 32, WIDTHS)).min(axis=1)


@dataclass
class Profile:
    # Axis order: channel (RGB), time (us), XYZ component.
    xyz: np.ndarray
    valid: np.ndarray

    @property
    def matrix(self):
        return self.xyz[:, -1, :].T


def xyz_unit(x, y):
    if not (np.isfinite(x) and np.isfinite(y) and x >= 0 and y > 0 and x + y <= 1):
        raise ValueError("色度坐标须满足 x ≥ 0、y > 0、x + y ≤ 1")
    return np.array([x / y, 1.0, (1.0 - x - y) / y])


def rgb_ma(values):
    if len(values) < 3 or any(float(n) != int(n) or not 100 <= int(n) <= 1400 for n in values[:3]):
        raise ValueError("RGB 混色要求三色均启用，须在设备页预设 100～1400 mA 的已标定整数档")
    return tuple(int(n) for n in values[:3])


class Calibration:
    def __init__(self, path=None, curve=None):
        source = Path(path or DEFAULT_CALIB)
        self.data = json.loads(source.read_text(encoding="utf-8-sig"))
        self.measured = "by_uid" in self.data
        self.override = {}
        if self.measured:
            if curve or self.data.get("window_us") != 4000 or self.data.get("waveform") != "8x500-v1":
                raise ValueError("实测表需匹配 4 ms 与 8x500-v1 波形，不能用单颗流明 CSV 覆盖")
            if not self.data.get("measurement_id"):
                raise ValueError("实测文件缺少 measurement_id")
        elif curve:
            with Path(curve).open(encoding="utf-8-sig", newline="") as f:
                for row in csv.DictReader(f):
                    current = float(row["current_mA"])
                    if current in self.override:
                        raise ValueError(f"通量 CSV 电流档 {current:g} 重复")
                    self.override[current] = [float(row[f"flux_{ch}_lm"]) for ch in "rgb"]
            if not self.override:
                raise ValueError("通量 CSV 为空")

    def _model(self, key, idx, ma):
        led = self.data["leds"][key]
        count = float(led["count"])
        if not np.isfinite(count) or int(count) != count or count <= 0:
            raise ValueError(f"{key} 灯珠数量须为正整数")
        if self.override:
            if ma not in self.override:
                raise ValueError(f"通量 CSV 缺少 {ma} mA 档")
            flux = self.override[ma][idx]
        else:
            step = float(self.data["current_step_mA"])
            if not np.isfinite(step) or step <= 0:
                raise ValueError("JSON 标定的电流步长应为有限正数")
            row = round(ma / step)
            curve = self.data["liu_" + key]
            if row <= 0 or row >= len(curve) or abs(row * step - ma) > 1e-8:
                raise ValueError(f"JSON 缺少 {key} 的 {ma} mA 档")
            flux = float(curve[row])
        if not np.isfinite(flux) or flux <= 0:
            raise ValueError(f"{key} 在 {ma} mA 的满开光通量无效")
        full = flux * count * xyz_unit(float(led["x"]), float(led["y"]))
        return (STEPS[:, None] / 4000) * full, np.ones(4001, dtype=bool)

    def _actual(self, uid, key, ma):
        try:
            item = self.data["by_uid"][uid][key][str(ma)]
        except KeyError as e:
            raise ValueError(f"缺少 {uid} 的 {key} 在 {ma} mA 的实测标定") from e
        samples = np.asarray(item["samples"], dtype=float)
        if (samples.ndim != 2 or samples.shape[1] != 4 or samples.shape[0] < 2 or
                not np.isfinite(samples).all() or (samples < 0).any() or
                not np.equal(samples[:, 0], np.round(samples[:, 0])).all() or
                samples[0].any() or samples[-1, 0] != 4000 or samples[-1, 2] <= 0 or
                (np.diff(samples[:, 0]) <= 0).any() or (np.diff(samples[:, 2]) < 0).any()):
            raise ValueError(f"{uid} 的 {key} 实测曲线应从 [0,0,0,0] 到满开 4000，Y 单调不减")
        minimum = float(item["min_on_us"])
        if not 0 < minimum <= 500:
            raise ValueError("实测最短有效脉宽需在 (0,500] µs")
        xyz = np.stack([np.interp(STEPS, samples[:, 0], col) for col in samples.T[1:]], axis=1)
        valid = (PULSE >= minimum) & ((STEPS == 0) | (xyz[:, 1] > 0))
        return xyz, valid

    def profile(self, uid, ma):
        samples = []
        for idx, value in enumerate(rgb_ma(ma)):
            key = CHANNELS[idx]
            samples.append(self._actual(uid, key, value) if self.measured else self._model(key, idx, value))
        xyz, valid = zip(*samples)
        profile = Profile(np.array(xyz), np.array(valid))
        if not np.isfinite(profile.matrix).all() or np.linalg.cond(profile.matrix) > 1e8:
            raise ValueError("RGB 标定矩阵不满秩或病态，检查光通量和色度坐标")
        return profile
