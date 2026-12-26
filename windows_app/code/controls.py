"""工作台通用控件。"""
from pathlib import Path
from PySide6.QtCore import Qt
from PySide6.QtWidgets import (QLabel,QPushButton,QSpinBox,QVBoxLayout,QHBoxLayout,QFrame,
                               QTableWidget,QHeaderView,QAbstractItemView,QTableWidgetItem,QDoubleSpinBox)

CHANNELS="RGBWAC"


def label(text,style=""):
    obj=QLabel(text)
    obj.setTextFormat(Qt.PlainText)
    obj.setObjectName(style)
    obj.setWordWrap(True)
    return obj


def button(text,slot,primary=False):
    obj=QPushButton(text)
    obj.setProperty("primary",primary)
    obj.clicked.connect(lambda:slot())
    obj.setCursor(Qt.PointingHandCursor)
    return obj


def box(layout,*items):
    for item in items:
        if item is None:
            layout.addStretch()
        elif isinstance(item,(QVBoxLayout,QHBoxLayout)):
            layout.addLayout(item)
        else:
            layout.addWidget(item)
    return layout


def row(*items):
    return box(QHBoxLayout(),*items)


def panel():
    frame=QFrame()
    frame.setObjectName("panel")
    layout=QVBoxLayout(frame)
    layout.setSpacing(10)
    layout.setContentsMargins(16,14,16,14)
    return frame,layout


def spin(low,high,value,suffix=""):
    s=QSpinBox()
    s.setRange(low,high)
    s.setValue(value)
    s.setSuffix(suffix)
    return s


def decimal(low,high,value,places):
    s=QDoubleSpinBox()
    s.setDecimals(places)
    s.setRange(low,high)
    s.setValue(value)
    s.setSingleStep(10**(1-places))
    return s


def table(headers):
    t=QTableWidget(0,len(headers))
    t.setHorizontalHeaderLabels(headers)
    t.verticalHeader().hide()
    t.verticalHeader().setDefaultSectionSize(39)
    t.horizontalHeader().setSectionResizeMode(QHeaderView.Stretch)
    t.horizontalHeader().setMinimumSectionSize(62)
    t.setEditTriggers(QAbstractItemView.NoEditTriggers)
    t.setSelectionBehavior(QAbstractItemView.SelectRows)
    t.setSelectionMode(QAbstractItemView.SingleSelection)
    t.setShowGrid(False)
    t.setAlternatingRowColors(True)
    return t


def cells(t,r,values):
    for col,value in enumerate(values):
        item=t.item(r,col)
        if not item:
            item=QTableWidgetItem()
            item.setTextAlignment(Qt.AlignCenter)
            t.setItem(r,col,item)
        item.setText(str(value))
        item.setToolTip(str(value))


STYLE="""
QWidget {color:#1C3247;font:10pt 'Microsoft YaHei UI';}
QMainWindow,QWidget#shell,QTabWidget::pane {background:#F1F5F8;}
QLabel,QCheckBox,QRadioButton {background:transparent;}
QLabel#brand {color:#074C51;font-size:17pt;font-weight:bold}
QLabel#h {font-size:12pt;font-weight:bold;color:#17334A;}
QLabel#micro {font-size:9pt;color:#52697D;}
QLabel#state {font-weight:bold;color:#006A66;background:#DFF4F0;padding:6px 10px;border-radius:5px;}
QLabel#bad {color:#9C3728;background:#FFF1DD;padding:6px 10px;border-radius:5px;}
QFrame#panel,QGroupBox {border-radius:9px;background:#fff;border:1px solid #DCE5EC;}
QGroupBox {margin-top:9px;padding-top:11px;}
QGroupBox::title {subcontrol-origin:margin;left:12px;color:#125F64;font-weight:bold;}
QPushButton {padding:6px 12px;border:1px solid #C9D7E0;border-radius:5px;background:#fff;min-height:18px;}
QPushButton:hover {color:#006967;border-color:#278983;background:#F1FCF9;}
QPushButton:pressed {background:#DAF3ED;}
QPushButton[primary="true"] {background:#007670;color:white;border-color:#007670;font-weight:bold;}
QPushButton[primary="true"]:hover {background:#005954;}
QPushButton#stop {background:#AE323E;color:white;font-weight:bold;border-color:#AE323E;}
QPushButton#stop:hover {background:#962331;}
QPushButton:disabled {color:#8898A6;background:#ECF0F2;border-color:#DCDFE4;}
QTabBar::tab {background:#F1F5F8;padding:10px 17px;color:#516476;border-bottom:3px solid transparent;}
QTabBar::tab:selected {font-weight:bold;color:#006A66;border-color:#007670;}
QTabBar::tab:hover {background:#E1EEEF;}
QTabWidget::pane {border:0;border-top:1px solid #D7E0E9;top:0px;}
QCheckBox::indicator:unchecked {width:13px;height:13px;border:1px solid #7F95AA;background:white;border-radius:3px;}
QCheckBox::indicator:checked {width:13px;height:13px;border:1px solid #007670;background:#DAF3ED;border-radius:3px;image:url("CHECK_ICON");}
QListWidget::item {padding:11px 9px;border-bottom:1px solid #E7EDF2;}
QListWidget::item:selected {background:#DBF4EF;color:#085B57;}
QLineEdit,QComboBox,QSpinBox,QDoubleSpinBox,QPlainTextEdit,QTextEdit {background:white;border:1px solid #CCDAE2;border-radius:4px;padding:5px;selection-background-color:#187C78;}
QComboBox:disabled,QSpinBox:disabled,QLineEdit:disabled {color:#687F8F;background:#F2F6F8;}
QAbstractItemView {background:white;alternate-background-color:#F6F9FC;selection-background-color:#D8F1EE;selection-color:#124845;border:1px solid #E1E9EF;border-radius:4px;}
QHeaderView::section {background:#ECF2F6;color:#455D73;border:0;padding:8px 4px;font-weight:bold;}
QSplitter::handle {background:transparent;}
QProgressBar {background:#DFEAEE;border:none;text-align:center;}
QProgressBar::chunk {background:#77CFC1;}
""".replace("CHECK_ICON",(Path(__file__).resolve().parent/"assets/check.svg").as_posix())
