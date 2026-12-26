"""Windows 维护界面。host 负责独占主站连接、异步请求和错误提示。"""
from datetime import datetime
import json
from pathlib import Path

from PySide6.QtCore import QSignalBlocker, Qt
from PySide6.QtGui import QColor
from PySide6.QtWidgets import (
    QAbstractItemView, QCheckBox, QComboBox, QFileDialog, QGroupBox, QHeaderView, QHBoxLayout,
    QInputDialog, QLabel, QMessageBox, QPushButton, QTableWidget, QTableWidgetItem,
    QVBoxLayout, QWidget,
)

from . import codec


def _text(text=""):
    label = QLabel(text)
    label.setTextFormat(Qt.PlainText)
    label.setTextInteractionFlags(Qt.TextSelectableByMouse)
    label.setWordWrap(True)
    return label


def _line(layout, *pairs):
    row = QHBoxLayout()
    buttons = []
    for caption, slot in pairs:
        button = QPushButton(caption)
        button.setCursor(Qt.PointingHandCursor)
        button.clicked.connect(slot)
        row.addWidget(button)
        buttons.append(button)
    layout.addLayout(row)
    return buttons


def _save(path, raw):
    # 不覆盖现有备份，包括用户误选的输入文件。
    with path.open("xb") as f:
        f.write(raw)
    codec.require(codec.read_bytes(path) == raw, "磁盘回读比对失败，请更换保存位置。")


def _digest(label, name, raw):
    checksum = codec.digest(raw)
    label.setText(f"{name}  ·  {len(raw)} B\nSHA-256  {checksum[:16]}…")
    label.setToolTip(checksum)


class MaintenancePage(QWidget):
    def __init__(self, host):
        super().__init__()
        self.host = host
        self.esi = None
        self.source = None
        self.target = None
        self.saved = None
        self.online = False
        self.generation = 0
        self.read_time = ""
        self.stations = ()
        self.legacy = False
        self.read_station = None
        self.chain_sha256 = ""
        self.matched = False
        self.writing = False
        self._layout()
        if hasattr(host, "link"):
            host.link.error.connect(self._write_failed)
        try:
            self._load_esi(codec.ASSET)
        except (OSError, ValueError) as exc:
            self.status.setText(f"请导入项目 ESI。{exc}")
        self._paint()

    def _layout(self):
        main = QVBoxLayout(self)
        bar = QHBoxLayout()
        heading = QLabel("ET1100 EEPROM   /   按站维护")
        heading.setObjectName("h")
        bar.addWidget(heading)
        bar.addStretch()
        bar.addWidget(QLabel("目标物理站"))
        self.station = QComboBox()
        self.station.setMinimumWidth(185)
        self.station.setEnabled(False)
        self.station.currentIndexChanged.connect(self._station_changed)
        bar.addWidget(self.station)
        self.connection = _text("离线预览")
        self.connection.setObjectName("state")
        self.connection.setWordWrap(False)
        bar.addWidget(self.connection)
        main.addLayout(bar)
        hint = _text("整链禁光，维护期间请勿换线。按主站出线顺序从 1 编号，与灯号无关。"
                     "一次只写所选站，切换站后须重新双读、备份。")
        hint.setObjectName("micro")
        main.addWidget(hint)
        body = QHBoxLayout()
        main.addLayout(body, 1)
        left = QVBoxLayout()
        body.addLayout(left)
        for title, method in (("1   项目 ESI", self._esi_view),
                              ("2   原始 SII", self._source_view),
                              ("3   本型号候选", self._target_view)):
            group = QGroupBox(title)
            group.setFixedWidth(335)
            method(QVBoxLayout(group))
            left.addWidget(group)
        left.addStretch()
        right = QVBoxLayout()
        body.addLayout(right, 1)
        self.table = QTableWidget(0, 4)
        self.table.setHorizontalHeaderLabels(["字段", "ESI 要求", "原始备份", "候选 SII"])
        self.table.setEditTriggers(QAbstractItemView.NoEditTriggers)
        self.table.setSelectionBehavior(QAbstractItemView.SelectRows)
        self.table.setSelectionMode(QAbstractItemView.SingleSelection)
        self.table.setShowGrid(False)
        self.table.setAlternatingRowColors(True)
        self.table.verticalHeader().hide()
        self.table.verticalHeader().setDefaultSectionSize(26)
        header = self.table.horizontalHeader()
        header.setSectionResizeMode(QHeaderView.Stretch)
        header.setSectionResizeMode(0, QHeaderView.ResizeToContents)
        right.addWidget(self.table, 1)
        self.diff = _text("黄色标出与 ESI 不符的字段。星号表示 PDO 完整字节有差异。")
        self.diff.setObjectName("micro")
        right.addWidget(self.diff)
        self.status = _text("离线文件可预览，不能用于解锁写入。")
        right.addWidget(self.status)
        footer = QHBoxLayout()
        self.checked = QCheckBox("已确认整链禁光、目标站位置、DPORT V2 板型、容量及恢复手段")
        footer.addWidget(self.checked)
        footer.addStretch()
        self.write = QPushButton("写入并回读验证…")
        self.write.setCursor(Qt.PointingHandCursor)
        self.write.clicked.connect(self._write)
        self.write.setEnabled(False)
        self.checked.setEnabled(False)
        self.checked.toggled.connect(self._buttons)
        footer.addWidget(self.write)
        main.addLayout(footer)

    def _esi_view(self, layout):
        self.esi_label = _text("未加载")
        layout.addWidget(self.esi_label)
        _line(layout, ("导入 ESI XML", self._import_esi))

    def _source_view(self, layout):
        self.source_label = _text("等待读取或导入 .bin")
        layout.addWidget(self.source_label)
        self.read, self.load = _line(layout, ("读取两次并比对", self._read),
                                     ("导入备份", self._import_backup))
        self.read.setProperty("primary", True)
        self.read.setEnabled(False)
        self.save, = _line(layout, ("保存原始 BIN 和记录", self._save_backup))

    def _target_view(self, layout):
        self.target_label = _text("未生成")
        layout.addWidget(self.target_label)
        self.generate, self.load_target = _line(layout, ("生成候选", self._generate),
                                                 ("导入并验证", self._import_target))
        self.export, self.show_diff = _line(layout, ("导出 BIN", self._export),
                                              ("查看字节差异", self._diff_detail))

    def _enabled(self):
        return self.host.connected and self.host.maintenance

    def refresh(self):
        """主窗口每次状态更新时调用。维护连接丢失，旧读回永久失去写入资格。"""
        connected = self._enabled()
        listed = getattr(self.host, "maintenance_stations", None)
        legacy = connected and (listed is None or listed == [])
        stations = ()
        if connected:
            if legacy:
                stations = (1,)
            elif (isinstance(listed, (list, tuple))
                  and all(type(n) is int and n == i for i, n in enumerate(listed, 1))):
                stations = tuple(listed)
        if not connected and self.writing:
            self.writing = False
            self.setEnabled(True)
        if (stations, legacy) != (self.stations, self.legacy):
            self.stations, self.legacy = stations, legacy
            with QSignalBlocker(self.station):
                self.station.clear()
                if len(stations) > 1:
                    self.station.addItem("请选择物理站…")
                for n in stations:
                    self.station.addItem(f"物理站 {n}   /   共 {len(stations)} 站", n)
            self._station_changed()
        self.station.setEnabled(len(stations) > 1)
        self.connection.setText("维护模式  ·  已连接" if connected else "文件预览  ·  写入锁定")
        if connected and not stations:
            self.status.setText("主站返回的物理站列表异常，请重新连接。")
        self._buttons()

    def _station_changed(self):
        self._reset_source()
        n = self.station.currentData()
        if not self._enabled():
            self.status.setText("离线文件可预览，不能用于解锁写入。")
        elif self.legacy:
            self.status.setText("旧主站仅支持隔离单站，请确认只连接一站后再读取。")
        elif n is None:
            self.status.setText("请按实际接线选择目标物理站。")
        else:
            self.status.setText(f"已选物理站 {n}。请保持整链接线不变，重新读取原始 SII。")

    def _buttons(self):
        n = self.station.currentData()
        self.read.setEnabled(self._enabled() and n is not None and not self.writing)
        self.save.setEnabled(self.source is not None)
        possible = bool(self.esi and self.source and not self.source.errors)
        for button in (self.generate, self.load_target):
            button.setEnabled(possible)
        for button in (self.export, self.show_diff):
            button.setEnabled(self.target is not None)
        allow = bool(self.online and self.saved and self.target and self._enabled()
                     and n == self.read_station and (self.legacy or self.chain_sha256)
                     and not self.matched and self.target.raw != self.source.raw)
        self.checked.setEnabled(allow)
        self.write.setEnabled(allow and self.checked.isChecked())
        self.write.setToolTip("需在线双读、保存备份、验证候选及确认板型，且候选与原件不同。")

    def _paint(self):
        expected = codec.expected_fields()
        source = codec.fields(self.source) if self.source else {}
        target = codec.fields(self.target) if self.target else {}
        self.table.setRowCount(len(expected))
        for row, (name, goal) in enumerate(expected.items()):
            have = source.get(name, "—")
            for col, value in enumerate([name, goal if self.esi else "—", have, target.get(name, "—")]):
                item = QTableWidgetItem(value)
                item.setTextAlignment(Qt.AlignCenter)
                item.setToolTip(value)
                if col == 2 and self.esi and self.source and goal != have and goal != "沿用原板":
                    item.setBackground(QColor("#fef0cf"))
                if col == 3 and self.target and value != have:
                    item.setBackground(QColor("#d6f4ef"))
                self.table.setItem(row, col, item)
        if self.target:
            _digest(self.target_label, "候选已验证", self.target.raw)
            count = sum(x != y for x, y in zip(self.source.raw, self.target.raw))
            self.diff.setText(f"{count} 字节发生变化。配置区、别名和序列号保持不变。"
                              if count else "候选与原始镜像相同，无需写入。")
        else:
            self.target_label.setText("未生成")
            self.target_label.setToolTip("")
            self.diff.setText("黄色表示与 ESI 不同。星号表示 PDO 原始字节与候选格式不同。")
        self.checked.setChecked(False)
        self._buttons()

    def _message(self, text):
        self.status.setText(text)
        self.host.notify(text)

    def _error(self, error):
        self._paint()
        self._message(f"操作未完成。{error}")

    def _load_esi(self, path):
        self.esi = codec.parse_esi(codec.read_bytes(path, 512 * 1024))
        _digest(self.esi_label, Path(path).name, self.esi.raw)

    def _import_esi(self):
        path, _ = QFileDialog.getOpenFileName(self, "选择 LustageLight ESI", "", "ESI (*.xml)")
        if not path:
            return
        self.target = self.esi = None
        self.esi_label.setText("未通过校验")
        self.esi_label.setToolTip("")
        try:
            self._load_esi(path)
            self._paint()
            self._message("本项目 ESI 关键字段一致。实验厂商号仅用于本项目验证。")
        except (OSError, ValueError) as exc:
            self._error(exc)

    def _reset_source(self):
        self.generation += 1
        self.target = self.source = self.saved = None
        self.read_station = None
        self.chain_sha256 = ""
        self.matched = False
        self.online = False
        self.source_label.setText("等待读取或导入 .bin")
        self.source_label.setToolTip("")
        self._paint()

    def _set_source(self, raw, station=None, chain=""):
        self.source = codec.inspect(raw)
        self.read_time = datetime.now().astimezone().isoformat()
        self.read_station, self.chain_sha256 = station, chain
        self.online = station is not None
        if self.esi and not self.source.errors:
            try:
                self.matched = codec.build(self.esi, raw).raw == raw
            except ValueError:
                # 仍可备份不符合本项目模板的原件。生成时显示具体拒绝原因。
                self.matched = False
        _digest(self.source_label, f"站 {station} 双读一致" if self.online else "本地备份", raw)
        self._paint()
        if self.source.errors:
            self._message("原件可留档，禁止生成。" + "，".join(self.source.errors))
        elif self.matched:
            self._message("当前 SII 已匹配项目镜像，无需写入。仍可保存备份。")
        elif self.online:
            self._message(f"物理站 {station} 双读一致。请另存原始 BIN，再检查差异。")
        else:
            self._message("备份已导入。文件来源需人工核验，离线候选仅可导出。")

    def _read(self):
        station = self.station.currentData()
        if not self._enabled() or station is None or self.writing:
            return
        self._reset_source()
        token = self.generation

        def receive(result, first=None):
            if token != self.generation or not self._enabled() or station != self.station.currentData():
                return
            try:
                codec.require(isinstance(result, dict), "主站返回格式异常。")
                chain = ""
                if not self.legacy or any(k in result for k in ("station", "count", "chain_sha256")):
                    codec.require(type(result.get("station")) is int and result["station"] == station,
                                  "返回物理站与所选站不符，请重新连接。")
                    codec.require(type(result.get("count")) is int and result["count"] == len(self.stations),
                                  "总站数已变化，请重新连接。")
                    chain = result.get("chain_sha256")
                    codec.require(isinstance(chain, str) and len(chain) == 64 and
                                  all(c in "0123456789abcdef" for c in chain), "整链摘要缺失或格式异常。")
                value = result["hex"]
                codec.require(isinstance(value, str) and len(value) <= 131072, "返回数据格式异常。")
                raw = bytes.fromhex(value)
                codec.require(codec.digest(raw) == result["sha256"], "主站返回摘要与数据不符。")
                if first is None:
                    self.host.request("sii_read", {"station": station},
                                      lambda second: receive(second, (raw, chain)))
                    return
                codec.require(chain == first[1], "两次整链摘要不同，请核对接线后重新连接。")
                codec.require(raw == first[0], "两次读取不一致，请检查目标站连接。")
                self._set_source(raw, station, chain)
            except (ValueError, KeyError, TypeError) as exc:
                self._error(exc)

        self.status.setText(f"正在双读物理站 {station}，请勿更换接线。")
        self.host.request("sii_read", {"station": station}, receive)

    def _import_backup(self):
        path, _ = QFileDialog.getOpenFileName(self, "导入设备备份", "", "原始 SII (*.bin)")
        if not path:
            return
        self._reset_source()
        try:
            self._set_source(codec.read_bytes(path))
        except (OSError, ValueError) as exc:
            self._error(exc)

    def _save_backup(self):
        source = self.source
        tag = f"station{self.read_station}" if self.read_station else "offline"
        default = f"SII_{tag}_{source.serial:08X}_{datetime.now():%Y%m%d_%H%M%S}.bin"
        path, _ = QFileDialog.getSaveFileName(self, "另存原始 SII", default, "原始 SII (*.bin)")
        if not path or source is not self.source:
            return
        try:
            path = Path(path)
            metadata = dict(time=self.read_time, online_double_read=self.online,
                            station=self.read_station, count=len(self.stations) if self.read_station else None,
                            chain_sha256=self.chain_sha256 or None,
                            identity=source.identity, serial=source.serial, alias=source.alias,
                            length=len(source.raw), sha256=codec.digest(source.raw),
                            errors=source.errors)
            _save(path, source.raw)
            _save(Path(str(path)+".json"), json.dumps(metadata, ensure_ascii=False,
                                                      indent=2).encode("utf-8"))
            self.saved = path
            self._buttons()
            self._message("原始备份及记录已保存，已核对磁盘文件。")
        except (OSError, ValueError) as exc:
            self._error(exc)

    def _candidate(self, path=None):
        self.target = None
        try:
            backup = self.source.raw
            self.target = (codec.verify(self.esi, backup, codec.read_bytes(path)) if path
                           else codec.build(self.esi, backup))
            self._paint()
            self._message("当前 SII 已匹配项目镜像，无需写入。" if self.target.raw == backup else
                          "项目结构校验通过。核查所有变动及硬件兼容性后再决定是否写入。")
        except (OSError, ValueError) as exc:
            self._error(exc)

    def _generate(self):
        self._candidate()

    def _import_target(self):
        path, _ = QFileDialog.getOpenFileName(self, "校验本型号候选", "", "候选 SII (*.bin)")
        if path and self.source and self.esi:
            self._candidate(path)

    def _export(self):
        tag = f"station{self.read_station}" if self.read_station else "offline"
        path, _ = QFileDialog.getSaveFileName(self, "另存候选镜像", f"LustageLight_{tag}_candidate.bin",
                                               "候选 SII (*.bin)")
        if not path or not self.target:
            return
        try:
            raw = self.target.raw
            codec.verify(self.esi, self.source.raw, raw)
            _save(Path(path), raw)
            self._message("候选已导出并回读比对。未经现场确认，请勿写入硬件。")
        except (OSError, ValueError) as exc:
            self._error(exc)

    def _diff_detail(self):
        box = QMessageBox(self)
        box.setWindowTitle("EEPROM 逐字节核对")
        box.setText("展开详细信息可查看变化的字节偏移、原值和候选值。")
        a, b = self.source.raw, self.target.raw
        lines = [f"原始 SHA-256  {codec.digest(a)}", f"候选 SHA-256  {codec.digest(b)}"]
        lines += [f"0x{i:04X}    {v:02X}  →  {w:02X}"
                  for i, (v, w) in enumerate(zip(a, b)) if v != w]
        box.setDetailedText("\n".join(lines))
        box.exec()

    def _write_failed(self, error):
        if self.writing:
            self.writing = False
            self.setEnabled(True)
            self._buttons()
            self.status.setText(f"未确认写入成功，请先核对目标站并重读。{error}")

    def _write(self):
        self._buttons()
        if not self.write.isEnabled():
            return
        token = self.generation
        source, target = self.source, self.target
        station, chain = self.read_station, self.chain_sha256
        phrase, ok = QInputDialog.getText(
            self, "确认写入目标站 EEPROM",
            f"整链共 {len(self.stations)} 站，仅写物理站 {station}（从主站起数）。\n"
            f"原序列号  0x{source.serial:08X}    别名  {source.alias}\n"
            f"候选 SHA-256  {codec.digest(target.raw)[:20]}…\n"
            "配置错误或中途掉电可能需要外部编程器恢复。\n"
            "确认已备份且可断电重启，输入 WRITE SII 继续。")
        if not ok or phrase != "WRITE SII":
            self._message("未确认，未发送写入请求。")
            return
        self._buttons()
        if (token != self.generation or not self.write.isEnabled()
                or station != self.station.currentData() or chain != self.chain_sha256
                or source is not self.source or target is not self.target):
            self._message("设备或数据已改变，禁止写入。")
            return
        try:
            codec.require(codec.read_bytes(self.saved) == source.raw, "原始备份文件已改变。")
            codec.verify(self.esi, source.raw, target.raw)
        except (OSError, ValueError) as exc:
            self.saved = None
            self._error(exc)
            return

        # 即使请求超时也不能凭同一读回再次写入。主站在真正写入前须独立重新读取并比对。
        self.generation += 1
        write_token = self.generation
        self.writing = True
        self.setEnabled(False)
        self.online = False
        self.checked.setChecked(False)
        self._buttons()
        self.source_label.setText(f"站 {station} 历史读回  ·  再次维护须重读")
        self.status.setText(f"正在请求写入物理站 {station}。禁止断电或更换接线。")

        def finished(result):
            if write_token != self.generation or not self.writing or not self._enabled():
                return
            self.writing = False
            self.setEnabled(True)
            self._buttons()
            confirmed = result.get("station", 1 if self.legacy else None) if isinstance(result, dict) else None
            if type(confirmed) is int and confirmed == station and result.get("verified") is True:
                self._message(f"物理站 {station} 整片回读一致。断电重启后重新扫描，核对身份、PDI 和禁光。")
            else:
                self._message(f"未确认物理站 {station} 整片验证成功。保持禁光，重新读取检查。")

        self.host.request("sii_write", dict(station=station, chain_sha256=chain, hex=target.raw.hex(),
                                          backup_sha256=codec.digest(source.raw),
                                          confirm=phrase), finished)
