"""从 HDRI_analysis/code 的 image_files、spherical_grid、light_masks、hdr_sampling 选取原始计算核。"""

import os
from typing import Optional
from scipy.spatial import cKDTree
from pathlib import Path

# 初始化OpenCV之前启用EXR编解码。
os.environ.setdefault("OPENCV_IO_ENABLE_OPENEXR", "1")

import cv2
import numpy as np


def read_image(path: Path, flags: int = cv2.IMREAD_UNCHANGED) -> np.ndarray:
    """通过字节缓冲区解码，让Windows下带中文的路径也能读取。"""
    encoded = np.fromfile(path, dtype=np.uint8)
    if not encoded.size:
        raise OSError(f"图像文件为空：{path}")
    try:
        image = cv2.imdecode(encoded, flags)
    except cv2.error as error:
        raise OSError(f"无法解码图像：{path}。请检查OpenCV的格式支持。") from error
    if image is None:
        raise OSError(f"无法解码图像：{path}")
    return image


def tone_map(bgr: np.ndarray) -> np.ndarray:
    """只为PNG预览压缩动态范围并应用显示伽马，输入和输出均为BGR。"""
    positive = np.maximum(bgr, 0)
    compressed = positive / (1 + positive)
    display = np.clip(compressed, 0, 1) ** (1 / 2.2)
    return np.clip(display * 255 + 0.5, 0, 255).astype(np.uint8)


def pixel_directs(cols, rows, width: int, height: int) -> np.ndarray:
    """将像素中心投到单位球面。上边缘为天顶，图像中央的方向朝 +Z。"""
    u = np.asarray((cols + 0.5) / width, dtype=np.float32)
    v = np.asarray((rows + 0.5) / height, dtype=np.float32)
    azimuth = (u - np.float32(0.5)) * np.float32(2 * np.pi)
    polar_angle = v * np.float32(np.pi)
    xz_radius = np.sin(polar_angle)

    shape = np.broadcast_shapes(azimuth.shape, polar_angle.shape)
    directs = np.empty((*shape, 3), dtype=np.float32)
    directs[..., 0] = xz_radius * np.sin(azimuth)
    directs[..., 1] = np.cos(polar_angle)
    directs[..., 2] = xz_radius * np.cos(azimuth)
    return directs


def direct2coord(directs: np.ndarray) -> np.ndarray:
    """把一组光源方向变成经纬图中的归一化坐标 (u, v)。"""
    unit = directs / np.linalg.norm(directs, axis=1, keepdims=True)
    azimuth = np.arctan2(unit[:, 0], unit[:, 2])
    polar_angle = np.arccos(np.clip(unit[:, 1], -1, 1))
    return np.column_stack(((azimuth / (2 * np.pi) + 0.5) % 1, polar_angle / np.pi))


def pixels_assign(directs: np.ndarray, width: int, height: int) -> np.ndarray:
    """求离每个像素方向最近的光源，标签值对应光源中心文件中的行序号。"""
    # 单位球上，弦长随夹角增大而增大。因此可以用三维空间中的最近邻求分区。
    kdtree = cKDTree(directs)
    cols = np.arange(width)[None, :]
    labels = np.empty((height, width), dtype=np.int32)

    # 分批查询像素行，使4K/8K图无需同时持有所有像素的三维向量。
    rows_per_query = max(1, 262_144 // width)
    for first in range(0, height, rows_per_query):
        last = min(first + rows_per_query, height)
        rows = np.arange(first, last)[:, None]
        vecs = pixel_directs(cols, rows, width, height)
        _, idxs = kdtree.query(vecs.reshape(-1, 3))
        labels[first:last] = idxs.reshape(last - first, width)
    return labels


def row_solid_weights(height: int) -> np.ndarray:
    """经纬图每一行像素的相对立体角。加权求均值时可约去公共因子。"""
    polar_angle = (np.arange(height) + 0.5) / height * np.pi
    return np.sin(polar_angle).astype(np.float32)


def read_centers(path: Path) -> tuple[list[str], np.ndarray]:
    """从中心文件读取光源编号和方向，使用文件中的六位小数复现HDR图像分区。"""
    light_ids, light_directs = [], []
    with path.open(encoding="utf-8-sig") as file:
        for line_num, raw in enumerate(file, start=1):
            light_data = raw.split()
            if not light_data or light_data[0].startswith("#"):
                continue
            if len(light_data) < 6 or not light_data[0].isascii() or not light_data[0].isdecimal():
                raise ValueError(f"中心文件第{line_num}行格式错误：{path}")
            try:
                light_directs.append([float(value) for value in light_data[3:6]])
            except ValueError as error:
                raise ValueError(f"中心文件第{line_num}行方向无效：{path}") from error
            light_ids.append(light_data[0])

    light_vecs = np.asarray(light_directs, dtype=np.float32)
    if not light_ids:
        raise ValueError(f"中心文件中没有有效光源编号：{path}")
    if len(set(light_ids)) != len(light_ids):
        raise ValueError(f"中心文件中存在重复光源编号：{path}")
    if not np.isfinite(light_vecs).all() or np.any(np.linalg.norm(light_vecs, axis=1) == 0):
        raise ValueError(f"中心文件含无效方向：{path}")
    return light_ids, light_vecs


def read_hdr(path: Path, size: Optional[tuple[int, int]]) -> np.ndarray:
    """以浮点BGR读取HDR图像，在指定解析分辨率时重采样。"""
    image = read_image(path).astype(np.float32, copy=False)
    if image.ndim != 3 or image.shape[2] not in (3, 4):
        raise ValueError(f"HDR图像须有B、G、R三个颜色通道：{path}")
    if not np.isfinite(image[..., :3]).all():
        raise ValueError(f"HDR图像含非有限像素值：{path}")

    height, width = image.shape[:2]
    if size is None or size == (width, height):
        return image[..., :3]
    target_width, target_height = size
    interpolation = cv2.INTER_CUBIC
    if target_width <= width and target_height <= height:
        interpolation = cv2.INTER_AREA
    return cv2.resize(image, size, interpolation=interpolation)[..., :3]


def aver_regions(image: np.ndarray, labels: np.ndarray, light_num: int,
                 solid_weight: bool) -> tuple[np.ndarray, np.ndarray]:
    """按标签分组计算sum(w × BGR) / sum(w)，同时统计各光源的像素数。"""
    height, width = labels.shape
    group = labels.ravel().astype(np.intp, copy=False)
    pixels = np.bincount(group, minlength=light_num)
    row_weights = row_solid_weights(height) if solid_weight else np.ones(height, np.float32)
    weight_sum = np.bincount(group, weights=np.repeat(row_weights, width), minlength=light_num)
    weight_sum = weight_sum.astype(np.float32)

    channel_sums = []
    for channel in np.moveaxis(image, -1, 0):
        weighted = channel * row_weights[:, None]
        channel_sums.append(np.bincount(group, weights=weighted.ravel(), minlength=light_num))
    weighted_sum = np.column_stack(channel_sums).astype(np.float32)

    # 当解析分辨率过低或光源方向重合时，可能有光源分不到像素。该光源输出0。
    colors = np.zeros_like(weighted_sum)
    np.divide(weighted_sum, weight_sum[:, None], out=colors, where=weight_sum[:, None] > 0)
    return colors, pixels
