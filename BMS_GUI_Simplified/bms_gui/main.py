"""
APS380 Group 11 - 4S BMS PC Interface
Run:  python main.py
"""
import csv
import html
import sys
import time
from collections import deque
from datetime import datetime

import pyqtgraph as pg
import os

from PySide6.QtCore import QEvent, Qt, QTimer
from PySide6.QtGui import QFont, QFontDatabase
from PySide6.QtWidgets import (
    QApplication, QComboBox, QDoubleSpinBox, QFileDialog, QFrame,
    QGridLayout, QGroupBox, QHBoxLayout, QLabel, QLineEdit, QMainWindow,
    QProgressBar, QPushButton, QScrollArea, QSizePolicy, QTabWidget, QVBoxLayout, QWidget,
)

import protocol as P
from sources import CanSource, ReplaySource, SimSource

SHORT_FAULT_NAMES = {0: "Over-voltage", 1: "Under-voltage", 2: "Over-current chg", 3: "Over-current dsg",
                     4: "Short circuit", 5: "Over-temp", 6: "Under-temp", 7: "IC comms lost",
                     8: "MCU watchdog"}
TEMP_NAMES = ["T1 · cells 1–2", "T2 · cells 3–4", "T3 · FETs/shunt", "T4 · board"]   # simulator / test data
TEMP_NAMES_BOARD = ["T1 · BQ76952 die", "T2 · cells 1–2", "T3 · cells 2–3", "T4 · cells 3–4"]                                # real board (can_bms.c)
HISTORY_S = 300          # seconds of data kept in the plots
LINK_TIMEOUT_S = 1.0     # heartbeat older than this = link lost
# Slightly darker palette
BLUE, GREEN, YELLOW, RED = "#2E9BD6", "#5DAE61", "#E3A033", "#D9534F"
OK, BAD, BAL = "#388E3C", "#C62828", "#0288D1"
CELL_COLORS = [BLUE, GREEN, YELLOW, RED]

STYLE = """
QWidget { background: #1e2228; color: #e6e6e6; font-family: "IBM Plex Sans"; font-size: 10pt; }
QGroupBox { border: 1px solid #3a404a; border-radius: 6px; margin-top: 11px; padding: 2px; }
QGroupBox::title { subcontrol-origin: margin; left: 8px; padding: 0 4px; color: #9fb3c8; font-weight: bold; }
QPushButton { background: #2f3640; border: 1px solid #4a5260; border-radius: 4px; padding: 3px 10px; }
QPushButton:hover { background: #3a4350; }
QPushButton:checked { background: #2E6B31; border-color: #388E3C; }
QPushButton:disabled, QCheckBox:disabled, QSpinBox:disabled { color: #5c6470; border-color: #353b44; }
QComboBox, QLineEdit, QSpinBox, QDoubleSpinBox { background: #262b33; border: 1px solid #4a5260; border-radius: 4px; padding: 1px 3px; }
QProgressBar { border: 1px solid #4a5260; border-radius: 4px; background: #262b33; text-align: center; height: 22px; }
QTabWidget::pane { border: 1px solid #3a404a; }
QTabBar::tab { background: #262b33; padding: 6px 14px; }
QTabBar::tab:selected { background: #3a4350; }
QLabel#big { font-size: 14pt; font-weight: 600; }
QLabel#mono { font-family: "IBM Plex Mono"; font-size: 10.5pt; }
QLabel#warn { color: #E3A033; }
QLabel#cap { color: #9aa4b2; font-size: 8pt; }
QLabel#small { font-size: 9pt; }
QScrollArea { border: none; }
"""


def lamp(color):
    return f"background:{color}; border-radius:7px; min-width:14px; max-width:14px; min-height:14px; max-height:14px;"


def small_lamp(color):
    return f"background:{color}; border-radius:5px; min-width:10px; max-width:10px; min-height:10px; max-height:10px;"


class Stat(QFrame):
    """Big number with a caption."""
    def __init__(self, caption, unit=""):
        super().__init__()
        self.unit = unit
        lay = QVBoxLayout(self)
        lay.setContentsMargins(4, 0, 4, 0)
        lay.setSpacing(0)
        self.val = QLabel("--")
        self.val.setObjectName("big")
        cap = QLabel(caption)
        cap.setObjectName("cap")
        lay.addWidget(self.val)
        lay.addWidget(cap)

    def set(self, text, color=None):
        self.val.setText(text if text in ("--", "n/a") else f"{text}{self.unit}")
        self.val.setStyleSheet(f"color:{color};" if color else "")


def load_fonts(app):
    """Load the bundled IBM Plex fonts (fonts/ folder) so the app looks the same on every PC."""
    font_dir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "fonts")
    for f in os.listdir(font_dir) if os.path.isdir(font_dir) else []:
        if f.endswith(".ttf"):
            QFontDatabase.addApplicationFont(os.path.join(font_dir, f))
    app.setFont(QFont("IBM Plex Sans", 10))


class MainWindow(QMainWindow):
    def __init__(self):
        super().__init__()
        self.setWindowTitle("APS380 Group 11 - 4S BMS Monitor")
        self.resize(1440, 960)

        self.source = None
        self.latest = {}
        self.last_hb_time = 0.0
        self.frames = 0
        self.t_start = time.time()
        self.log_file = None
        self.log_writer = None
        self.hist = {k: deque(maxlen=HISTORY_S * 12) for k in
                     ["t", "c0", "c1", "c2", "c3", "pack_v", "current", "soc_ic", "soc_mcu",
                      "t0", "t1", "t2", "t3", "bal"]}

        root = QWidget()
        self.setCentralWidget(root)
        outer = QVBoxLayout(root)
        outer.addLayout(self._build_connection_bar())

        # Build the readout panels first (the plots' limit lines read their spin boxes)
        pack, cells, temps = self._build_pack_box(), self._build_cells_box(), self._build_temps_box()
        limits, faults = self._build_limits_box(), self._build_faults_box()
        warnings = self._build_warn_box()

        # Top-level pages: the live monitor and the fault guide
        self.pages = QTabWidget()
        self.pages.setObjectName("pages")
        outer.addWidget(self.pages, 1)
        monitor = QWidget()
        mon = QVBoxLayout(monitor)
        mon.setContentsMargins(0, 6, 0, 0)
        self.pages.addTab(monitor, "Monitor")
        self.pages.addTab(self._build_guide_page(), "Fault guide")

        # Graphs on top, full width
        mon.addWidget(self._build_plots(), 1)

        # Data and controls underneath, in three columns, inside a scroll area whose
        # height is capped (see _fit_data) so the graph always gets most of the window
        self.data_panel = QWidget()
        data_lay = QVBoxLayout(self.data_panel)
        data_lay.setContentsMargins(0, 0, 0, 0)
        data_lay.setSpacing(4)
        bottom = QHBoxLayout()
        bottom.setSpacing(8)
        data_lay.addLayout(bottom)
        for widgets in ((pack, temps), (cells, faults), (limits,)):
            col = QVBoxLayout()
            for n, wdg in enumerate(widgets):
                # last box in each column grows so all three columns end level
                col.addWidget(wdg, 1 if n == len(widgets) - 1 else 0)
                wdg.layout().setAlignment(Qt.AlignTop)
            # Pack and Cells columns share the width; the limits column takes only what it needs
            bottom.addLayout(col, 0 if widgets == (limits,) else 1)

        # Warnings: one full-width strip under the three columns
        data_lay.addWidget(warnings)
        self.data_scroll = QScrollArea()
        self.data_scroll.setWidget(self.data_panel)
        self.data_scroll.setWidgetResizable(True)
        self.data_scroll.setHorizontalScrollBarPolicy(Qt.ScrollBarAlwaysOff)
        self.data_scroll.setFrameShape(QFrame.NoFrame)
        mon.addWidget(self.data_scroll, 0)
        self.monitor_page = monitor
        monitor.installEventFilter(self)

        # Tighter margins inside every panel
        for box in self.data_panel.findChildren(QGroupBox):
            box.layout().setContentsMargins(8, 4, 8, 4)

        self.statusBar().showMessage("Disconnected")

        # Pop-ups for new faults, stacked in the bottom-right corner
        self.prev_faults = 0
        self.toasts = {}
        self.toast_box = QWidget(root)
        self.toast_box.setStyleSheet("background: transparent;")
        self.toast_lay = QVBoxLayout(self.toast_box)
        self.toast_lay.setContentsMargins(0, 0, 0, 0)
        self.toast_lay.setSpacing(8)
        self.toast_box.hide()

        self.ui_timer = QTimer(self)
        self.ui_timer.timeout.connect(self._refresh)
        self.ui_timer.start(100)

    # ------------------------------------------------------------------ UI build
    def _build_connection_bar(self):
        bar = QHBoxLayout()
        self.src_combo = QComboBox()
        self.src_combo.addItems(["Simulator", "Replay file", "CAN adapter"])
        self.src_combo.currentIndexChanged.connect(self._src_changed)
        self.if_combo = QComboBox()
        # python-can interface names
        self.if_combo.addItems(["gs_usb", "slcan", "pcan", "socketcan", "kvaser", "vector", "virtual"])
        self.ch_edit = QLineEdit("0")
        self.ch_edit.setToolTip("gs_usb (SH-C30A / candleLight): 0 | slcan: COM5 | pcan: PCAN_USBBUS1 | socketcan: can0")
        self.ch_edit.setFixedWidth(160)
        self.br_combo = QComboBox()
        self.br_combo.addItems(["500000", "250000", "1000000", "125000"])
        self.replay_path = None
        self.file_btn = QPushButton("Choose file…")
        self.file_btn.clicked.connect(self._choose_replay)
        self.speed_combo = QComboBox()
        self.speed_combo.addItems(["1×", "2×", "5×", "10×", "20×"])
        self.speed_combo.currentTextChanged.connect(self._speed_changed)
        self.connect_btn = QPushButton("Connect")
        self.connect_btn.setCheckable(True)
        self.connect_btn.clicked.connect(self._toggle_connect)
        self.log_btn = QPushButton("Start logging")
        self.log_btn.setCheckable(True)
        self.log_btn.clicked.connect(self._toggle_log)
        self.link_lamp = QLabel()
        self.link_lamp.setStyleSheet(lamp("#555"))
        self.link_lbl = QLabel("No link")

        self.speed_lbl = QLabel("Speed")
        self.can_widgets = [QLabel("Interface"), self.if_combo, QLabel("Channel"), self.ch_edit,
                            QLabel("Bitrate"), self.br_combo]
        self.replay_widgets = [self.file_btn, self.speed_lbl, self.speed_combo]
        for w in [QLabel("Source"), self.src_combo, *self.can_widgets, *self.replay_widgets,
                  self.connect_btn]:
            bar.addWidget(w)
        bar.addSpacing(20)
        bar.addWidget(self.link_lamp)
        bar.addWidget(self.link_lbl)
        bar.addStretch(1)
        bar.addWidget(self.log_btn)
        self._src_changed(0)
        return bar

    def _build_pack_box(self):
        box = QGroupBox("Pack")
        g = QGridLayout(box)
        self.s_pack_v = Stat("Pack voltage", " V")
        self.s_current = Stat("Current (+chg / -dsg)", " A")
        self.s_power = Stat("Power", " W")
        self.s_soc_ic = Stat("SOC - BMS IC", " %")
        self.s_soc_mcu = Stat("SOC - STM32 coulomb", " %")
        self.s_state = Stat("State")
        for i, s in enumerate([self.s_pack_v, self.s_current, self.s_power,
                               self.s_soc_ic, self.s_soc_mcu, self.s_state]):
            g.addWidget(s, i // 3, i % 3)
        fets = QHBoxLayout()
        self.chg_lamp, self.dsg_lamp = QLabel(), QLabel()
        for l, name in [(self.chg_lamp, "CHG FET"), (self.dsg_lamp, "DSG FET")]:
            l.setStyleSheet(small_lamp("#555"))
            fets.addWidget(l)
            fets.addWidget(QLabel(name))
            fets.addSpacing(16)
        fets.addStretch(1)
        g.addLayout(fets, 2, 0, 1, 3)
        return box

    def _build_cells_box(self):
        box = QGroupBox("Cells")
        g = QGridLayout(box)
        self.cell_bars, self.cell_lbls, self.bal_lamps = [], [], []
        for i in range(P.NUM_CELLS):
            name = QLabel(f"Cell {i + 1}")
            name.setStyleSheet(f"color:{CELL_COLORS[i]}; font-weight:bold;")
            bar = QProgressBar()
            bar.setRange(2500, 4250)   # mV
            bar.setTextVisible(False)
            bar.setMinimumWidth(160)
            bar.setFixedHeight(14)
            lbl = QLabel("-.--- V")
            lbl.setObjectName("mono")
            bl = QLabel()
            bl.setStyleSheet(small_lamp("#555"))
            bl.setToolTip("Balancing (bleed) active")
            g.addWidget(name, i, 0)
            g.addWidget(bar, i, 1)
            g.addWidget(lbl, i, 2)
            g.addWidget(bl, i, 3)
            self.cell_bars.append(bar)
            self.cell_lbls.append(lbl)
            self.bal_lamps.append(bl)
        g.setVerticalSpacing(3)
        bal_lbl = QLabel("bal")
        bal_lbl.setObjectName("cap")
        g.addWidget(bal_lbl, P.NUM_CELLS, 3)
        self.cell_stats = QLabel("min -- | max -- | delta --")
        self.cell_stats.setObjectName("cap")
        g.addWidget(self.cell_stats, P.NUM_CELLS, 0, 1, 2)
        self.dv_spin = QDoubleSpinBox()
        self.dv_spin.setRange(5, 500); self.dv_spin.setSingleStep(5); self.dv_spin.setDecimals(0)
        self.dv_spin.setValue(50); self.dv_spin.setPrefix("Δ max "); self.dv_spin.setSuffix(" mV")
        self.dv_spin.setToolTip("Spread warning limit: max cell-to-cell voltage difference")
        self.dv_spin.setMaximumWidth(120)
        g.addWidget(self.dv_spin, P.NUM_CELLS, 2)
        return box

    def _build_temps_box(self):
        box = QGroupBox("Temperatures")
        h = QHBoxLayout(box)
        self.temp_stats = [Stat(n, " °C") for n in TEMP_NAMES]
        for s in self.temp_stats:
            h.addWidget(s)
        return box

    def _build_limits_box(self):
        """GUI-side warning limits. These only change what turns red on screen;
        the BMS IC / STM32 protection thresholds are set in firmware."""
        box = QGroupBox("Warning limits")
        box.setToolTip("Display only: these change what turns red here, not the BMS trip points")
        g = QGridLayout(box)

        def spin(lo, hi, step, val, suffix):
            s = QDoubleSpinBox()
            s.setRange(lo, hi); s.setSingleStep(step); s.setValue(val); s.setSuffix(suffix)
            s.valueChanged.connect(self._update_limit_lines)
            return s
        self.temp_hi = spin(20, 100, 1, 45, " °C")
        self.temp_lo = spin(-30, 20, 1, 0, " °C")
        self.i_chg = spin(0.1, 50, 0.5, 3.0, " A")
        self.i_dsg = spin(0.1, 100, 0.5, 8.0, " A")
        self.uv_spin = spin(2.5, 3.5, 0.05, 3.0, " V")
        self.ov_spin = spin(3.8, 4.3, 0.05, 4.2, " V")
        self.temp_hi.setDecimals(0); self.temp_lo.setDecimals(0)
        self.i_chg.setDecimals(1); self.i_dsg.setDecimals(1)
        for w in (self.temp_hi, self.temp_lo, self.i_chg, self.i_dsg, self.uv_spin, self.ov_spin):
            w.setMaximumWidth(92)
        # one limit per row, stacked, so the box is narrow and fills its column's height
        rows = [("Cell low", self.uv_spin, "Cell under-voltage warning"),
                ("Cell high", self.ov_spin, "Cell over-voltage warning"),
                ("Temp low", self.temp_lo, "Under-temperature warning"),
                ("Temp high", self.temp_hi, "Over-temperature warning"),
                ("Chg I", self.i_chg, "Max charge current"),
                ("Dsg I", self.i_dsg, "Max discharge current")]
        g.setVerticalSpacing(2)
        g.setHorizontalSpacing(10)
        for r, (name, w, tip) in enumerate(rows):
            lbl = QLabel(name)
            lbl.setToolTip(tip); w.setToolTip(tip)
            g.addWidget(lbl, r, 0)
            g.addWidget(w, r, 1)
        box.setSizePolicy(QSizePolicy.Maximum, QSizePolicy.Preferred)   # only as wide as it needs
        return box

    def _build_guide_page(self):
        page = QScrollArea()
        page.setWidgetResizable(True)
        inner = QWidget()
        lay = QVBoxLayout(inner)
        lay.setContentsMargins(14, 12, 14, 12)
        intro = QLabel(
            "<b style='font-size:14pt'>Protection faults</b><br>"
            "Each fault is a bit in CAN frame 0x103, set by the BMS IC or the STM32 firmware. The light next to each "
            "one shows its live state. Voltage and temperature values below are typical for NMC/NCA Li-ion cells; "
            "use the thresholds from your cell datasheet and BMS IC configuration.")
        intro.setWordWrap(True)
        lay.addWidget(intro)
        self.guide_boxes, self.guide_lamps = {}, {}
        for bit, name in P.FAULT_BITS.items():
            info = P.FAULT_INFO[bit]
            box = QGroupBox(f"Bit {bit} · {name}")
            g = QHBoxLayout(box)
            lampw = QLabel()
            lampw.setStyleSheet(lamp(OK))
            lampw.setAlignment(Qt.AlignTop)
            txt = QLabel(
                f"<p style='margin:0 0 6px 0'><b>{info['short']}</b> {info['meaning']}</p>"
                f"<p style='margin:0 0 6px 0'><b>Common causes:</b> {info['causes']}</p>"
                f"<p style='margin:0 0 6px 0'><b>What the BMS does:</b> {info['action']}</p>"
                f"<p style='margin:0'><b>What to do:</b> {info['todo']}</p>")
            txt.setWordWrap(True)
            txt.setTextFormat(Qt.RichText)
            g.addWidget(lampw, 0, Qt.AlignTop)
            g.addWidget(txt, 1)
            lay.addWidget(box)
            self.guide_boxes[bit], self.guide_lamps[bit] = box, lampw
        lay.addStretch(1)
        page.setWidget(inner)
        self.guide_scroll = page
        return page

    def _open_guide(self, bit):
        self.pages.setCurrentIndex(1)
        QTimer.singleShot(50, lambda: self.guide_scroll.verticalScrollBar().setValue(
            self.guide_boxes[bit].y() - 12))

    # ---------------------------------------------------------------- pop-ups
    def _show_toast(self, bit):
        if bit in self.toasts:
            return
        info = P.FAULT_INFO[bit]
        t = QFrame()
        t.setObjectName("toast")
        t.setStyleSheet(f"QFrame#toast {{ background:#2a2f37; border:1px solid #4a5260; border-left:5px solid {BAD};"
                        " border-radius:6px; } QLabel { background:transparent; }")
        v = QVBoxLayout(t)
        v.setContentsMargins(14, 10, 12, 10)
        title = QLabel(f"<b style='color:{BAD}'>FAULT</b> &nbsp;<b>{P.FAULT_BITS[bit]}</b>")
        body = QLabel(f"{info['short']} {info['action']}<br><span style='color:#b8c0cc'>{info['todo']}</span>")
        body.setWordWrap(True)
        row = QHBoxLayout()
        more = QPushButton("Open fault guide")
        more.clicked.connect(lambda: self._open_guide(bit))
        close = QPushButton("Dismiss")
        close.clicked.connect(lambda: self._remove_toast(bit))
        row.addStretch(1); row.addWidget(more); row.addWidget(close)
        v.addWidget(title); v.addWidget(body); v.addLayout(row)
        self.toast_lay.addWidget(t)
        self.toasts[bit] = t
        self._place_toasts()

    def _remove_toast(self, bit):
        t = self.toasts.pop(bit, None)
        if t:
            t.setParent(None)
            t.deleteLater()
        self._place_toasts()

    def _place_toasts(self):
        if not self.toasts:
            self.toast_box.hide()
            return
        cw = self.centralWidget()
        w = min(470, cw.width() - 40)
        # word-wrapped labels need height-for-width, not sizeHint
        h = sum(t.layout().totalHeightForWidth(w) for t in self.toasts.values())
        h += self.toast_lay.spacing() * (len(self.toasts) - 1)
        self.toast_box.setGeometry(cw.width() - w - 18, cw.height() - h - 18, w, h)
        self.toast_box.show()
        self.toast_box.raise_()

    def eventFilter(self, obj, e):
        if obj is getattr(self, "monitor_page", None) and e.type() == QEvent.Resize:
            QTimer.singleShot(0, self._fit_data)
        return super().eventFilter(obj, e)

    def _fit_data(self):
        """Data panels take what they need, but never more than half the page,
        so the graph gets at least half (about two thirds at a normal window size).
        If the panels need more than half, they scroll."""
        if not hasattr(self, "data_scroll"):
            return
        page_h = self.monitor_page.height()
        need = self.data_panel.sizeHint().height()
        self.data_scroll.setFixedHeight(max(120, min(need, page_h // 2)))

    def resizeEvent(self, e):
        super().resizeEvent(e)
        if hasattr(self, "toast_box"):
            self._place_toasts()

    WARN_COLS = 3
    WARN_SLOTS = 6          # 2 rows x 3 columns; more than that shows '+N more'

    def _build_warn_box(self):
        """Full-width strip under the panels; warnings flow across 3 columns so the
        strip stays short and the graph keeps its height."""
        self.warn_box = QGroupBox("Warnings")
        self.warn_box.setObjectName("warnbox")
        g = QGridLayout(self.warn_box)
        g.setContentsMargins(10, 4, 10, 6)
        g.setHorizontalSpacing(18)
        g.setVerticalSpacing(2)
        self.warn_none = QLabel(f"<span style='color:{OK}'>●</span> <span style='color:#9aa4b2'>No warnings</span>")
        g.addWidget(self.warn_none, 0, 0, 1, self.WARN_COLS)
        self.warn_slots = []
        for n in range(self.WARN_SLOTS):
            lbl = QLabel()
            lbl.setTextFormat(Qt.RichText)
            lbl.setAlignment(Qt.AlignTop | Qt.AlignLeft)
            lbl.setSizePolicy(QSizePolicy.Ignored, QSizePolicy.Preferred)   # clip, never widen
            lbl.hide()
            g.addWidget(lbl, n // self.WARN_COLS, n % self.WARN_COLS)
            self.warn_slots.append(lbl)
        for c in range(self.WARN_COLS):
            g.setColumnStretch(c, 1)
        self.warn_none.setAlignment(Qt.AlignTop | Qt.AlignLeft)
        g.setRowStretch(2, 1)
        # fixed height (fits 2 rows of 2-line warnings) so the graph never jumps
        self.warn_box.setFixedHeight(66)
        self._set_warnings([])
        return self.warn_box

    def _set_warnings(self, w):
        shown = w[:self.WARN_SLOTS]
        if len(w) > self.WARN_SLOTS:      # keep the strip at most 2 rows tall
            shown[-1] = (f"+{len(w) - self.WARN_SLOTS + 1} more", "See panels above.")
        self.warn_none.setVisible(not w)
        for n, lbl in enumerate(self.warn_slots):
            if n < len(shown):
                t, d = shown[n]
                txt = (f"<b style='color:{YELLOW}'>{html.escape(t)}</b> "
                       f"<span style='color:#c4ccd6'>{html.escape(d)}</span>")
                if lbl.text() != txt:
                    lbl.setText(txt)
                    lbl.setToolTip(f"{t}: {d}")
                lbl.show()
            else:
                lbl.hide()
        edge = YELLOW if w else OK
        if getattr(self, "_warn_edge", None) != edge:
            self.warn_box.setStyleSheet(f"QGroupBox#warnbox {{ border-left: 4px solid {edge}; }}")
            self._warn_edge = edge

    def _build_faults_box(self):
        box = QGroupBox("Protection / faults")
        g = QGridLayout(box)
        self.fault_lamps = {}
        g.setVerticalSpacing(2)
        g.setHorizontalSpacing(6)
        g.setContentsMargins(8, 4, 8, 6)
        for n, (bit, name) in enumerate(P.FAULT_BITS.items()):
            l = QLabel()
            l.setStyleSheet(small_lamp(OK))
            nm = QLabel(SHORT_FAULT_NAMES.get(bit, name))
            nm.setObjectName("small")
            nm.setToolTip(name)
            g.addWidget(l, n // 3, (n % 3) * 2)
            g.addWidget(nm, n // 3, (n % 3) * 2 + 1)
            self.fault_lamps[bit] = l
        return box

    def _build_plots(self):
        pg.setConfigOptions(antialias=True, background="#1e2228", foreground="#cfd6df")
        tabs = QTabWidget()

        def plot(ylabel, unit):
            w = pg.PlotWidget()
            w.showGrid(x=True, y=True, alpha=0.25)
            w.setLabel("left", ylabel, units=unit)
            w.setLabel("bottom", "Time", units="s")
            w.addLegend(offset=(10, 10))
            for ax in ("left", "bottom", "right"):
                w.getAxis(ax).setTickFont(QFont("IBM Plex Sans", 9))
            return w

        self.p_cells = plot("Cell voltage", "V")
        self.c_cells = [self.p_cells.plot(pen=pg.mkPen(CELL_COLORS[i], width=2), name=f"Cell {i + 1}")
                        for i in range(P.NUM_CELLS)]
        tabs.addTab(self.p_cells, "Cell voltages")

        self.p_pack = plot("Current", "A")
        self.c_current = self.p_pack.plot(pen=pg.mkPen(YELLOW, width=2), name="Current")
        # pack voltage on a second y axis
        self.vb2 = pg.ViewBox()
        self.p_pack.showAxis("right")
        self.p_pack.scene().addItem(self.vb2)
        self.p_pack.getAxis("right").linkToView(self.vb2)
        self.p_pack.getAxis("right").setLabel("Pack voltage", units="V")
        self.vb2.setXLink(self.p_pack)
        # time axis comes from the current plot only; vb2 auto-scales just its volts axis
        self.vb2.enableAutoRange(axis=pg.ViewBox.XAxis, enable=False)
        self.c_packv = pg.PlotCurveItem(pen=pg.mkPen("#BA68C8", width=2))
        self.vb2.addItem(self.c_packv)
        self.p_pack.plotItem.legend.addItem(self.c_packv, "Pack V")
        self.p_pack.getViewBox().sigResized.connect(
            lambda: self.vb2.setGeometry(self.p_pack.getViewBox().sceneBoundingRect()))
        tabs.addTab(self.p_pack, "Pack V / I")

        # Balancing: logic-analyser style. Grey OFF baseline; each cell draws a pulse in its
        # own colour up to ON while it is being bled. Only one cell balances at a time
        # (Cell Balance Max Cells = 1), so all four share one axis.
        self.p_bal = plot("Balancing", "")
        self.p_bal.setLabel("left", "Balancing")
        ax = self.p_bal.getAxis("left")
        ax.setTicks([[(0, "OFF"), (1, "ON")]])
        self.p_bal.setYRange(-0.25, 1.35, padding=0)
        self.p_bal.getViewBox().setMouseEnabled(y=False)       # zoom/pan only in time
        self.p_bal.getViewBox().enableAutoRange(axis=pg.ViewBox.YAxis, enable=False)
        self.c_bal_base = self.p_bal.plot(pen=pg.mkPen("#5c6470", width=2))
        self.c_bal = [self.p_bal.plot(pen=pg.mkPen(CELL_COLORS[i], width=3), name=f"Cell {i + 1}")
                      for i in range(P.NUM_CELLS)]
        tabs.addTab(self.p_bal, "Balancing")

        # Reset view: undo any pan (left-drag) / zoom (right-drag, wheel) and go back to
        # the default auto-scaling, following the newest data
        reset = QPushButton("Reset view")
        reset.setToolTip("Undo zoom and pan on the graphs and go back to the default view")
        reset.clicked.connect(self._reset_graph_view)
        tabs.setCornerWidget(reset, Qt.TopRightCorner)

        def limit_line(plot):
            ln = pg.InfiniteLine(angle=0, pen=pg.mkPen(BAD, width=1, style=Qt.DashLine))
            plot.addItem(ln, ignoreBounds=True)
            return ln
        self.ln_ov, self.ln_uv = limit_line(self.p_cells), limit_line(self.p_cells)
        self.ln_ichg, self.ln_idsg = limit_line(self.p_pack), limit_line(self.p_pack)
        self.ov_spin.valueChanged.connect(self._update_limit_lines)
        self.uv_spin.valueChanged.connect(self._update_limit_lines)
        QTimer.singleShot(0, self._update_limit_lines)
        return tabs

    def _reset_graph_view(self):
        bal_vb = self.p_bal.getViewBox()
        bal_vb.autoRange(); bal_vb.enableAutoRange(axis=pg.ViewBox.XAxis, enable=True)
        self.p_bal.setYRange(-0.25, 1.35, padding=0)                 # fixed OFF/ON axis
        for vb in (self.p_cells.getViewBox(), self.p_pack.getViewBox()):
            vb.autoRange()                                               # snap to all data now
            vb.enableAutoRange(axis=pg.ViewBox.XYAxes, enable=True)      # ...and keep following it
        # pack-voltage axis: shares time with the current plot, so only its volts axis resets
        self.vb2.enableAutoRange(axis=pg.ViewBox.YAxis, enable=True)

    def _update_limit_lines(self):
        if not hasattr(self, "ln_ov"):
            return
        self.ln_ov.setValue(self.ov_spin.value()); self.ln_uv.setValue(self.uv_spin.value())
        self.ln_ichg.setValue(self.i_chg.value()); self.ln_idsg.setValue(-self.i_dsg.value())

    # ------------------------------------------------------------- connection
    def _src_changed(self, idx):
        QTimer.singleShot(0, self._fit_data)
        for w in self.can_widgets:
            w.setVisible(idx == 2)
        for w in self.replay_widgets:
            w.setVisible(idx == 1)

    def _choose_replay(self):
        start = os.path.join(os.path.dirname(os.path.abspath(__file__)), "test_data")
        path, _ = QFileDialog.getOpenFileName(self, "Choose a recording", start, "CSV (*.csv)")
        if path:
            self.replay_path = path
            self.file_btn.setText(os.path.basename(path))
        return bool(path)

    def _speed_changed(self, text):
        if isinstance(self.source, ReplaySource):
            self.source.speed = float(text.rstrip("×"))

    def _on_progress(self, pos, length):
        fmt = lambda s: f"{int(s) // 60}:{int(s) % 60:02d}"
        self._replay_pos = f"Replay {os.path.basename(self.replay_path)}  {fmt(pos)} / {fmt(length)}"

    def _toggle_connect(self, checked):
        if checked:
            if self.src_combo.currentIndex() == 0:
                self.source = SimSource()
            elif self.src_combo.currentIndex() == 1:
                if not self.replay_path and not self._choose_replay():
                    self.connect_btn.setChecked(False)
                    return
                self.source = ReplaySource(self.replay_path, float(self.speed_combo.currentText().rstrip("×")))
                self.source.progress.connect(self._on_progress)
                self._replay_pos = ""
                self._reset_view()
            else:
                self.source = CanSource(self.if_combo.currentText(), self.ch_edit.text(),
                                        int(self.br_combo.currentText()))
            if isinstance(self.source, CanSource):
                self.source.frame.connect(self._on_frame)
                self._set_temp_names(TEMP_NAMES_BOARD)
            else:
                self.source.data.connect(self._on_data)
                board_log = isinstance(self.source, ReplaySource) and self._is_board_log(self.replay_path)
                self._set_temp_names(TEMP_NAMES_BOARD if board_log else TEMP_NAMES)
            self._cycle = 0
            self._pack_no_102 = 0
            self.source.error.connect(self._on_error)
            src = self.source
            src.finished.connect(lambda: self._on_source_finished(src))
            self.source.start()
            self.connect_btn.setText("Disconnect")
            self.src_combo.setEnabled(False)
            self.statusBar().showMessage("Connecting...")
        else:
            self._disconnect()

    def _reset_view(self):
        for d in self.hist.values():
            d.clear()
        self.latest = {}
        self.t_start = time.time()
        self.prev_faults = 0
        for bit in list(self.toasts):
            self._remove_toast(bit)

    def _disconnect(self):
        if self.source:
            self.source.stop()
            self.source = None
        self.connect_btn.setChecked(False)
        self.connect_btn.setText("Connect")
        self.src_combo.setEnabled(True)
        self.statusBar().showMessage("Disconnected")

    def _on_source_finished(self, src):
        # ignore late signals from a source that was already replaced
        if src is self.source and self.connect_btn.isChecked():
            self._disconnect()

    def _on_error(self, msg):
        self.statusBar().showMessage(msg)

    def _on_frame(self, arb_id, data):
        """Raw CAN frame from the board (layout: protocol.py / can_bms.c)."""
        d = P.decode(arb_id, data)
        if d is None:
            return
        self.frames += 1
        temps = list(self.latest.get("temps_c") or [None] * P.NUM_TEMPS)
        if "temp_die" in d:                 # 0x101: T1 = BQ76952 die
            temps[0] = d.pop("temp_die")
        if "temp_ext" in d:                 # 0x102: T2..T4 = TS1..TS3
            temps[1:4] = d.pop("temp_ext")
        d["temps_c"] = temps
        self.latest.update(d)
        # The last frame of each firmware cycle is the heartbeat: 0x102 on current
        # firmware, 0x101 on older firmware that never sends 0x102. Old firmware is
        # recognised when two 0x101 frames arrive with no 0x102 between them.
        old_fw_end = False
        if arb_id == P.ID_SOC_TEMPS:
            self._pack_no_102 = 0
        elif arb_id == P.ID_PACK:
            self._pack_no_102 = getattr(self, "_pack_no_102", 0) + 1
            old_fw_end = self._pack_no_102 >= 2
        if arb_id == P.ID_SOC_TEMPS or old_fw_end:
            self._cycle += 1
            self.latest["heartbeat"] = self._cycle & 0xFF
            self._cycle_done()

    def _on_data(self, d):
        """One complete reading from the simulator or a replay."""
        self.frames += 1
        self.latest.update(d)
        self._cycle_done()

    def _cycle_done(self):
        self.last_hb_time = time.time()
        self._append_history()
        self._log_row()

    @staticmethod
    def _is_board_log(path):
        """True if the log was recorded from the real board.

        The board sends temperatures as whole degrees (int8 on CAN). Older firmware sent only
        T1, so T2..T4 are empty. The simulator's temperatures have decimals.
        """
        try:
            with open(path, newline="") as fh:
                rows = csv.DictReader(fh)
                vals = []
                for n, row in enumerate(rows):
                    if n >= 20:
                        break
                    vals += [row.get(f"temp{i}_C") or "" for i in (1, 2, 3, 4)]
            vals = [float(v) for v in vals if v.strip()]
            return bool(vals) and all(v == int(v) for v in vals)
        except Exception:  # noqa: BLE001
            return False

    def _set_temp_names(self, names):
        self.temp_names = names
        for st, n in zip(self.temp_stats, names):
            st.findChild(QLabel, "cap").setText(n)

    def _append_history(self):
        L = self.latest
        if "cell_v" not in L or "pack_v" not in L:
            return
        h = self.hist
        h["t"].append(time.time() - self.t_start)
        for i in range(P.NUM_CELLS):
            h[f"c{i}"].append(L["cell_v"][i])
        h["pack_v"].append(L["pack_v"])
        h["current"].append(L["current_a"])
        h["bal"].append(int(L.get("balance_mask", 0)) & 0x0F)
        nan = float("nan")
        h["soc_ic"].append(nan if L.get("soc_ic") is None else L["soc_ic"])
        h["soc_mcu"].append(nan if L.get("soc_mcu") is None else L["soc_mcu"])
        temps = L.get("temps_c", [None] * P.NUM_TEMPS)
        for i in range(P.NUM_TEMPS):
            h[f"t{i}"].append(float("nan") if temps[i] is None else temps[i])

    def _refresh(self):
        L = self.latest
        # link status
        age = time.time() - self.last_hb_time
        if self.source and age < LINK_TIMEOUT_S:
            self.link_lamp.setStyleSheet(lamp(OK))
            self.link_lbl.setText(f"Link OK  (hb {L.get('heartbeat', 0)}, {self.frames} frames)")
            msg = getattr(self, "_replay_pos", "") if isinstance(self.source, ReplaySource) else "Connected"
            self.statusBar().showMessage(msg + (" - logging" if self.log_writer else ""))
        elif self.source:
            self.link_lamp.setStyleSheet(lamp(BAD))
            self.link_lbl.setText("No heartbeat")
        else:
            self.link_lamp.setStyleSheet(lamp("#555"))
            self.link_lbl.setText("No link")

        if "cell_v" in L:
            cells = L["cell_v"]
            uv, ov, dv = self.uv_spin.value(), self.ov_spin.value(), self.dv_spin.value() / 1000
            vmin, vmax = min(cells), max(cells)
            mask = L.get("balance_mask", 0)
            for i, v in enumerate(cells):
                color = BAD if (v > ov or v < uv) else OK
                self.cell_bars[i].setValue(int(v * 1000))
                self.cell_bars[i].setStyleSheet(f"QProgressBar::chunk {{ background:{color}; border-radius:3px; }}")
                tag = " ▲" if v == vmax else (" ▼" if v == vmin else "  ")
                self.cell_lbls[i].setText(f"{v:.3f} V{tag}")
                self.bal_lamps[i].setStyleSheet(small_lamp(BAL if mask & (1 << i) else "#555"))
            delta = vmax - vmin
            dcol = BAD if delta > dv else "#9aa4b2"
            self.cell_stats.setText(f"min {vmin:.3f} V | max {vmax:.3f} V | "
                                    f"<span style='color:{dcol}'>Δ {delta * 1000:.0f} mV</span>")

        if "pack_v" in L:
            v, i = L["pack_v"], L["current_a"]
            self.s_pack_v.set(f"{v:.2f}")
            over_i = i > self.i_chg.value() or -i > self.i_dsg.value()
            self.s_current.set(f"{i:+.2f}", BAD if over_i else (GREEN if i > 0.01 else YELLOW if i < -0.01 else None))
            self.s_power.set(f"{v * i:+.1f}")
            for st, key in ((self.s_soc_ic, "soc_ic"), (self.s_soc_mcu, "soc_mcu")):
                v = L.get(key)
                st.set("n/a", "#666") if v is None else st.set(f"{v:.1f}")

        if "temps_c" in L:
            for s, t in zip(self.temp_stats, L["temps_c"]):
                if t is None:
                    s.set("n/a", "#666")
                else:
                    s.set(f"{t:.1f}", BAD if (t > self.temp_hi.value() or t < self.temp_lo.value()) else None)

        if "state" in L:
            st = L["state"]
            self.s_state.set(st, {"FAULT": BAD, "CHARGING": GREEN,
                                  "DISCHARGING": YELLOW, "BALANCING": BAL}.get(st))
            self.chg_lamp.setStyleSheet(small_lamp(OK if L["chg_fet"] else BAD))
            self.dsg_lamp.setStyleSheet(small_lamp(OK if L["dsg_fet"] else BAD))
            for bit, l in self.fault_lamps.items():
                l.setStyleSheet(small_lamp(BAD if L["faults"] & (1 << bit) else OK))
                self.guide_lamps[bit].setStyleSheet(lamp(BAD if L["faults"] & (1 << bit) else OK))
            new, gone = L["faults"] & ~self.prev_faults, self.prev_faults & ~L["faults"]
            for bit in P.FAULT_BITS:
                if new & (1 << bit):
                    self._show_toast(bit)
                if gone & (1 << bit):
                    self._remove_toast(bit)
            self.prev_faults = L["faults"]

        self._update_warnings()
        self._update_plots()

    def _update_warnings(self):
        L, w = self.latest, []
        ov, uv, dv = self.ov_spin.value(), self.uv_spin.value(), self.dv_spin.value()
        if "cell_v" in L:
            cells = L["cell_v"]
            for n, v in enumerate(cells):
                if v > ov:
                    w.append((f"Cell {n + 1} high", f"{v:.3f} V > {ov:.2f} V. Stop charging, check balancing."))
                if v < uv:
                    w.append((f"Cell {n + 1} low", f"{v:.3f} V < {uv:.2f} V. Reduce load and recharge."))
            spread = (max(cells) - min(cells)) * 1000
            if spread > dv:
                w.append(("Cells imbalanced", f"{spread:.0f} mV > {dv:.0f} mV. Let balancing run."))
        if "current_a" in L:
            i, ic, idg = L["current_a"], self.i_chg.value(), self.i_dsg.value()
            if i > ic:
                w.append(("Charge current high", f"{i:.2f} A > {ic:g} A. Reduce charger current."))
            if -i > idg:
                w.append(("Discharge current high", f"{-i:.2f} A > {idg:g} A. Reduce the load."))
        th, tl = self.temp_hi.value(), self.temp_lo.value()
        names = [n.replace(" · ", " ") for n in getattr(self, "temp_names", TEMP_NAMES)]
        for n, t in enumerate(L.get("temps_c", [])):
            if t is None:
                continue
            if t > th:
                w.append((f"{names[n]} hot", f"{t:.1f} °C > {th:g} °C. Reduce current or cool it."))
            if t < tl:
                w.append((f"{names[n]} cold", f"{t:.1f} °C < {tl:g} °C. Don't charge until warm."))
        self._set_warnings(w)

    def _update_plots(self):
        h = self.hist
        if not h["t"]:
            return
        t = list(h["t"])
        for i in range(P.NUM_CELLS):
            self.c_cells[i].setData(t, list(h[f"c{i}"]))
        self.c_current.setData(t, list(h["current"]))
        self.c_packv.setData(t, list(h["pack_v"]))
        self._update_balance_plot(t, list(h["bal"]))

    def _update_balance_plot(self, t, masks):
        """Turn the per-sample balancing mask into ON pulses per cell (rising edge at the
        first ON sample, falling edge at the first OFF sample)."""
        if not t:
            return
        self.c_bal_base.setData([t[0], t[-1]], [0, 0])
        nan = float("nan")
        for c in range(P.NUM_CELLS):
            bit = 1 << c
            xs, ys = [], []
            on_since = None
            for ti, m in zip(t, masks):
                if m & bit and on_since is None:
                    on_since = ti
                elif not m & bit and on_since is not None:
                    xs += [on_since, on_since, ti, ti, ti]; ys += [0, 1, 1, 0, nan]
                    on_since = None
            if on_since is not None:                     # still balancing now
                xs += [on_since, on_since, t[-1]]; ys += [0, 1, 1]
            self.c_bal[c].setData(xs, ys, connect="finite")

    # ---------------------------------------------------------------- logging
    def _toggle_log(self, checked):
        if checked:
            default = f"bms_log_{datetime.now():%Y%m%d_%H%M%S}.csv"
            path, _ = QFileDialog.getSaveFileName(self, "Save log", default, "CSV (*.csv)")
            if not path:
                self.log_btn.setChecked(False)
                return
            self.log_file = open(path, "w", newline="")
            self.log_writer = csv.writer(self.log_file)
            self.log_writer.writerow(
                ["timestamp", "t_s"] + [f"cell{i + 1}_V" for i in range(P.NUM_CELLS)] +
                ["pack_V", "current_A", "soc_ic_pct", "soc_mcu_pct"] +
                [f"temp{i + 1}_C" for i in range(P.NUM_TEMPS)] +
                ["state", "faults_hex", "balance_mask", "chg_fet", "dsg_fet"])
            self.log_btn.setText("Stop logging")
        else:
            if self.log_file:
                self.log_file.close()
            self.log_file = self.log_writer = None
            self.log_btn.setText("Start logging")

    def _log_row(self):
        if not self.log_writer:
            return
        L = self.latest
        if "cell_v" not in L or "pack_v" not in L:
            return
        temps = L.get("temps_c", [None] * P.NUM_TEMPS)
        self.log_writer.writerow(
            [datetime.now().isoformat(timespec="milliseconds"), f"{time.time() - self.t_start:.2f}"] +
            [f"{v:.4f}" for v in L["cell_v"]] +
            [f"{L['pack_v']:.3f}", f"{L['current_a']:.3f}", "" if L.get("soc_ic") is None else f"{L['soc_ic']:.2f}",
             "" if L.get("soc_mcu") is None else f"{L['soc_mcu']:.2f}"] +
            ["" if t is None else f"{t:.1f}" for t in temps] +
            [L.get("state", ""), f"0x{L.get('faults', 0):04X}", L.get("balance_mask", 0),
             int(L.get("chg_fet", 0)), int(L.get("dsg_fet", 0))])

    def closeEvent(self, e):
        if self.source:
            self.source.stop()
        if self.log_file:
            self.log_file.close()
        super().closeEvent(e)


if __name__ == "__main__":
    app = QApplication(sys.argv)
    load_fonts(app)
    app.setStyleSheet(STYLE)
    w = MainWindow()
    w.show()
    sys.exit(app.exec())
