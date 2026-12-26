"""Exercise sparse direction binding, shared exposure, colors and measured transfer."""
from pathlib import Path
import json
import sys
from tempfile import TemporaryDirectory

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2] / "windows_app/code"))
from imaging.sampling import sample, lamp_number
from imaging.calibration import Calibration, PULSE, WIDTHS
from imaging.paths import DEFAULT_CALIB
from imaging.sphere import cv2
from imaging.mixing import compile_program, project, solve_xyy, uv


def rejected(f, text):
    try:
        f()
    except ValueError as e:
        assert text in str(e), str(e)
        return
    raise AssertionError("Should have been rejected")


assert (WIDTHS.sum(axis=1) == np.arange(4001)).all()
assert PULSE[4000] == 500 and PULSE[1] == 1
ma = [300, 300, 300, 0, 0, 0]
profile = Calibration(DEFAULT_CALIB).profile("", ma)
full = profile.matrix
assert solve_xyy(0., 0., 0., ma) == [0] * 6
rejected(lambda: solve_xyy(.3127, .329, 1e10, ma), "满开")
rejected(lambda: solve_xyy(.92, .01, 1., ma), "色域")
all_times = np.arange(4001)
codes, calc, delta, error, reason = project(np.outer(all_times/4000, full.sum(axis=1)), profile)
assert not (reason > 1).any()
assert np.array_equal((codes[:,0].astype(int)*4000+32767)//65535, all_times)
assert np.nanmax(delta) < 1e-10 and np.nanmax(error) < 1e-8
print("PASS 4001 durations, full-scale U16, measured color/black limits")

with TemporaryDirectory() as dirname:
    root = Path(dirname)
    source = root / "centers.txt"
    source.write_text("001 0 0 1 0 0\n1 0 0 -1 0 0\n")
    files = []
    for name, intensity in [("first", 1.), ("second", .5)]:
        path = root / (name + ".exr")
        values = np.ones((64,128,3), dtype=np.float32) * intensity
        ok, out = cv2.imencode(".exr", values)
        assert ok
        out.tofile(path)
        files.append(path)
    args = dict(files=files, centers=source)
    rejected(lambda: sample(args, root), "重复")
    source.write_text("776 0 0 1 0 0\n0480 0 0 -1 0 0\n")
    report = sample(args, root)
    assert report["lamps"] == [776,480] and report["missing"] == 0
    request = dict(devices=[dict(uid="D1",lamp=480,ma=ma,mode=0)], calibration=str(DEFAULT_CALIB),
                   power=.8,duv=.003,dy=5.)
    out = compile_program(request, root)
    assert not out["measured"] and out["failed"] == 0
    with np.load(root/"results.npz") as a:
        assert np.allclose(a["goals"][0], a["goals"][1] * 2.)
        assert a["lamps"].tolist() == [480]
        uncompressed = a["goals"].copy()
    request["compress"] = True
    compile_program(request, root)
    with np.load(root/"results.npz") as a:
        assert a["goals"][1,0,1] > uncompressed[1,0,1]
        assert np.allclose(uv(a["goals"]), uv(uncompressed))
    print("PASS EXR, sparse IDs, shared gain and optional chromaticity-preserving compression")
    # A synthetic linear fixture only, never use this table for a real light.
    table = {"window_us":4000, "waveform":"8x500-v1", "measurement_id":"synthetic",
             "by_uid":{"D1":{ch:{"300":{"min_on_us":2., "samples":[[0,0,0,0],[4000,*col]]}}
                             for ch,col in zip("RGB",full.T)}}}
    src = root / "table.json"
    src.write_text(json.dumps(table))
    request["calibration"] = str(src)
    out = compile_program(request, root)
    assert out["measured"] and out["failed"] == 0
    rejected(lambda: Calibration(src).profile("unknown",ma), "实测标定")
    results = project([full[:,1] / 4000], Calibration(src).profile("D1",ma))
    assert results[-1][0] > 1
    request["devices"][0]["lamp"] = 479
    rejected(lambda: compile_program(request, root), "完整方向表")
    print("PASS measured-table keying, short pulse suppression, missing lamp")
