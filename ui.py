"""PyQt6 UI for the SH2 Remake Ending Tracker."""
from __future__ import annotations

import os

from PyQt6.QtCore import Qt, QTimer
from PyQt6.QtGui import QColor, QFont, QIcon
from PyQt6.QtWidgets import (
    QApplication, QCheckBox, QFileDialog, QFrame, QGridLayout, QHBoxLayout,
    QHeaderView, QLabel, QLineEdit, QMainWindow, QMessageBox, QPlainTextEdit,
    QProgressBar, QPushButton, QScrollArea, QSplitter, QTabWidget,
    QTableWidget, QTableWidgetItem, QVBoxLayout, QWidget,
)

import parser as gvas
import scoring
from main import resource_path, set_windows_app_id
from scoring import ENDINGS, LEAVE, MARIA, WATER, INFO_PROPS, ENDING_KEYS

COLORS = {LEAVE: "#6fa8dc", MARIA: "#e06c8b", WATER: "#4fc3b0", "Penalty": "#e0a030", "Neutral": "#6b7078"}

QSS = """
* { font-family: 'Segoe UI'; font-size: 10pt; color: #d6d9dc; }
QMainWindow, QWidget#root { background: #17191c; }
QFrame#card { background: #22262a; border: 1px solid #343a40; border-radius: 8px; }
QFrame#banner { background: qlineargradient(x1:0,y1:0,x2:1,y2:1, stop:0 #2a2e33, stop:1 #1d2024);
                border: 1px solid #3c434a; border-radius: 10px; }
QLabel#h1 { font-size: 20pt; font-weight: 600; color: #f1f3f4; }
QLabel#h2 { font-size: 11pt; font-weight: 600; color: #aeb4ba; letter-spacing: 1px; }
QLabel#muted { color: #8b9299; }
QPushButton { background: #2c3237; border: 1px solid #424950; border-radius: 5px; padding: 6px 14px; }
QPushButton:hover { background: #373e44; border-color: #6b747c; }
QPushButton:disabled { color: #5b6168; }
QTabWidget::pane { border: 1px solid #343a40; border-radius: 6px; top: -1px; }
QTabBar::tab { background: #1f2327; padding: 8px 18px; border: 1px solid #343a40; border-bottom: none;
               border-top-left-radius: 6px; border-top-right-radius: 6px; margin-right: 2px; }
QTabBar::tab:selected { background: #2b3036; color: #fff; }
QLineEdit, QPlainTextEdit, QTableWidget { background: #1c1f23; border: 1px solid #343a40; border-radius: 5px;
                                          selection-background-color: #3d5a73; gridline-color: #2a2f34; }
QLineEdit { padding: 6px; }
QHeaderView::section { background: #262b30; border: none; padding: 5px; color: #aeb4ba; }
QProgressBar { background: #15171a; border: 1px solid #343a40; border-radius: 5px; height: 12px; text-align: center; }
QToolTip { background: #2b3036; color: #fff; border: 1px solid #555; padding: 6px; }
QScrollArea { border: none; background: transparent; }
QCheckBox::indicator { width: 16px; height: 16px; }
"""


def badge_text(deltas: dict) -> list:
    out = []
    for e in ENDINGS:
        d = deltas.get(e, 0)
        if d:
            out.append((f"{e} {d:+d}", COLORS["Penalty"] if d < 0 else COLORS[e]))
    return out or [("Neutral", COLORS["Neutral"])]


def make_badge(text, color):
    lb = QLabel(text)
    lb.setAlignment(Qt.AlignmentFlag.AlignCenter)
    lb.setStyleSheet(f"background:{color}22; color:{color}; border:1px solid {color}; border-radius:9px;"
                     "padding:2px 10px; font-weight:600;")
    return lb


class ScoreCard(QFrame):
    def __init__(self, ending):
        super().__init__()
        self.ending = ending
        self.setObjectName("card")
        lay = QVBoxLayout(self)
        self.title = QLabel(ending.upper()); self.title.setObjectName("h2")
        self.score = QLabel("0"); self.score.setStyleSheet(f"font-size:30pt;font-weight:700;color:{COLORS[ending]};")
        self.bar = QProgressBar(); self.bar.setTextVisible(False); self.bar.setRange(0, 20)
        self.bar.setStyleSheet(f"QProgressBar::chunk{{background:{COLORS[ending]};border-radius:4px;}}")
        self.note = QLabel(""); self.note.setObjectName("muted")
        for w in (self.title, self.score, self.bar, self.note):
            lay.addWidget(w)

    def update_score(self, total, base, is_winner):
        self.score.setText(str(total))
        self.bar.setValue(max(0, min(20, total)))
        self.note.setText(f"base {base}  ({total - base:+d})")
        c = COLORS[self.ending]
        self.setStyleSheet(f"QFrame#card{{border:2px solid {c};}}" if is_winner else "")


class StatsTab(QWidget):
    def __init__(self):
        super().__init__()
        outer = QVBoxLayout(self)
        outer.setContentsMargins(0, 0, 0, 0)
        scroll = QScrollArea(); scroll.setWidgetResizable(True)
        outer.addWidget(scroll)
        body = QWidget(); scroll.setWidget(body)
        self.lay = QVBoxLayout(body)
        self.grids = {}
        for key, title in (("counter", "PLAYTHROUGH COUNTERS (LIVE PROGRESS)"), ("story", "STORY & PUZZLE DECISIONS")):
            h = QLabel(title); h.setObjectName("h2")
            self.lay.addWidget(h)
            frame = QFrame(); frame.setObjectName("card")
            g = QGridLayout(frame); g.setColumnStretch(0, 3); g.setColumnStretch(1, 2); g.setColumnStretch(2, 2); g.setColumnStretch(3, 3)
            self.grids[key] = g
            self.lay.addWidget(frame)
        self.lay.addWidget(QLabel("INFORMATIONAL (NO SCORE IMPACT)", objectName="h2"))
        self.info_frame = QFrame(); self.info_frame.setObjectName("card")
        self.info_grid = QGridLayout(self.info_frame)
        self.lay.addWidget(self.info_frame)
        self.lay.addStretch()

    @staticmethod
    def _clear(grid):
        while grid.count():
            w = grid.takeAt(0).widget()
            if w:
                w.deleteLater()

    def populate(self, result, info: dict):
        for g in list(self.grids.values()) + [self.info_grid]:
            self._clear(g)
        rows = {"counter": 0, "story": 0}
        for key, g in self.grids.items():
            for c, t in enumerate(("Factor", "Value", "Impact", "Rule")):
                lb = QLabel(t); lb.setObjectName("muted"); g.addWidget(lb, 0, c)
            rows[key] = 1
        for fr in result.results:
            f = fr.factor
            g = self.grids[f.group]; r = rows[f.group]; rows[f.group] += 1
            name = QLabel(f"<b>{f.name}</b><br><span style='color:#8b9299;font-size:8pt'>{f.prop}</span>")
            tip = f"{f.description}\n\nRule: {f.threshold_text}"
            name.setToolTip(tip)
            val = QLabel(fr.display_value)
            val.setStyleSheet("font-weight:600;" + ("color:#8b9299;" if not fr.present else ""))
            val.setToolTip(tip)
            if fr.present and f.kind == "number" and f.target:
                try:
                    pct = int(min(100, max(0, float(fr.raw) / f.target * 100)))
                    val.setText(f"{fr.display_value}  ({pct}%)")
                except (TypeError, ValueError):
                    pass
            bw = QWidget(); bl = QHBoxLayout(bw); bl.setContentsMargins(0, 0, 0, 0)
            if fr.present:
                for t, c in badge_text(fr.deltas):
                    bl.addWidget(make_badge(t, c))
            else:
                bl.addWidget(make_badge("Neutral", COLORS["Neutral"]))
            bl.addStretch()
            rule = QLabel(f.threshold_text); rule.setObjectName("muted"); rule.setWordWrap(True)
            rule.setToolTip(tip)
            for c, w in enumerate((name, val, bw, rule)):
                g.addWidget(w, r, c)
        for i, k in enumerate(INFO_PROPS):
            v = info.get(k)
            txt = scoring.NOT_TRIGGERED if v is None else (", ".join(map(str, v)) or "(none seen yet)" if isinstance(v, list) else str(v))
            self.info_grid.addWidget(QLabel(f"<b>{k}</b>"), i, 0)
            self.info_grid.addWidget(QLabel(txt or "(empty)"), i, 1)
        self.info_grid.setColumnStretch(1, 1)


class DebugTab(QWidget):
    def __init__(self):
        super().__init__()
        self.save = None
        lay = QVBoxLayout(self)
        split = QSplitter(Qt.Orientation.Vertical)
        lay.addWidget(split)
        self.header_box = QPlainTextEdit(); self.header_box.setReadOnly(True)
        self.header_box.setFont(QFont("Consolas", 9))
        split.addWidget(self._wrap("GVAS header / parse diagnostics", self.header_box))
        self.hits = QTableWidget(0, 6)
        self.hits.setHorizontalHeaderLabels(["Key", "Offset", "Enc", "Decoded type", "Decoded value", "Hex context (-16..+64)"])
        self.hits.horizontalHeader().setSectionResizeMode(5, QHeaderView.ResizeMode.Stretch)
        self.hits.setEditTriggers(QTableWidget.EditTrigger.NoEditTriggers)
        split.addWidget(self._wrap("Matched ending-related keys (fallback scanner)", self.hits))
        self.search = QLineEdit(); self.search.setPlaceholderText("Filter all strings / properties in the save (e.g. Coin, Egg, EEnding)...")
        self.search.textChanged.connect(self.refresh_strings)
        self.table = QTableWidget(0, 4)
        self.table.setHorizontalHeaderLabels(["Source", "Offset", "Type", "Text / Value"])
        self.table.horizontalHeader().setSectionResizeMode(3, QHeaderView.ResizeMode.Stretch)
        self.table.setEditTriggers(QTableWidget.EditTrigger.NoEditTriggers)
        box = QWidget(); bl = QVBoxLayout(box); bl.setContentsMargins(0, 0, 0, 0)
        bl.addWidget(self.search); bl.addWidget(self.table)
        self.count = QLabel(""); self.count.setObjectName("muted"); bl.addWidget(self.count)
        split.addWidget(self._wrap("All strings & properties", box))
        split.setSizes([180, 220, 320])

    @staticmethod
    def _wrap(title, w):
        c = QWidget(); l = QVBoxLayout(c); l.setContentsMargins(0, 0, 0, 0)
        l.addWidget(QLabel(title, objectName="h2")); l.addWidget(w)
        return c

    def show_save(self, ps):
        self.save = ps
        lines = [f"File: {ps.path}", f"File size: {ps.size} bytes   Container: {ps.container}",
                 f"Decoded data length: {ps.data_len}", ""]
        for k, v in ps.header.items():
            if k == "CustomVersions":
                lines.append(f"CustomVersions: {len(v)} entries")
            else:
                lines.append(f"{k}: {v}")
        for k, v in ps.meta.items():
            lines.append(f"[container] {k}: {v}")
        if ps.extras:
            lines.append(f"[UcaSave.sav] ending flags: {ps.extras}")
        lines.append(f"Parsed properties (recursive): {len(ps.props)}")
        for n in ps.slot_notes:
            lines.append(f"[EndingsComponent] {n}")
        if ps.parse_errors:
            lines += ["", "Parse warnings (fallback scanner used where needed):"] + [f"  - {e}" for e in ps.parse_errors[:50]]
        self.header_box.setPlainText("\n".join(lines))
        self.hits.setRowCount(len(ps.hits))
        for i, h in enumerate(ps.hits):
            d = h.decoded
            vals = [h.key, f"0x{h.offset:X}", h.encoding, d.type if d else "?", repr(gvas.simplify(d.value)) if d else "(not decodable)", h.hex_context]
            for c, t in enumerate(vals):
                it = QTableWidgetItem(t)
                it.setFont(QFont("Consolas", 9))
                self.hits.setItem(i, c, it)
        self.hits.resizeColumnsToContents()
        self.hits.horizontalHeader().setSectionResizeMode(5, QHeaderView.ResizeMode.Stretch)
        self.refresh_strings()

    def refresh_strings(self):
        ps = self.save
        if not ps:
            return
        q = self.search.text().strip().lower()
        rows = []
        for p in ps.props:
            txt = f"{p.path + '/' if p.path else ''}{p.name} = {gvas.simplify(p.value)!r}" + (f"  [{p.extra}]" if p.extra else "")
            if not q or q in txt.lower():
                rows.append(("property", f"0x{p.offset:X}", p.type, txt))
        for off, enc, s in ps.strings:
            if not q or q in s.lower():
                rows.append(("string", f"0x{off:X}", enc, s))
        total = len(rows)
        rows = rows[:3000]
        self.table.setRowCount(len(rows))
        for i, row in enumerate(rows):
            for c, t in enumerate(row):
                self.table.setItem(i, c, QTableWidgetItem(t))
        self.table.resizeColumnsToContents()
        self.table.horizontalHeader().setSectionResizeMode(3, QHeaderView.ResizeMode.Stretch)
        self.count.setText(f"{total} matches" + (" (showing first 3000, refine the filter)" if total > 3000 else ""))


class MainWindow(QMainWindow):
    def __init__(self):
        super().__init__()
        self.setWindowTitle("SH2 Remake Ending Tracker")
        ico = resource_path("icon.ico")
        if os.path.isfile(ico):
            self.setWindowIcon(QIcon(ico))
        self.resize(1100, 820)
        self.setAcceptDrops(True)
        self.path = None
        self.last_sig = None
        root = QWidget(); root.setObjectName("root"); self.setCentralWidget(root)
        lay = QVBoxLayout(root)

        bar = QHBoxLayout()
        self.btn_open = QPushButton("Open .sav…"); self.btn_quick = QPushButton("Quick-browse latest")
        self.btn_reload = QPushButton("Reload"); self.btn_reload.setEnabled(False)
        self.chk_watch = QCheckBox("Auto-Watch File")
        for w in (self.btn_open, self.btn_quick, self.btn_reload, self.chk_watch):
            bar.addWidget(w)
        self.path_lbl = QLabel("No file loaded — drop a .sav file here"); self.path_lbl.setObjectName("muted")
        bar.addWidget(self.path_lbl, 1)
        lay.addLayout(bar)

        banner = QFrame(); banner.setObjectName("banner")
        bl = QVBoxLayout(banner)
        cap = QLabel("CURRENT PROJECTED ENDING"); cap.setObjectName("h2")
        self.ending_lbl = QLabel("—"); self.ending_lbl.setObjectName("h1")
        self.sub_lbl = QLabel("Load a save file to begin."); self.sub_lbl.setObjectName("muted")
        bl.addWidget(cap); bl.addWidget(self.ending_lbl); bl.addWidget(self.sub_lbl)
        cards = QHBoxLayout()
        self.cards = {e: ScoreCard(e) for e in ENDINGS}
        for e in ENDINGS:
            cards.addWidget(self.cards[e])
        bl.addLayout(cards)
        lay.addWidget(banner)

        self.tabs = QTabWidget()
        self.stats = StatsTab(); self.debug = DebugTab()
        self.tabs.addTab(self.stats, "Statistics")
        self.tabs.addTab(self.debug, "Raw Inspector / Debug")
        lay.addWidget(self.tabs, 1)
        self.status = self.statusBar()

        self.btn_open.clicked.connect(self.open_dialog)
        self.btn_quick.clicked.connect(self.quick_browse)
        self.btn_reload.clicked.connect(lambda: self.load(self.path))
        self.timer = QTimer(self); self.timer.setInterval(1500)
        self.timer.timeout.connect(self.poll)
        self.chk_watch.toggled.connect(lambda on: self.timer.start() if on else self.timer.stop())
        self.stats.populate(scoring.calculate({}), {})

    # ---- input
    def dragEnterEvent(self, e):
        if e.mimeData().hasUrls():
            e.acceptProposedAction()

    def dropEvent(self, e):
        for u in e.mimeData().urls():
            p = u.toLocalFile()
            if p:
                self.load(p)
                break

    @staticmethod
    def save_root():
        return os.path.join(os.environ.get("LOCALAPPDATA", ""), "SilentHill2", "Saved", "SaveGames")

    def open_dialog(self):
        root = self.save_root()
        start = os.path.dirname(self.path) if self.path else (root if os.path.isdir(root) else "")
        p, _ = QFileDialog.getOpenFileName(self, "Select save file", start, "Save files (*.sav);;All files (*)")
        if p:
            self.load(p)

    def quick_browse(self):
        root = self.save_root()
        if not os.path.isdir(root):
            QMessageBox.information(self, "Save folder not found",
                                    f"Could not find:\n{root}\n\nUse “Open .sav…” to pick a file manually.")
            return
        found = []
        for d, _, files in os.walk(root):
            for f in files:
                if f.lower().endswith(".sav"):
                    fp = os.path.join(d, f)
                    try:
                        found.append((os.path.getmtime(fp), fp))
                    except OSError:
                        pass
        if not found:
            QMessageBox.information(self, "No saves found", f"No .sav files under:\n{root}")
            return
        slot_saves = [x for x in found if os.path.basename(x[1]).lower().startswith("savegamedata")]
        found = slot_saves or found   # prefer real slot saves over profile/achievement files
        found.sort(reverse=True)
        self.load(found[0][1])
        self.status.showMessage(f"Loaded newest of {len(found)} save(s) found.", 6000)

    # ---- loading
    def poll(self):
        if not self.path:
            return
        try:
            st = os.stat(self.path)
        except OSError:
            return
        sig = (st.st_mtime_ns, st.st_size)
        if sig != self.last_sig:
            QTimer.singleShot(400, lambda: self.load(self.path, quiet=True))  # let the game finish writing

    def load(self, path, quiet=False):
        try:
            ps = gvas.load_save(path, ENDING_KEYS)
        except gvas.SaveError as e:
            if quiet:
                self.status.showMessage(f"Auto-watch: {str(e).splitlines()[0]} (will retry)", 5000)
            else:
                QMessageBox.warning(self, "Cannot load save", str(e))
            return
        except Exception as e:  # noqa
            QMessageBox.critical(self, "Unexpected error", f"{type(e).__name__}: {e}")
            return
        self.path = path
        try:
            st = os.stat(path); self.last_sig = (st.st_mtime_ns, st.st_size)
        except OSError:
            pass
        self.btn_reload.setEnabled(True)
        self.path_lbl.setText(os.path.basename(path))
        self.path_lbl.setToolTip(path)
        self.apply(ps)

    def apply(self, ps):
        vals = ps.values(ENDING_KEYS)
        seen = vals.get("AlreadySeenEndings")
        res = scoring.calculate(vals, seen)
        w = res.winner
        self.ending_lbl.setText(f"{w} Ending")
        self.ending_lbl.setStyleSheet(f"color:{COLORS[w]};")
        runner = res.ranking[1]
        if res.tie_break:
            how = ("unseen-ending preference" if scoring.seen_endings_set(seen) is not None else "default priority Leave > Maria > In Water")
            self.sub_lbl.setText(f"Tie-breaker win ({' / '.join(res.tied)} tied at {res.totals[w]}) via {how}. Gap to 2nd: 0 points.")
        else:
            self.sub_lbl.setText(f"Leads {runner} by {res.gap} point{'s' if res.gap != 1 else ''} "
                                 f"({res.totals[w]} vs {res.totals[runner]}).")
        for e in ENDINGS:
            self.cards[e].update_score(res.totals[e], scoring.BASE_POINTS[e], e == w)
        info = {k: vals.get(k) for k in INFO_PROPS}
        self.stats.populate(res, info)
        self.debug.show_save(ps)
        n_found = sum(1 for r in res.results if r.present)
        sp = ps.meta.get("SavePoint")
        msg = f"Loaded {os.path.basename(ps.path)}{' @ ' + sp if sp else ''} — {n_found}/{len(res.results)} tracked factors found."
        if n_found == 0:
            msg = ("No ending data in this file - select a slot save such as SaveGameData_N.sav "
                   "(PlayerProfile/PersistentData/UcaSave contain none).")
        elif any("not mapped" in n for n in ps.slot_notes):
            msg += "  (some ending slots hold values that are not mapped - see Raw Inspector)"
        elif ps.parse_errors:
            msg += "  (parser warnings: see Raw Inspector)"
        self.status.showMessage(msg)


def run():
    import sys
    set_windows_app_id()
    app = QApplication(sys.argv)
    ico = resource_path("icon.ico")
    if os.path.isfile(ico):
        app.setWindowIcon(QIcon(ico))
    app.setStyleSheet(QSS)
    win = MainWindow(); win.show()
    if len(sys.argv) > 1 and os.path.isfile(sys.argv[1]):
        win.load(sys.argv[1])
    sys.exit(app.exec())
