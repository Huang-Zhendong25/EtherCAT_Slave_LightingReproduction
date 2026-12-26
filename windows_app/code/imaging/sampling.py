"""Load direction-indexed captures, retaining sparse lamp IDs in all products."""
import csv
import hashlib
import json
from pathlib import Path

import numpy as np



def lamp_number(value):
    text = str(value).strip()
    if not text.isascii() or not text.isdecimal() or not 1 <= int(text) <= 776:
        raise ValueError(f"灯号 {text!r} 超出 1～776 或不是整数")
    return int(text)


def read_targets(path):
    rows = {}
    with path.open(encoding="utf-8-sig", newline="") as f:
        for item in csv.DictReader(f):
            lamp = lamp_number(item["light_id"])
            if lamp in rows:
                raise ValueError(f"{path.name} 灯号 {lamp} 重复")
            pixels = item.get("pixels")
            if not pixels or int(pixels) < 0:
                raise ValueError(f"{path.name} 缺少有效 pixels 列，需重新解析掩膜")
            rows[lamp] = ([float(item[ch]) for ch in "RGB"], int(pixels))
    return rows


def save_preview(path, bgr):
    from .sphere import cv2

    ok, data = cv2.imencode(".png", bgr)
    if not ok:
        raise OSError("无法写入预览图")
    data.tofile(path)


def task_manifest(task):
    path = Path(task)
    config = json.loads(path.read_text(encoding="utf-8-sig"))
    if config.get("format") not in (1, 2):
        raise ValueError("请选取原 HDR 工作台的 task.json，支持格式 1 或 2")
    items = []
    for spec in config["images"]:
        folder = (path.parent / spec["directory"]).resolve()
        if path.parent.resolve() not in folder.parents:
            raise ValueError("任务中含越界图像目录")
        items.append(folder / "light_colors.csv")
    if not items or len(set(items)) != len(items):
        raise ValueError("任务图像清单为空或有重复项")
    return path.with_name("centers.txt"), items, config


def sample(request, work, progress=lambda text: None):
    """Write compact per-image samples and previews. Never alter source tasks."""
    from .sphere import (aver_regions, cv2, direct2coord, pixels_assign, read_centers,
                         read_hdr, tone_map)

    task = request.get("task")
    if task:
        centers, files, meta = task_manifest(task)
    else:
        centers = Path(request["centers"])
        files = [Path(name) for name in request["files"]]
        meta = {"equal_weight": bool(request.get("equal",False))}
    if not files:
        raise ValueError("请选择图像或现有任务")
    ids, directions = read_centers(centers)
    lamps = [lamp_number(number) for number in ids]
    if len(set(lamps)) != len(lamps):
        raise ValueError("方向表中有重复灯号，001 和 1 视为同号")
    if len(np.unique(directions, axis=0)) != len(ids):
        raise ValueError("方向表中存在重复方向，请先核对定位文件")
    fingerprint = hashlib.sha256(centers.read_bytes()).hexdigest()
    prev_labels = pixels_assign(directions, 768, 384)
    coordinates = direct2coord(directions)
    uv = (coordinates * (768, 384)).astype(int)
    boundary = ((prev_labels != np.roll(prev_labels, 1, axis=1)) |
                (prev_labels != np.roll(prev_labels, 1, axis=0)))
    width = request.get("width", 2048)
    size = (width, width // 2) if width else None
    labels = None
    arrays, counts, scenes, originals = [], [], [], []
    for idx, file in enumerate(files):
        scene = file.parent.name if task else file.stem
        progress(f"正在解析 {idx + 1} / {len(files)}    {scene}")
        if task:
            values = read_targets(file)
            if set(values) != set(lamps):
                raise ValueError(f"{scene} 灯号与同一任务中的方向表不一致")
            rgb, pixels = zip(*(values[lamp] for lamp in lamps))
            rgb = np.asarray(rgb, dtype=np.float64)
            pixels = np.asarray(pixels, dtype=np.int64)
            original = None
        else:
            if file.suffix.lower() not in (".hdr", ".exr"):
                raise ValueError("只接受 HDR、EXR 文件")
            image = read_hdr(file, None)
            h, w = image.shape[:2]
            if w != h * 2:
                raise ValueError(f"{scene} 为 {w}×{h}，请使用 2∶1 经纬全景图")
            original = tone_map(cv2.resize(image, (768, 384), interpolation=cv2.INTER_AREA))
            if size and w > size[0]:
                image = cv2.resize(image, size, interpolation=cv2.INTER_AREA)
            h, w = image.shape[:2]
            if labels is None or labels.shape != (h, w):
                labels = pixels_assign(directions, w, h)
            bgr, pixels = aver_regions(image, labels, len(ids), not meta["equal_weight"])
            del image
            rgb = bgr[:, ::-1].copy()
        if not np.isfinite(rgb).all():
            raise ValueError(f"{scene} 存在非有限 RGB")
        arrays.append(rgb)
        counts.append(pixels)
        scenes.append(scene)
        originals.append(original is not None)
        recon = tone_map(rgb[prev_labels, ::-1])
        annotated = (original if original is not None else recon).copy()
        annotated[boundary] = (102, 202, 70)
        for x, y in uv:
            cv2.circle(annotated, (x % 768, min(y, 383)), 2, (0, 255, 255), -1)
        if original is not None:
            save_preview(work / f"{idx}-original.png", original)
        save_preview(work / f"{idx}-overlay.png", annotated)
        save_preview(work / f"{idx}-recon.png", recon)
    rgb = np.stack(arrays)
    pixels = np.stack(counts)
    # Always bind the axis of the arrays to the explicit lamp numbers.
    digest = hashlib.sha256()
    for raw in (fingerprint.encode(), rgb.tobytes(), pixels.tobytes()):
        digest.update(raw)
    np.savez(work / "targets.npz", lamps=lamps, rgb=rgb, pixels=pixels)
    out = dict(names=scenes, missing=int(np.count_nonzero((pixels == 0).any(axis=0))),
               lamps=lamps, originals=originals, equal=bool(meta.get("equal_weight", False)),
               uv=coordinates.tolist(),
               centers=fingerprint, digest=digest.hexdigest(), source=str(task or centers))
    (work / "sample.json").write_text(json.dumps(out, ensure_ascii=False), encoding="utf8")
    return out
