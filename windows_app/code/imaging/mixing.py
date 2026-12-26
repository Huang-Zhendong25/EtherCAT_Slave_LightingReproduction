"""Continuous linear sRGB/D65 model, then evaluate neighboring 4 ms light integrals."""
import hashlib
import json
from itertools import product
from pathlib import Path

import numpy as np

from .calibration import Calibration, rgb_ma, xyz_unit
from .paths import DEFAULT_CALIB
from .sampling import lamp_number

# Same D65 convention as HDRI_analysis/code/RGB_mixing.py.
RGB_XYZ = np.array([[.4124564, .3575761, .1804375], [.2126729, .7151522, .0721750],
                    [.0193339, .1191920, .9503041]])
NEIGHBORS = np.array(list(product(range(-2, 2), repeat=3)))
REASONS = ["通过", "黑场", "目标超出色域", "亮度超满开", "色差超限", "亮度超限", "黑场外无有效脉冲", "方向无覆盖"]


def uv(xyz):
    denom = xyz @ np.array([1., 15., 3.])
    return xyz[..., :2] * [4., 9.] / np.maximum(denom[..., None], 1e-30)


def project(targets, profile, duv=.003, y_error=5.0):
    """Return U16 duty, predicted XYZ, Δu'v', relative luminance error %, reason index."""
    targets = np.asarray(targets, dtype=float)
    if not (0 < duv <= .1 and 0 < y_error <= 100 and np.isfinite(targets).all()):
        raise ValueError("容差或输入 XYZ 无效")
    duty = targets @ np.linalg.inv(profile.matrix).T
    reasons = np.zeros(len(targets), dtype=int)
    black = (targets == 0).all(axis=1)
    reasons[black] = 1
    reasons[(duty > 1 + 1e-8).any(axis=1)] = 3
    invalid = ((duty < -1e-9).any(axis=1) | (~black & (targets[:, 1] <= 0)))
    reasons[invalid] = 2
    duration = np.zeros_like(targets, dtype=int)
    predicted = np.zeros_like(targets)
    delta = np.full(len(targets), np.nan)
    relative = np.full(len(targets), np.nan)
    eligible = np.flatnonzero(reasons == 0)
    levels = [np.flatnonzero(ok) for ok in profile.valid]
    for first in range(0, len(eligible), 512):
        batch = eligible[first:first+512]
        goal = targets[batch]
        goal_y = goal[:, 1, None]
        possible = []
        sums = np.zeros((len(batch), len(NEIGHBORS), 3))
        for ch in range(3):
            # Search neighbors of the inverse light-response curve, including 0/full.
            ys = profile.xyz[ch, levels[ch], 1]
            ideal = duty[batch, ch] * profile.matrix[1, ch]
            right = np.searchsorted(ys, ideal)
            positions = (right[:, None] + NEIGHBORS[:, ch]).clip(0, len(ys) - 1)
            times = levels[ch][positions]
            possible.append(times)
            sums += profile.xyz[ch, times]
        du = np.linalg.norm(uv(sums) - uv(goal)[:, None, :], axis=-1)
        dy = np.abs(sums[:, :, 1] / goal_y - 1.) * 100.
        feasible = (du <= duv) & (dy <= y_error) & (sums[:, :, 1] > 0)
        # Among acceptable combinations prioritize chromaticity. Infeasible rows
        # keep a diagnostic candidate, but can never be qualified for hardware.
        objective = np.where(feasible, du / duv + dy * 1e-8,
                             10 + np.hypot(du / duv, dy / y_error))
        index = np.arange(len(batch)), np.argmin(objective, axis=1)
        duration[batch] = np.stack([a[index] for a in possible], axis=1)
        predicted[batch] = sums[index]
        delta[batch] = du[index]
        relative[batch] = dy[index]
        reasons[batch] = np.select([sums[index][:, 1] <= 0, delta[batch] > duv,
                                    relative[batch] > y_error], [6, 4, 5], default=0)
    delta[predicted[:, 1] <= 0] = np.nan
    u16 = ((duration * 65535 + 2000) // 4000).astype(np.uint16)
    return u16, predicted, delta, relative, reasons


def solve_xyy(x, y, Y, ma, *, uid="", calibration=None, curve=None, duv=.003, y_error=5.0):
    """Manual target. Y is the requested full-channel sum of lumens, not a percentage."""
    return manual_result(x, y, Y, ma, uid, calibration, curve, duv, y_error)[0]


def manual_result(x, y, Y, ma, uid, calibration, curve, duv, y_error):
    if not np.isfinite(Y) or Y < 0:
        raise ValueError("目标光通量必须是非负有限值")
    if Y == 0:
        return [0] * 6, False
    try:
        data = Calibration(calibration, curve)
        model = data.profile(uid, ma)
        codes, _, _, _, reason = project([Y * xyz_unit(x, y)], model, duv, y_error)
    except (OSError, KeyError, IndexError, TypeError) as error:
        raise ValueError(f"标定无法使用，{error}") from error
    if reason[0] > 1:
        raise ValueError(REASONS[reason[0]] + "，请检查目标光通量和 RGB 电流档")
    return codes[0].tolist() + [0, 0, 0], data.measured


def calibrator_id(path, curve):
    digest = hashlib.sha256(Path(path or DEFAULT_CALIB).read_bytes())
    if curve:
        digest.update(Path(curve).read_bytes())
    return digest.hexdigest()


def compile_program(request, work, progress=lambda text: None):
    with np.load(work / "targets.npz", allow_pickle=False) as arrays:
        lamps, rgb, pixels = (arrays[name] for name in ("lamps", "rgb", "pixels"))
    config = json.loads((work / "sample.json").read_text(encoding="utf8"))
    devices = request["devices"]
    locations = {int(n): idx for idx, n in enumerate(lamps)}
    offline = not devices
    if offline:
        ma = [int(request["offline_ma"])] * 3 + [0] * 3
        devices = [dict(uid="", lamp=int(n), ma=ma, mode=0) for n in lamps]
    if len({lamp_number(d["lamp"]) for d in devices}) != len(devices):
        raise ValueError("活动灯号重复")
    if not offline and (any(not d["uid"] for d in devices)
                        or len({d["uid"] for d in devices}) != len(devices)):
        raise ValueError("活动设备 UID 为空或重复")
    calib = request["calibration"]
    curve = request.get("curve")
    stamp = calibrator_id(calib, curve)
    model = Calibration(calib, curve)
    if model.measured and offline:
        raise ValueError("实测表按 UID 绑定，请先选择使用这些标定的灯具")
    power = float(request["power"])
    if not 0 < power <= 1:
        raise ValueError("全局增益比例必须在 0～100% 内，且不为零")
    profiles, grouped = {}, {}
    indices, currents = [], {}
    for j, lamp in enumerate(devices):
        number = lamp_number(lamp["lamp"])
        if number not in locations:
            raise ValueError(f"活动灯 {number} 未出现在完整方向表中")
        if lamp["mode"] != 0 or list(lamp["ma"][3:]) != [0, 0, 0]:
            raise ValueError(f"请在设备页将 {number} 切至 HDR 模式并关闭 W、A、C 的电流")
        ma = rgb_ma(lamp["ma"])
        profile_key = (lamp["uid"] if model.measured else "", ma)
        if profile_key not in profiles:
            profiles[profile_key] = model.profile(*profile_key)
        grouped.setdefault(profile_key, []).append(j)
        indices.append(locations[number])
        currents[number] = list(ma) + [0, 0, 0]

    # Compress each entire XYZ triple, leaving neutral and chromatic ratios intact.
    xyz = rgb.astype(float) @ RGB_XYZ.T
    y = xyz[..., 1]
    peak = float(y.max())
    if request.get("compress") and peak > 0:
        t = np.maximum(y / peak, 0)
        xyz *= (np.log1p(99 * t) / (np.maximum(t, 1e-30) * np.log(100))
                + (t == 0))[..., None]
    # Use all directions across all scenes for the exposure reference, including
    # unmodified lamps. Apply only the selected subset after fixing the gain.
    progress("计算整段曝光上限")
    upper = 0.
    for profile in profiles.values():
        coeff = xyz @ np.linalg.inv(profile.matrix).T
        upper = max(upper, float(coeff.max()))
    gain = power / upper if upper > 0 else 1.
    goals = xyz[:, indices] * gain
    shape = goals.shape[:2]
    codes = np.zeros(goals.shape, dtype=np.uint16)
    predicted = np.zeros_like(goals)
    delta, error = np.empty(shape), np.empty(shape)
    reasons = np.empty(shape, dtype=int)
    for i, (key, cols) in enumerate(grouped.items()):
        progress(f"验算 4 ms 门控    标定 {i+1} / {len(grouped)}")
        projected = project(goals[:, cols].reshape(-1, 3), profiles[key], request["duv"], request["dy"])
        for result, values in zip((codes, predicted, delta, error, reasons), projected):
            result[:, cols] = values.reshape(result[:, cols].shape)
    reasons[pixels[:, indices] <= 0] = 7
    if calibrator_id(calib, curve) != stamp:
        raise ValueError("计算过程中标定文件发生变化，请重新计算")
    ids = lamps[indices]
    np.savez(work / "results.npz", goals=goals, predicted=predicted, codes=codes,
             delta=delta, error=error, reasons=reasons, lamps=ids)
    out = dict(names=config["names"], gain=gain, peak=peak, currents=currents, offline=offline,
               measured=model.measured, failed=int((reasons > 1).sum()), digest=stamp,
               measurement=model.data.get("measurement_id", ""))
    (work / "result.json").write_text(json.dumps(out, ensure_ascii=False), encoding="utf8")
    return out
