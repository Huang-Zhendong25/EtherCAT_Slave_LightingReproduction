"""Locate examples in the existing workspace. All inputs are user-selectable."""
from pathlib import Path
import os


def source_root():
    override = os.getenv("LUSTAGE_HDR_ROOT")
    if override:
        return Path(override).expanduser()
    for root in Path(__file__).resolve().parents:
        source = root / "HDRI_analysis" / "code"
        if source.is_dir():
            return source
    return Path.cwd()


ROOT = source_root()
DEFAULT_CALIB = ROOT / "RGB_input" / "calib.json"
if not DEFAULT_CALIB.is_file():
    DEFAULT_CALIB = Path(__file__).resolve().parents[1] / "assets" / "calib.json"
DEFAULT_CENTERS = ROOT / "output" / "操作手册示例" / "单图示例" / "centers.txt"
if not DEFAULT_CENTERS.exists():
    DEFAULT_CENTERS = Path(__file__).resolve().parents[1] / "assets" / "directions.tsv"
DEFAULT_INPUT = ROOT / "hdri_input"
