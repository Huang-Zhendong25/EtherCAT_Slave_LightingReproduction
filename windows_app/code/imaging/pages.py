"""PySide6 HDR and RGB pages, sharing a single staged snapshot and worker."""
import csv
import json
from pathlib import Path

import numpy as np
from PySide6.QtCore import Qt
from PySide6.QtGui import QPixmap
from PySide6.QtWidgets import (QCheckBox, QComboBox, QDoubleSpinBox, QFileDialog, QFormLayout,
                               QFrame, QHBoxLayout, QLabel, QLineEdit, QSizePolicy, QSpinBox,
                               QVBoxLayout, QWidget)

from .paths import DEFAULT_CALIB, DEFAULT_CENTERS, DEFAULT_INPUT
from .widgets import Jobs, Table, button, note, picker

# Keep identical color and fault definitions in the UI and batch computations.
from .mixing import REASONS, RGB_XYZ, calibrator_id, manual_result


def list_hdr(folder):
    return [str(p) for p in sorted(Path(folder).iterdir(), key=lambda p: p.name.lower())
            if p.suffix.lower() in (".hdr", ".exr") and p.is_file()]


def xy_text(xyz):
    total = sum(xyz)
    if total <= 0 or xyz[1] <= 0:
        return "—"
    return f"{xyz[0]/total:.4f}, {xyz[1]/total:.4f}"


def number(value):
    return f"{value:.5g}" if np.isfinite(value) else "—"


class Card(QWidget):
    def __init__(self, host, jobs, kind):
        super().__init__()
        self.host, self.jobs, self.kind = host, jobs, kind
        box = QHBoxLayout(self)
        box.setContentsMargins(0, 0, 0, 0)
        box.setSpacing(16)
        self.controls = QFrame()
        self.controls.setObjectName("panel")
        self.controls.setMinimumWidth(292)
        self.controls.setMaximumWidth(340)
        self.left = QVBoxLayout(self.controls)
        self.left.setContentsMargins(15, 14, 15, 14)
        self.left.setSpacing(8)
        self.content = QVBoxLayout()
        self.content.setContentsMargins(15, 14, 15, 14)
        panel = QFrame()
        panel.setObjectName("panel")
        panel.setLayout(self.content)
        box.addWidget(self.controls, 2)
        box.addWidget(panel, 5)
        self.status = note()
        self.status.setSizePolicy(QSizePolicy.Ignored, QSizePolicy.Preferred)
        self.status.setMaximumHeight(70)
        jobs.progress.connect(self.progress)
        jobs.completed.connect(self.complete)
        jobs.busy.connect(self.busy_changed)

    def message(self, text):
        self.status.setText(text)
        self.status.setToolTip(text)

    def progress(self, kind, text):
        if kind == self.kind:
            self.message(text)

    def actions(self, title, start):
        buttons = QHBoxLayout()
        self.go = button(title, start, True)
        self.cancel = button("取消", self.jobs.stop)
        self.cancel.setEnabled(False)
        buttons.addWidget(self.go, 1)
        buttons.addWidget(self.cancel)
        self.left.addLayout(buttons)
        self.left.addWidget(self.status)

    def busy_changed(self, yes):
        self.go.setEnabled(not yes)
        self.cancel.setEnabled(yes and self.kind == self.jobs.kind)
        for widget in self.fields:
            widget.setEnabled(not yes)

    def complete(self, kind):
        if kind == self.kind:
            try:
                self.load_result()
            except (OSError, ValueError, KeyError, IndexError) as e:
                self.message(f"结果读取失败  {e}")

    def shutdown(self):
        self.jobs.shutdown()


class HdrCard(Card):
    def __init__(self, host, jobs, rgb):
        super().__init__(host, jobs, "sample")
        self.files, self.task, self.dataset = [], None, None
        self.rgb = rgb
        self.files_info = note("选择 2∶1 经纬图，支持 .hdr 和 .exr")
        title = QLabel("光场输入")
        title.setObjectName("h")
        self.left.addWidget(title)
        row = QHBoxLayout()
        self.open = button("添加图像", self.add_hdr)
        self.folder = button("导入文件夹", self.add_folder)
        self.clear = button("清空", self.clear_files)
        for widget in (self.open, self.folder, self.clear):
            row.addWidget(widget)
        self.left.addLayout(row)
        self.task_button = button("打开已有 task.json", self.add_task)
        self.left.addWidget(self.task_button)
        self.left.addWidget(self.files_info)
        self.left.addSpacing(6)
        self.left.addWidget(QLabel("方向表  ·  centers.txt"))
        self.centers = QLineEdit(str(DEFAULT_CENTERS) if DEFAULT_CENTERS.is_file() else "")
        self.centers.setPlaceholderText("选择完整方向表")
        self.centers.textChanged.connect(self.invalidate)
        self.center_field = picker(self.centers, self.pick_centers)
        self.left.addWidget(self.center_field)
        self.size = QComboBox()
        for w in (2048, 1024, 4096, 0):
            self.size.addItem(f"最长边 {w} px" if w else "保留原始分辨率", w)
        self.size.currentIndexChanged.connect(self.invalidate)
        self.left.addWidget(self.size)
        self.weight = QComboBox()
        self.weight.addItems(["立体角加权均值", "等像素均值"])
        self.weight.currentIndexChanged.connect(self.invalidate)
        self.left.addWidget(self.weight)
        self.left.addWidget(note("线性 sRGB / D65 · 其他色域请先转换。\n预览压缩仅供显示。"))
        self.left.addStretch()
        self.actions("解析光场", self.start)
        self.next = button("前往混色与验算  →", lambda: host.show_page(1))
        self.next.setEnabled(False)
        self.left.addWidget(self.next)
        self.fields = [self.open, self.folder, self.clear, self.task_button, self.center_field, self.size, self.weight]
        selector = QHBoxLayout()
        self.frame = QComboBox()
        self.frame.setSizePolicy(QSizePolicy.Ignored, QSizePolicy.Fixed)
        self.frame.currentIndexChanged.connect(self.preview)
        self.overlay = QCheckBox("叠加分区与灯位")
        self.overlay.setChecked(True)
        self.overlay.toggled.connect(self.update_images)
        self.export = button("导出本场 RGB", self.save)
        selector.addWidget(self.frame, 1)
        selector.addWidget(self.overlay)
        selector.addWidget(self.export)
        self.content.addLayout(selector)
        row = QHBoxLayout()
        self.images = []
        self.headings = []
        for title in ("原始全景", "按灯重建"):
            column = QVBoxLayout()
            heading = QLabel(title)
            heading.setSizePolicy(QSizePolicy.Preferred, QSizePolicy.Fixed)
            self.headings.append(heading)
            column.addWidget(heading)
            image = QLabel("等待解析")
            image.setMinimumHeight(128)
            image.setAlignment(Qt.AlignCenter)
            image.setSizePolicy(QSizePolicy.Ignored, QSizePolicy.Ignored)
            self.images.append(image)
            column.addWidget(image, 1)
            row.addLayout(column)
        self.content.addLayout(row, 5)
        self.summary = note("全穹顶方向表用于生成目标。通过混色页选择实际参与的灯具。")
        self.content.addWidget(self.summary)
        self.table = Table(["灯号", "覆盖像素", "线性 R", "线性 G", "线性 B", "x, y", "相对 Y"])
        self.table.horizontalHeader().setMinimumSectionSize(88)
        self.content.addWidget(self.table, 6)
        self.update_files()

    def invalidate(self, *_):
        self.dataset = None
        self.directions = {}
        self.rgb.dataset = None
        self.rgb.invalidate()
        self.frame.clear()
        self.table.content.fill([])
        self.summary.setText("按完整方向表解析，保留非连续灯号。")
        self.message("")
        for image in self.images:
            image.setText("等待解析")
        self.next.setEnabled(False)
        self.export.setEnabled(False)

    def update_files(self):
        self.invalidate()
        if self.task:
            self.files_info.setText("现有分析任务 · 读取已保存的分区颜色")
        elif self.files:
            self.files_info.setText(f"已选 {len(self.files)} 张图像 · 按导入顺序处理")
        else:
            self.files_info.setText("选择 2∶1 经纬图，支持 .hdr 和 .exr")
        self.files_info.setToolTip(self.task or "\n".join(self.files))
        self.center_field.setEnabled(not self.task)
        self.size.setEnabled(not self.task)
        self.weight.setEnabled(not self.task)

    def busy_changed(self, yes):
        super().busy_changed(yes)
        if self.task:
            self.center_field.setEnabled(False)
            self.size.setEnabled(False)
            self.weight.setEnabled(False)

    def add_hdr(self):
        paths, _ = QFileDialog.getOpenFileNames(self, "导入全景图", str(DEFAULT_INPUT),
                                                "HDR 图像 (*.exr *.hdr)")
        if paths:
            self.task = None
            self.files = list(dict.fromkeys(self.files + paths))
            self.update_files()

    def add_folder(self):
        folder = QFileDialog.getExistingDirectory(self, "导入图像文件夹", str(DEFAULT_INPUT))
        if folder:
            self.files, self.task = list_hdr(folder), None
            self.update_files()

    def clear_files(self):
        self.files, self.task = [], None
        self.update_files()

    def add_task(self):
        path, _ = QFileDialog.getOpenFileName(self, "选择分析任务", str(DEFAULT_INPUT.parent / "output"),
                                              "任务文件 (task.json)")
        if path:
            self.task, self.files = path, []
            self.centers.setText(str(Path(path).with_name("centers.txt")))
            self.update_files()
            self.start()

    def pick_centers(self):
        path, _ = QFileDialog.getOpenFileName(self, "选择方向表", self.centers.text(), "方向表 (*.txt *.tsv)")
        if path:
            self.centers.setText(path)

    def start(self):
        self.invalidate()
        if not self.files and not self.task:
            self.message("请选择图像或已有分析任务")
            return
        self.jobs.launch(kind="sample", files=self.files, centers=str(Path(self.centers.text().strip()).absolute()),
                         width=self.size.currentData(), task=self.task, equal=bool(self.weight.currentIndex()))

    def load_result(self):
        root = self.jobs.path
        self.dataset = json.loads((root / "sample.json").read_text(encoding="utf8"))
        if self.task:
            self.weight.blockSignals(True)
            self.weight.setCurrentIndex(int(self.dataset["equal"]))
            self.weight.blockSignals(False)
        self.directions = {k: tuple(uv) for k, uv in zip(self.dataset["lamps"], self.dataset["uv"])}
        with np.load(root / "targets.npz", allow_pickle=False) as data:
            self.rgb_data, self.pixels = data["rgb"], data["pixels"]
        self.frame.addItems(self.dataset["names"])
        self.next.setEnabled(True)
        self.export.setEnabled(True)
        self.rgb.dataset = self.dataset
        self.rgb.invalidate()
        count = len(self.dataset["lamps"])
        weighting = "等像素均值" if self.dataset["equal"] else "立体角加权"
        self.summary.setText(f"{count} 个方向    ·    {self.dataset['missing']} 个方向缺覆盖    ·    {weighting}")
        self.message(f"已完成 {self.frame.count()} 张图像，方向表 {self.dataset['centers'][:10]}")

    def save(self):
        i = self.frame.currentIndex()
        if not self.dataset or i < 0:
            return
        path, _ = QFileDialog.getSaveFileName(self, "保存线性 sRGB", "light_colors.csv", "CSV (*.csv)")
        if not path:
            return
        try:
            with Path(path).open("w", newline="", encoding="utf-8-sig") as stream:
                out = csv.writer(stream)
                out.writerow(("light_id", "R", "G", "B", "pixels"))
                for lamp, color, n in zip(self.dataset["lamps"], self.rgb_data[i], self.pixels[i]):
                    out.writerow([lamp, *color, n])
            self.host.notify("已导出本场每个灯号的线性 RGB 和覆盖像素数")
        except OSError as exc:
            self.message(str(exc))

    def preview(self, index):
        if index < 0 or not self.dataset:
            return
        self.update_images()
        rgb = self.rgb_data[index]
        xyz = rgb @ RGB_XYZ.T
        rows = [[f"{lamp:04d}", str(n), *map(number, color), xy_text(t), number(t[1])]
                for lamp, n, color, t in zip(self.dataset["lamps"], self.pixels[index], rgb, xyz)]
        self.table.content.fill(rows, self.pixels[index] == 0)

    def update_images(self, *_):
        i = self.frame.currentIndex()
        if i < 0 or self.dataset is None:
            return
        has_original = self.dataset["originals"][i]
        self.headings[0].setText("原始全景" if has_original else "任务分区 · 从已存 RGB 重建")
        source = "overlay" if self.overlay.isChecked() else ("original" if has_original else "recon")
        for widget, kind in zip(self.images, (source, "recon")):
            pix = QPixmap(str(self.jobs.path / f"{i}-{kind}.png"))
            widget.setPixmap(pix.scaled(widget.size(), Qt.KeepAspectRatio, Qt.SmoothTransformation))

    def resizeEvent(self, event):
        super().resizeEvent(event)
        self.update_images()

def spin(lo, hi, initial, digits=0, step=1, suffix=""):
    box = QDoubleSpinBox() if digits else QSpinBox()
    if digits:
        box.setDecimals(digits)
    box.setRange(lo, hi)
    box.setValue(initial)
    box.setSingleStep(step)
    box.setSuffix(suffix)
    return box


class MixCard(Card):
    def __init__(self, host, jobs):
        super().__init__(host, jobs, "mix")
        self.dataset = self.result = self.request = None
        self.manual_measured = False
        title = QLabel("中心 RGB 标定")
        title.setObjectName("h")
        self.left.addWidget(title)
        self.calib = QLineEdit(str(DEFAULT_CALIB) if DEFAULT_CALIB.is_file() else "")
        self.calib.setPlaceholderText("标定 JSON")
        self.curve = QLineEdit()
        self.curve.setPlaceholderText("可选 · 单颗通量 CSV")
        self.calib_field = picker(self.calib, lambda: self.choose(self.calib, "json"))
        self.curve_field = picker(self.curve, lambda: self.choose(self.curve, "csv"))
        self.left.addWidget(self.calib_field)
        self.left.addWidget(self.curve_field)
        self.calib.textChanged.connect(self.invalidate)
        self.curve.textChanged.connect(self.invalidate)
        self.binding = note()
        self.left.addWidget(self.binding)
        self.offline = spin(100, 1400, 300, step=10, suffix=" mA")
        self.gain = spin(1, 100, 100, suffix=" %")
        self.duv = spin(.0001, .1, .003, 4, .0005)
        self.dy = spin(.1, 100, 5, 1, .5, " %")
        form = QFormLayout()
        form.setVerticalSpacing(6)
        for title, widget in (("离线单档", self.offline), ("整段曝光", self.gain),
                              ("Δu′v′ 上限", self.duv), ("亮度误差上限", self.dy)):
            form.addRow(title, widget)
            widget.valueChanged.connect(self.invalidate)
        self.left.addLayout(form)
        self.compress = QCheckBox("动态范围压缩  ·  XYZ 同比例变换")
        self.compress.setToolTip("对数压缩全序列亮度范围，提升暗部相对亮度")
        self.compress.toggled.connect(self.invalidate)
        self.left.addWidget(self.compress)
        self.strict = QCheckBox("严格验算  ·  超限禁止交接")
        self.strict.setChecked(True)
        self.strict.toggled.connect(self.update_state)
        self.left.addWidget(self.strict)
        self.confirm = QCheckBox("已核对实测标定、设备与曝光窗")
        self.confirm.setEnabled(False)
        self.confirm.toggled.connect(self.update_state)
        self.left.addWidget(self.confirm)
        self.left.addStretch()
        self.actions("计算并验算", self.start)
        self.fields = [self.calib_field, self.curve_field, self.offline, self.gain,
                       self.duv, self.dy, self.compress, self.strict]
        top = QHBoxLayout()
        self.frame = QComboBox()
        self.frame.setSizePolicy(QSizePolicy.Ignored, QSizePolicy.Fixed)
        self.frame.currentIndexChanged.connect(self.preview)
        self.only_failed = QCheckBox("只看超限")
        self.only_failed.toggled.connect(self.preview)
        self.export = button("导出验算 CSV", self.save)
        self.export.setEnabled(False)
        top.addWidget(self.frame, 1)
        top.addWidget(self.only_failed)
        top.addWidget(self.export)
        self.content.addLayout(top)
        self.summary = note()
        self.content.addWidget(self.summary)
        self.table = Table(["灯号", "目标 lm", "预计 lm", "Δu′v′", "误差 %", "R · µs", "G · µs", "B · µs", "验算"])
        self.content.addWidget(self.table, 1)
        self.detail = note("选中灯号可查看 UID、三色电流、目标与预计色度。")
        self.content.addWidget(self.detail)
        self.table.selectionModel().currentRowChanged.connect(self.selected)
        controls = QHBoxLayout()
        self.info = note("尚无结果")
        self.transfer = button("加入场景播放  →", self.send, True)
        controls.addWidget(self.info, 1)
        controls.addWidget(self.transfer)
        self.content.addLayout(controls)
        self.invalidate()

    def bindings(self):
        keys = ("lamp", "ma", "uid", "mode")
        return [dict((k, list(d[k]) if k == "ma" else d[k]) for k in keys)
                for d in self.host.devices if d.get("active")]

    def refresh(self):
        devices = self.bindings()
        self.offline.setEnabled(not self.jobs.kind and not devices)
        self.binding.setText((f"使用 {len(devices)} 盏活动灯的设备电流档" if devices
                              else "未选择活动灯 · 离线全方向预览") + "    ·    4 ms")
        return devices

    def showEvent(self, event):
        super().showEvent(event)
        devices = self.refresh()
        if self.request and devices != self.request["devices"]:
            self.invalidate()

    def busy_changed(self, yes):
        super().busy_changed(yes)
        self.refresh()

    def invalidate(self, *_):
        if self.jobs.kind == "mix":
            self.jobs.stop()
        self.result = self.request = None
        self.manual_measured = False
        self.frame.clear()
        self.table.content.fill([])
        self.summary.setText("按同一曝光增益计算整段场景。验算窗口为完整 4 ms。")
        self.confirm.setChecked(False)
        self.confirm.setEnabled(False)
        self.export.setEnabled(False)
        self.transfer.setEnabled(False)
        self.detail.setText("选中灯号可查看 UID、三色电流、目标与预计色度。")
        self.info.setText("更改参数或绑定后须重新验算")
        self.refresh()
        self.message(f"已载入 {len(self.dataset['names'])} 张图像" if self.dataset else "请先解析 HDR 图像")

    def choose(self, target, suffix):
        path, _ = QFileDialog.getOpenFileName(self, "选择外部标定", str(DEFAULT_CALIB.parent),
                                              f"标定文件 (*.{suffix})")
        if path:
            target.setText(path)

    def solve_xyy(self, x, y, Y, ma, uid=""):
        self.manual_measured = False
        if not self.calib.text().strip():
            raise ValueError("请先指定标定 JSON")
        duty, self.manual_measured = manual_result(x, y, Y, ma, uid, self.calib.text().strip(),
                                                  self.curve.text().strip(), self.duv.value(), self.dy.value())
        return duty

    def start(self):
        self.invalidate()
        if not self.dataset:
            self.message("请在 HDR 页打开分析任务或解析图像")
            return
        if not self.calib.text().strip():
            self.message("请选择 JSON 标定。单颗通量 CSV 仍须配套 JSON 色度与数量。")
            return
        curve = self.curve.text().strip()
        self.request = dict(kind="mix", calibration=str(Path(self.calib.text().strip()).absolute()),
                            curve=str(Path(curve).absolute()) if curve else "", offline_ma=self.offline.value(),
                            power=self.gain.value() / 100., duv=self.duv.value(), dy=self.dy.value(),
                            devices=self.bindings(), compress=self.compress.isChecked())
        self.jobs.launch(**self.request)

    def load_result(self):
        root = self.jobs.path
        if not self.request or self.request["devices"] != self.bindings():
            self.invalidate()
            self.message("灯具设置已变更，需重新验算")
            return
        self.result = json.loads((root / "result.json").read_text(encoding="utf8"))
        with np.load(root / "results.npz", allow_pickle=False) as arrays:
            self.arrays = {key: arrays[key] for key in arrays.files}
        self.times = (self.arrays["codes"].astype(int) * 4000 + 32767) // 65535
        self.export.setEnabled(True)
        self.confirm.setEnabled(self.result["measured"] and not self.result["failed"])
        source = "实测响应表" if self.result["measured"] else "标称模型预测"
        self.message(f"整段增益 {self.result['gain']:.6g}    ·    {source}")
        self.frame.addItems(self.result["names"])
        self.update_state()

    def update_state(self, *_):
        if not self.result:
            return
        count = self.result["failed"]
        blocked = bool(count and self.strict.isChecked())
        self.transfer.setEnabled(not blocked and not self.result["offline"])
        if self.result["offline"]:
            self.info.setText(f"离线验算 · 超限 {count} 项。连接模拟或实物设备后重新计算。")
        elif blocked:
            self.info.setText(f"全序列 {count} 项未通过，严格模式已阻止交接。")
        elif self.verified():
            self.info.setText("整段通过 · 已人工核对实测标定")
        elif count:
            self.info.setText(f"{count} 项超限 · 仅模拟，失败项按黑场处理")
        else:
            self.info.setText("数值验算通过 · 实测标定未确认，仅模拟")

    def verified(self):
        return bool(self.result and self.result["measured"] and not self.result["offline"] and
                    not self.result["failed"] and self.strict.isChecked() and self.confirm.isChecked())

    def preview(self, *_):
        i = self.frame.currentIndex()
        if i < 0 or not self.result:
            return
        data = self.arrays
        reasons = data["reasons"][i]
        failed = reasons > 1
        indices = np.flatnonzero(failed) if self.only_failed.isChecked() else range(len(reasons))
        self.indices = list(indices)
        rows = [[f"{data['lamps'][k]:04d}", number(data["goals"][i,k,1]),
                 number(data["predicted"][i,k,1]), number(data["delta"][i,k]),
                 number(data["error"][i,k]), *map(str, self.times[i,k]), REASONS[reasons[k]]]
                for k in indices]
        self.table.content.fill(rows, failed[self.indices])
        self.summary.setText(f"本场 {len(reasons)} 盏灯    ·    超限 {failed.sum()}    ·    "
                             f"黑场 {(reasons == 1).sum()}    ·    RGB 数值为整帧导通时间")
        if rows:
            self.table.selectRow(0)
        else:
            self.detail.setText("本场没有超限项")

    def selected(self, current, previous):
        if not self.result or not current.isValid():
            return
        i, j = self.frame.currentIndex(), self.indices[current.row()]
        n = int(self.arrays["lamps"][j])
        current = self.result["currents"][str(n)][:3]
        uid = next((d["uid"] for d in self.request["devices"] if int(d["lamp"]) == n), "离线")
        goal = xy_text(self.arrays["goals"][i, j])
        pred = xy_text(self.arrays["predicted"][i, j])
        self.detail.setText(f"{n:04d}  ·  {uid}  ·  每支路 {current} mA\n"
                            f"目标 xy  {goal}     →     预计 xy  {pred}    ·    "
                            + REASONS[self.arrays["reasons"][i, j]])

    def send(self):
        if not self.result or not self.transfer.isEnabled():
            return
        req, data = self.request, self.arrays
        try:
            if (req["devices"] != self.bindings() or
                    calibrator_id(req["calibration"], req["curve"]) != self.result["digest"]):
                self.invalidate()
                self.message("标定或灯具已变更，须重新验算")
                return
            scenes = []
            ma = {int(k): list(v) for k, v in self.result["currents"].items()}
            for i, name in enumerate(self.result["names"]):
                duties = {int(lamp): (data["codes"][i, j].tolist() + [0, 0, 0]
                                      if data["reasons"][i, j] <= 1 else [0] * 6)
                          for j, lamp in enumerate(data["lamps"])}
                scenes.append(dict(name=name, cycles=250, duties=duties, ma=ma.copy()))
            source = f"HDR {self.dataset['digest'][:10]} · 标定 {self.result['digest'][:10]}"
            if self.host.set_scenes(scenes, source, self.verified()) is not False:
                self.host.show_page(3)
        except (KeyError, ValueError, OSError, RuntimeError) as exc:
            self.message(str(exc))

    def save(self):
        if not self.result:
            return
        path, _ = QFileDialog.getSaveFileName(self, "导出全序列验算报告", "RGB_report.csv", "CSV (*.csv)")
        if not path:
            return
        a = self.arrays
        try:
            with Path(path).open("w", newline="", encoding="utf-8-sig") as stream:
                csvout = csv.writer(stream)
                csvout.writerow("scene light_id uid R_mA G_mA B_mA X Y Z X_est Y_est Z_est duv err_pct "
                                "R_u16 G_u16 B_u16 R_us G_us B_us status gain compress tol_uv tol_pct "
                                "measured verified input_sha256 calib_sha256".split())
                uids = {int(d["lamp"]): d["uid"] for d in self.request["devices"]}
                for i, name in enumerate(self.result["names"]):
                    for j, lamp in enumerate(a["lamps"]):
                        csvout.writerow([name, lamp, uids.get(int(lamp), ""),
                                         *self.result["currents"][str(lamp)][:3], *a["goals"][i,j],
                                         *a["predicted"][i,j], a["delta"][i,j], a["error"][i,j],
                                         *a["codes"][i,j], *self.times[i,j], REASONS[a["reasons"][i,j]],
                                         self.result["gain"], self.request["compress"], self.request["duv"],
                                         self.request["dy"], self.result["measured"], self.verified(),
                                         self.dataset["digest"], self.result["digest"]])
            self.host.notify("已导出全序列验算报告")
        except OSError as exc:
            self.message(str(exc))


def create_pages(host):
    jobs = Jobs(host)
    rgb = MixCard(host, jobs)
    return HdrCard(host, jobs, rgb), rgb
