"""Shared controls. The arithmetic and image decoders run in a separate process."""
import json
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

from PySide6.QtCore import (QAbstractTableModel, QModelIndex, QObject, QProcess,
                            QProcessEnvironment, Qt, Signal)
from PySide6.QtGui import QColor
from PySide6.QtWidgets import (QAbstractItemView, QHBoxLayout, QHeaderView, QLabel,
                               QPushButton, QTableView, QWidget)


def button(text, slot, primary=False):
    item = QPushButton(text)
    item.setCursor(Qt.PointingHandCursor)
    if primary:
        item.setProperty("primary", True)
    item.clicked.connect(slot)
    return item


def note(text=""):
    result = QLabel(text)
    result.setTextFormat(Qt.PlainText)
    result.setWordWrap(True)
    return result


def picker(line, slot):
    item = QWidget()
    box = QHBoxLayout(item)
    box.setContentsMargins(0, 0, 0, 0)
    box.addWidget(line)
    box.addWidget(button("浏览", slot))
    return item


class Grid(QAbstractTableModel):
    def __init__(self, headers):
        super().__init__()
        self.headers, self.rows, self.flags_bad = headers, [], []

    def fill(self, rows, flags_bad=None):
        self.beginResetModel()
        self.rows = rows
        self.flags_bad = flags_bad if flags_bad is not None else [False] * len(rows)
        self.endResetModel()

    def rowCount(self, parent=QModelIndex()):
        return 0 if parent.isValid() else len(self.rows)

    def columnCount(self, parent=QModelIndex()):
        return 0 if parent.isValid() else len(self.headers)

    def data(self, index, role):
        if not index.isValid():
            return None
        if role in (Qt.DisplayRole, Qt.ToolTipRole):
            return self.rows[index.row()][index.column()]
        if role == Qt.TextAlignmentRole:
            return Qt.AlignCenter
        if role == Qt.ForegroundRole and self.flags_bad[index.row()]:
            return QColor("#b4431a")
        return None

    def headerData(self, section, orientation, role):
        if role == Qt.DisplayRole and orientation == Qt.Horizontal:
            return self.headers[section]
        return None


class Table(QTableView):
    def __init__(self, headers):
        super().__init__()
        self.content = Grid(headers)
        self.setModel(self.content)
        self.setSelectionBehavior(QAbstractItemView.SelectRows)
        self.setSelectionMode(QAbstractItemView.SingleSelection)
        self.setAlternatingRowColors(True)
        self.setShowGrid(False)
        self.verticalHeader().hide()
        self.verticalHeader().setDefaultSectionSize(35)
        self.horizontalHeader().setSectionResizeMode(QHeaderView.Stretch)
        self.horizontalHeader().setMinimumSectionSize(68)
        self.setHorizontalScrollMode(QAbstractItemView.ScrollPerPixel)


class Jobs(QObject):
    busy = Signal(bool)
    completed = Signal(str)
    progress = Signal(str, str)

    def __init__(self, host):
        super().__init__(host)
        self.directory = TemporaryDirectory(prefix="Lustage-HDR-")
        self.path = Path(self.directory.name)
        self.host = host
        self.process = QProcess(self)
        self.process.setWorkingDirectory(str(Path(__file__).resolve().parents[1]))
        env = QProcessEnvironment.systemEnvironment()
        env.insert("PYTHONIOENCODING", "utf-8")
        env.insert("OPENBLAS_NUM_THREADS", "1")
        self.process.setProcessEnvironment(env)
        self.process.readyReadStandardOutput.connect(self.read)
        self.process.finished.connect(self.done)
        self.process.errorOccurred.connect(self.error)
        self.kind = None
        self.rejected = False
        self.reason = ""

    def launch(self, **request):
        if self.kind:
            self.host.notify("另一项计算正在进行")
            return
        (self.path / "request.json").write_text(json.dumps(request), encoding="utf8")
        self.kind = request["kind"]
        self.rejected = False
        self.reason = ""
        self.busy.emit(True)
        self.progress.emit(self.kind, "正在启动独立计算进程…")
        self.process.start(sys.executable, ["-B", "-m", "imaging.worker", str(self.path)])

    def error(self, problem):
        if problem == QProcess.FailedToStart:
            self.reason = self.process.errorString()
            self.done(-1, QProcess.CrashExit)

    def read(self):
        while self.process.canReadLine():
            raw = bytes(self.process.readLine())
            try:
                msg = json.loads(raw)
            except (ValueError, UnicodeError):
                continue
            if "error" in msg:
                self.reason = msg["error"]
            if "progress" in msg and self.kind:
                self.progress.emit(self.kind, msg["progress"])

    def done(self, code, status):
        self.read()
        err = bytes(self.process.readAllStandardError()).decode("utf8", "replace")
        kind, self.kind = self.kind, None
        self.busy.emit(False)
        if not kind:
            return
        if self.rejected or code or status != QProcess.NormalExit:
            why = self.reason or err[-320:] or "计算进程退出，请检查输入"
            self.progress.emit(kind, "已取消" if self.rejected else why)
        else:
            self.completed.emit(kind)

    def stop(self):
        if self.kind:
            self.rejected = True
            self.process.kill()

    def shutdown(self):
        self.stop()
        self.process.waitForFinished(3000)
        self.directory.cleanup()
