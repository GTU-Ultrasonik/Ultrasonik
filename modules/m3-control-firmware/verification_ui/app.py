"""Tk Verification Center for the existing M3 tools and recorded evidence."""
from __future__ import annotations

import argparse
import json
import os
import queue
import re
import subprocess
import sys
import tempfile
import threading
import time
import tkinter as tk
from pathlib import Path
from tkinter import messagebox, ttk

import custom
import graphs
import laboratory as lab
from verification import REQS, VIRTUAL_CONFIG, evidence_rows

ROOT = Path(__file__).resolve().parents[1]
REPORTS = ROOT / "reports"
GENERATED = REPORTS / "generated"
HIL = ROOT / "standins" / "hil"
HERE = Path(__file__).resolve().parent
BOARD_CONFIG = ROOT / "config" / "hil_config.json"
BG = "#eef2f7"
INK = "#162940"
MUTED = "#425772"
ACCENT = "#154a87"
RESULT_COLORS = {"PASS": "#126248", "FAIL": "#a72231", "FAILED EXECUTION": "#a72231",
                 "EXPLORATORY": ACCENT, "NOT RUN": MUTED}
FILE_TYPES = {".json", ".csv", ".png", ".md", ".xml", ".log"}


def evidence_files():
    if not REPORTS.exists():
        return []
    paths = (path for path in REPORTS.rglob("*") if path.suffix.lower() in FILE_TYPES
             and "verification_ui" not in path.relative_to(REPORTS).parts and path.is_file())
    return sorted(paths, key=lambda path: (-path.stat().st_mtime, str(path)))


def source_label(path):
    name = path.stem.lower()
    folders = path.relative_to(REPORTS).parts[:-1] if path.is_relative_to(REPORTS) else ()
    if "virtual" in name or any("_virtual_" in folder for folder in folders):
        return "Virtual board"
    if "_board" in name or "board_" in name or "_serial_" in name or any(folder.endswith("_board") for folder in folders):
        return "ESP32 HIL with simulated peripherals"
    return "Unidentified source"


def build_command(binary):
    core = ROOT / "src/core"
    sources = [ROOT / "standins/vboard/vboard.c", ROOT / "standins/vboard/vboard_core.c",
               *sorted((core / "contract").glob("*.c")),
               *sorted((core / "m3_core").glob("*.c"))]
    return ["gcc", "-O2", "-std=gnu11", "-I" + str(core / "contract"), "-I" + str(core / "m3_core"),
            *map(str, sources), "-lm", "-o", str(binary)]


def live_command(binary=None):
    argv = [sys.executable, str(HERE / "live_demo.py"), "--plot", "--manual-start"]
    if binary is not None:
        argv.extend(["--virtual", str(binary), "--config", str(VIRTUAL_CONFIG)])
    return argv


def run_live(virtual):
    env = {**os.environ, "PYTHONIOENCODING": "utf-8"}
    env.pop("MPLBACKEND", None)
    with tempfile.TemporaryDirectory(prefix="m3_live_") as folder, tempfile.TemporaryFile() as log:
        binary = Path(folder) / ("vboard.exe" if os.name == "nt" else "vboard")
        commands = [build_command(binary), live_command(binary)] if virtual else [live_command()]
        for command in commands:
            result = subprocess.run(command, cwd=ROOT, env=env, stdout=log, stderr=subprocess.STDOUT,
                                    creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            if result.returncode:
                log.seek(max(0, log.tell() - 1500))
                detail = log.read().decode("utf-8", errors="replace").strip().splitlines()
                return "\n".join(detail[-6:]) or f"Çıkış kodu {result.returncode}"
    return None


class ScrollPane(ttk.Frame):
    def __init__(self, parent):
        super().__init__(parent)
        self.canvas = tk.Canvas(self, background=BG, highlightthickness=0, takefocus=False)
        scrollbar = ttk.Scrollbar(self, command=self.canvas.yview)
        self.canvas.configure(yscrollcommand=scrollbar.set)
        scrollbar.pack(side="right", fill="y")
        self.canvas.pack(side="left", fill="both", expand=True)
        self.content = ttk.Frame(self.canvas, padding=(1, 0, 10, 0))
        self.window = self.canvas.create_window(0, 0, window=self.content, anchor="nw")
        self.content.bind("<Configure>", lambda _: self.canvas.configure(scrollregion=self.canvas.bbox("all")))
        self.canvas.bind("<Configure>", lambda event: self.canvas.itemconfigure(self.window, width=event.width))


def text_view(parent, mono=False, wrap="word"):
    frame = ttk.Frame(parent)
    frame.pack(fill="both", expand=True)
    text = tk.Text(frame, wrap=wrap, background="#ffffff", foreground=INK, relief="flat", borderwidth=0,
                   height=6, width=20, padx=14, pady=11, state="disabled",
                   font=("Consolas", 10) if mono else ("Segoe UI", 11))
    scroll = ttk.Scrollbar(frame, command=text.yview)
    text.configure(yscrollcommand=scroll.set)
    scroll.pack(side="right", fill="y")
    text.pack(fill="both", expand=True)
    text.tag_configure("heading", font=("Segoe UI", 12, "bold"), foreground=ACCENT, spacing1=9, spacing3=4)
    for verdict, color in RESULT_COLORS.items():
        text.tag_configure(verdict, foreground=color, font=("Segoe UI", 11, "bold"))
    return text


def write(widget, value, append=False):
    widget.configure(state="normal")
    if not append:
        widget.delete("1.0", "end")
    widget.insert("end", value)
    if append:
        widget.see("end")
    widget.configure(state="disabled")


class App(tk.Tk):
    def __init__(self):
        super().__init__()
        self.title("Ultrasonik | M3 Verification Center")
        self.geometry("1160x800")
        self.minsize(860, 580)
        self.configure(background=BG)
        self.setup_styles()
        self.protocol("WM_DELETE_WINDOW", self.close_app)
        self.events = queue.Queue()
        self.busy = False
        self.buttons = []
        self.latest = None
        self.files = []
        self.figure = None
        self.canvas = None
        self.current = None

        head = ttk.Frame(self, style="Header.TFrame", padding=(22, 13))
        head.pack(fill="x")
        ttk.Label(head, text="M3 Verification Center", style="Header.TLabel").pack(anchor="w")
        ttk.Label(head, text="GTU Ultrasonik  /  Control Firmware", style="HeaderSub.TLabel").pack(anchor="w")
        footer = ttk.Frame(self, padding=(20, 6))
        footer.pack(side="bottom", fill="x")
        self.status = tk.StringVar(value="Ready")
        ttk.Label(footer, textvariable=self.status, style="Status.TLabel").pack(side="left", fill="x", expand=True)
        self.progress = ttk.Progressbar(footer, mode="indeterminate", length=135)
        self.progress.pack(side="right")

        self.tabs = ttk.Notebook(self)
        self.tabs.pack(fill="both", expand=True, padx=16, pady=(12, 0))
        self.live_tab, self.lab_tab, self.req_tab, self.ev_tab, self.log_tab = (
            ttk.Frame(self.tabs, padding=14) for _ in range(5)
        )
        for tab, label in zip((self.live_tab, self.lab_tab, self.req_tab, self.ev_tab, self.log_tab),
                              ("Live Control", "Test Laboratory", "Requirements", "Evidence and Graphs", "Execution Logs")):
            self.tabs.add(tab, text=label)
        self.make_live()
        self.make_lab()
        self.make_requirements()
        self.make_evidence()
        self.log = text_view(self.log_tab, mono=True)
        write(self.log, "No command has run in this session.")
        self.refresh()
        self.tabs.select(self.lab_tab)
        self.bind("<MouseWheel>", self.on_wheel, add="+")
        self.bind("<Button-4>", self.on_wheel, add="+")
        self.bind("<Button-5>", self.on_wheel, add="+")
        self.after(100, self.poll)

    def setup_styles(self):
        style = ttk.Style(self)
        if "clam" in style.theme_names():
            style.theme_use("clam")
        style.configure(".", font=("Segoe UI", 11), background=BG, foreground=INK)
        style.configure("Header.TFrame", background="#102842")
        style.configure("Header.TLabel", font=("Segoe UI", 20, "bold"), background="#102842", foreground="white")
        style.configure("HeaderSub.TLabel", font=("Segoe UI", 10), background="#102842", foreground="#c8d9ee")
        style.configure("Heading.TLabel", font=("Segoe UI", 15, "bold"))
        style.configure("Column.TLabel", font=("Segoe UI", 10, "bold"), foreground=ACCENT)
        style.configure("Hint.TLabel", foreground=MUTED, font=("Segoe UI", 10))
        style.configure("Error.TLabel", foreground="#a72231")
        style.configure("Status.TLabel", font=("Segoe UI", 10, "bold"))
        style.configure("TButton", padding=(10, 6))
        style.configure("Run.TButton", padding=(12, 7), background=ACCENT, foreground="white")
        style.map("Run.TButton", background=[("disabled", "#b4c3d2"), ("active", "#2163ae")])
        style.configure("TNotebook.Tab", padding=(12, 7))
        style.map("TNotebook.Tab", background=[("selected", "#ffffff")], foreground=[("selected", ACCENT)])
        style.configure("Treeview", rowheight=27, background="#ffffff", fieldbackground="#ffffff")

    def on_wheel(self, event):
        widget = event.widget
        while widget is not None and not isinstance(widget, ScrollPane):
            widget = getattr(widget, "master", None)
        if widget is not None:
            delta = -1 if event.num == 4 or event.delta > 0 else 1
            widget.canvas.yview_scroll(delta * 3, "units")
            return "break"

    def run_button(self, parent, title, command, primary=False):
        button = ttk.Button(parent, text=title, command=command, style="Run.TButton" if primary else "TButton")
        self.buttons.append(button)
        return button

    def make_live(self):
        pane = ScrollPane(self.live_tab)
        pane.pack(fill="both", expand=True)
        parent = pane.content
        ttk.Label(parent, text="Manual HIL control", style="Heading.TLabel").pack(anchor="w")
        ttk.Label(parent, text="Reset, Start and Stop through the M5 stand-in. Change the M4 target and inspect the board’s state, RPM and ACKs.",
                  wraplength=720).pack(anchor="w", pady=(4, 14))
        row = ttk.Frame(parent)
        row.pack(fill="x", pady=(0, 14))
        self.mode = tk.StringVar(value="Virtual board")
        ttk.Combobox(row, textvariable=self.mode, values=("Virtual board", "ESP32 HIL"), state="readonly", width=19).pack(side="left")
        self.run_button(row, "Open live panel", self.live, primary=True).pack(side="left", padx=8)
        procedure = (
            ("Hold or Wave", "Send Reset and select a mode before Start. Use the Hold slider or start a Wave. The plots show height and fan speed."),
            ("Inspect actual SET replies", "Open Live PID / parameters. Try Kp 2.2, Kp 999 and the read-only rejection action."),
            ("Inject and clear a fault", "Toggle camera off, bridged only, fan_state off, M1 fault or E-stop. Clear the cause, then send Reset and Start."),
            ("Review this session", "Close the live plot to view the trace, command replies and saved artifacts."),
        )
        for title, note in procedure:
            ttk.Label(parent, text=title, style="Column.TLabel").pack(anchor="w", pady=(10, 2))
            ttk.Label(parent, text=note, wraplength=720).pack(anchor="w")

    def make_lab(self):
        tabs = ttk.Notebook(self.lab_tab)
        tabs.pack(fill="both", expand=True)
        exploration = ttk.Frame(tabs, padding=12)
        official = ttk.Frame(tabs, padding=12)
        tabs.add(exploration, text="Explore scenarios")
        tabs.add(official, text="Fixed verification suites")

        controls = ttk.Frame(exploration)
        controls.pack(fill="x", pady=(0, 9))
        self.scenario = tk.StringVar(value=lab.SCENARIOS["hold"][0])
        self.presets = tk.StringVar()
        ttk.Label(controls, text="Scenario", style="Column.TLabel").grid(row=0, column=0, sticky="w")
        ttk.Label(controls, text="Load a preset", style="Column.TLabel").grid(row=0, column=1, sticky="w", padx=12)
        self.scenario_box = ttk.Combobox(controls, textvariable=self.scenario, values=tuple(name for name, _ in lab.SCENARIOS.values()),
                                         state="readonly", width=22)
        self.scenario_box.grid(row=1, column=0, sticky="ew")
        self.scenario_box.bind("<<ComboboxSelected>>", self.change_scenario)
        self.preset_box = ttk.Combobox(controls, textvariable=self.presets, values=tuple(lab.PRESETS), state="readonly", width=33)
        self.preset_box.grid(row=1, column=1, sticky="ew", padx=12)
        self.preset_box.bind("<<ComboboxSelected>>", self.load_preset)
        ttk.Button(controls, text="Reset defaults", command=self.change_scenario).grid(row=1, column=2, sticky="w")
        self.expect = tk.StringVar()
        ttk.Label(exploration, textvariable=self.expect, style="Hint.TLabel", wraplength=720).pack(anchor="w", pady=(0, 9))
        bottom = ttk.Frame(exploration)
        bottom.pack(side="bottom", fill="x", pady=(8, 0))
        self.form_error = tk.StringVar()
        ttk.Label(bottom, textvariable=self.form_error, style="Error.TLabel", wraplength=720).pack(anchor="w")
        self.run_button(bottom, "Run exploratory test", self.run_custom, primary=True).pack(side="left")
        ttk.Label(bottom, text="Virtual board · exploratory results", style="Hint.TLabel").pack(side="left", padx=10)
        self.form = ScrollPane(exploration)
        self.form.pack(fill="both", expand=True)
        self.entries = {}
        self.render_form("hold")

        pane = ScrollPane(official)
        pane.pack(fill="both", expand=True)
        actions = (
            ("Software gate", "Build ESP32 binaries locally, then run native and Python suites and the required virtual measurements.",
             (("Run full software gate", lambda: self.software(True)), ("Skip firmware builds", lambda: self.software(False)))),
            ("Virtual board verification", "Run fixed seeds, scenarios and read-only acceptance limits.",
             (("Safety · 110 runs", lambda: self.batch("safety")), ("Performance · 10 runs", lambda: self.batch("performance")))),
            ("Physical ESP32 HIL", "Requires a configured ESP32 and simulated peripherals.",
             (("ESP32 HIL suite", lambda: self.board_run(False)), ("ESP32 HIL + R3.3 · 600 s", lambda: self.board_run(True)))),
        )
        for title, note, launchers in actions:
            ttk.Label(pane.content, text=title, style="Heading.TLabel").pack(anchor="w", pady=(4, 2))
            ttk.Label(pane.content, text=note, wraplength=720).pack(anchor="w", pady=(0, 5))
            row = ttk.Frame(pane.content)
            row.pack(fill="x", pady=(0, 15))
            for label, command in launchers:
                self.run_button(row, label, command).pack(side="left", padx=(0, 8))

    def scenario_key(self):
        return next(key for key, (label, _) in lab.SCENARIOS.items() if label == self.scenario.get())

    def change_scenario(self, _=None):
        self.presets.set("")
        self.render_form(self.scenario_key())

    def load_preset(self, _=None):
        scenario, inputs = lab.preset(self.presets.get())
        self.scenario.set(lab.SCENARIOS[scenario][0])
        self.render_form(scenario, inputs)

    def render_form(self, scenario, values=None):
        parent = self.form.content
        for widget in parent.winfo_children():
            widget.destroy()
        self.entries.clear()
        self.form_error.set("")
        self.expect.set(lab.expectation(scenario))
        parent.columnconfigure(3, weight=1)
        for index, label in enumerate(("Input", "Value", "Valid range", "Purpose")):
            ttk.Label(parent, text=label, style="Column.TLabel").grid(row=0, column=index, sticky="w", padx=(0, 12), pady=4)
        for row, (key, value) in enumerate(lab.entry_scenario(scenario, values or {}).items(), 1):
            label, limits, purpose = lab.field_detail(scenario, key)
            ttk.Label(parent, text=label, width=24).grid(row=row, column=0, sticky="w", pady=4)
            variable = tk.StringVar(value=f"{value:g}")
            entry = ttk.Entry(parent, textvariable=variable, width=12)
            entry.grid(row=row, column=1, sticky="w", padx=(0, 12), pady=3)
            entry.bind("<Return>", lambda _: self.run_custom())
            self.entries[key] = variable
            ttk.Label(parent, text=limits, style="Hint.TLabel", width=16).grid(row=row, column=2, sticky="w")
            ttk.Label(parent, text=purpose, style="Hint.TLabel", wraplength=315).grid(row=row, column=3, sticky="w")
        self.form.canvas.yview_moveto(0)

    def confirm_board(self):
        if not BOARD_CONFIG.is_file():
            messagebox.showerror("Configuration missing", "Configure config/hil_config.json before running ESP32 HIL.", parent=self)
            return False
        return messagebox.askyesno("ESP32 HIL", "Confirm the flashed board and stand-ins are connected with the physical rig and blowers disconnected.", parent=self)

    def live(self):
        if self.mode.get() == "Virtual board":
            self.virtual_run("Live virtual control", live_command)
        elif self.confirm_board():
            self.launch("Live ESP32 HIL", [live_command()])

    def software(self, build):
        self.launch("Software gate", [[sys.executable, str(ROOT / "tests/run_all.py"), *([] if build else ["--no-firmware"])]])

    def batch(self, kind):
        self.virtual_run(f"Virtual {kind} suite", lambda binary: [sys.executable, str(HERE / "verification.py"), kind, str(binary)])

    def board_run(self, long_test):
        if self.confirm_board():
            self.launch("ESP32 HIL suite", [[sys.executable, str(HIL / "run_board_hil.py"), *(["--r33", "600"] if long_test else [])]])

    def run_custom(self):
        if self.busy:
            return
        scenario = self.scenario_key()
        try:
            options = custom.validate(scenario, {key: value.get() for key, value in self.entries.items()})
        except ValueError as exc:
            self.form_error.set(str(exc))
            return
        self.form_error.set("")
        args = [part for key, value in options.items() for part in ("--" + key, str(value))]
        self.virtual_run(lab.SCENARIOS[scenario][0], lambda binary: [
            sys.executable, str(HERE / "custom.py"), str(binary), "--scenario", scenario, *args])

    def virtual_run(self, title, command):
        if self.busy:
            return
        folder = GENERATED / "verification_ui"
        folder.mkdir(parents=True, exist_ok=True)
        temporary = tempfile.TemporaryDirectory(prefix="run_", dir=folder)
        binary = Path(temporary.name) / ("vboard.exe" if os.name == "nt" else "vboard")
        self.launch(title, [build_command(binary), command(binary)], temporary)

    def launch(self, title, commands, temporary=None, produces_evidence=True):
        if self.busy:
            return
        self.busy = True
        self.started = time.monotonic()
        self.stage = "Building virtual board" if temporary is not None else "Starting"
        self.title_running = title
        for button in self.buttons:
            button.state(["disabled"])
        write(self.log, "")
        self.progress.configure(mode="indeterminate", value=0)
        self.progress.start(11)

        def worker():
            path = None
            code = 1
            try:
                for index, command in enumerate(commands):
                    self.events.put(("stage", "Building virtual board" if temporary is not None and index == 0 else "Running"))
                    self.events.put(("line", "$ " + subprocess.list2cmdline(command) + "\n"))
                    env = {**os.environ, "PYTHONUNBUFFERED": "1", "PYTHONIOENCODING": "utf-8"}
                    if "--plot" in command or not produces_evidence:
                        env.pop("MPLBACKEND", None)
                    with subprocess.Popen(command, cwd=ROOT, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                          text=True, encoding="utf-8", errors="replace") as process:
                        for line in process.stdout:
                            self.events.put(("line", line))
                            match = re.match(r"^\[(\d+)/(\d+)\] (.+)", line)
                            if match:
                                self.events.put(("progress", match.groups()))
                            if index == len(commands) - 1 and produces_evidence:
                                path = lab.evidence_path(line, GENERATED) or path
                        code = process.wait()
                    self.events.put(("line", f"Exit code {code}\n"))
                    if code:
                        break
            except Exception as exc:
                code = 1
                self.events.put(("line", f"Error: {exc}\n"))
            finally:
                if temporary is not None:
                    try:
                        temporary.cleanup()
                    except OSError as exc:
                        self.events.put(("line", f"Could not remove temporary executable: {exc}\n"))
                self.events.put(("done", (code, path, produces_evidence)))

        threading.Thread(target=worker, daemon=True).start()

    def poll(self):
        # Keep each polling cycle bounded so long test logs cannot starve Tk.
        chunks = []
        for _ in range(250):
            try:
                kind, value = self.events.get_nowait()
            except queue.Empty:
                break
            if kind == "line":
                chunks.append(value)
            elif kind == "stage":
                self.stage = value
            elif kind == "progress":
                done, total, case = value
                self.stage = f"{done}/{total} · {case}"
                self.progress.stop()
                self.progress.configure(mode="determinate", maximum=int(total), value=int(done) - 1)
            else:
                if chunks:
                    write(self.log, "".join(chunks), append=True)
                    chunks.clear()
                self.finish(*value)
        if chunks:
            write(self.log, "".join(chunks), append=True)
        if self.busy:
            self.status.set(f"{self.title_running} · {self.stage} · {time.monotonic() - self.started:.0f} s")
        self.after(100, self.poll)

    def finish(self, code, path, produces_evidence):
        self.busy = False
        self.progress.stop()
        self.progress.configure(mode="determinate", value=0)
        for button in self.buttons:
            button.state(["!disabled"])
        elapsed = f"{time.monotonic() - self.started:.1f} s"
        if path is not None and path.is_file():
            self.latest = path
            self.latest_button.state(["!disabled"])
            self.refresh()
            self.open_latest(code)
            self.status.set(f"{self.title_running} · exit {code} · {elapsed} · Evidence opened")
        elif produces_evidence:
            self.status.set(f"{self.title_running} · exit {code} · {elapsed} · No result file")
            self.tabs.select(self.log_tab)
        else:
            self.status.set(f"{self.title_running} · exit {code} · {elapsed}")

    def close_app(self):
        if self.busy:
            messagebox.showinfo("Tool running", "Close the live plot or wait for the command to finish.", parent=self)
        else:
            self.destroy()

    def make_requirements(self):
        parent = self.req_tab
        row = ttk.Frame(parent)
        row.pack(fill="x", pady=(0, 8))
        self.requirement = tk.StringVar(value="R3.1")
        self.dataset = tk.StringVar()
        requirement = ttk.Combobox(row, textvariable=self.requirement, values=list(REQS), state="readonly", width=9)
        requirement.pack(side="left")
        self.dataset_box = ttk.Combobox(row, textvariable=self.dataset, state="readonly", width=43)
        self.dataset_box.pack(side="left", fill="x", expand=True, padx=8)
        for box in (requirement, self.dataset_box):
            box.bind("<<ComboboxSelected>>", lambda _: self.show_requirement())
        ttk.Button(row, text="Refresh evidence", command=self.refresh).pack(side="right")
        self.requirement_detail = tk.StringVar()
        ttk.Label(parent, textvariable=self.requirement_detail, wraplength=740).pack(anchor="w", pady=(0, 10))
        self.requirement_status = tk.StringVar()
        ttk.Label(parent, textvariable=self.requirement_status, style="Hint.TLabel", wraplength=740).pack(side="bottom", anchor="w", pady=(6, 0))
        frame = ttk.Frame(parent)
        frame.pack(fill="both", expand=True)
        self.requirements = ttk.Treeview(frame, columns=("metric", "measured", "limit", "result"), show="tree headings")
        self.requirements.heading("#0", text="Case")
        self.requirements.column("#0", width=162)
        for key, width in (("metric", 205), ("measured", 115), ("limit", 125), ("result", 105)):
            self.requirements.heading(key, text=key.title())
            self.requirements.column(key, width=width, minwidth=80)
        for result, color in RESULT_COLORS.items():
            self.requirements.tag_configure(result, foreground=color)
        scroll = ttk.Scrollbar(frame, command=self.requirements.yview)
        self.requirements.configure(yscrollcommand=scroll.set)
        scroll.pack(side="right", fill="y")
        self.requirements.pack(fill="both", expand=True)
        self.req_paths = {}

    def show_requirement(self):
        rid = self.requirement.get()
        title, inputs, outputs, limit, tests = REQS[rid]
        self.requirement_detail.set(f"{rid} · {title}\nInputs: {inputs}\nOutputs: {outputs}\nCriteria: {limit}\nEvidence: {tests}")
        self.requirements.delete(*self.requirements.get_children())
        rows = []
        path = self.req_paths.get(self.dataset.get())
        if path is not None:
            try:
                rows = [(name, item) for name, item in evidence_rows(path) if item["requirement"] == rid]
            except (OSError, ValueError, KeyError, TypeError) as exc:
                self.requirement_status.set(f"NOT RUN · {exc}")
                return
        for name, item in rows:
            self.requirements.insert("", "end", text=name, tags=(item["result"],),
                                     values=(item["metric"], lab.display(item["value"]), item["limit"], item["result"]))
        total = len(rows)
        passed = sum(item["result"] == "PASS" for _, item in rows)
        self.requirement_status.set(f"Saved evidence · {passed}/{total} individual checks passed" if rows else "NOT RUN · No matching measurement in the selected dataset")

    def make_evidence(self):
        parent = self.ev_tab
        actions = ttk.Frame(parent)
        actions.pack(fill="x", pady=(0, 8))
        self.latest_button = ttk.Button(actions, text="Latest saved run", command=self.open_latest, style="Run.TButton")
        self.latest_button.state(["disabled"])
        self.latest_button.pack(side="left")
        ttk.Button(actions, text="Refresh files", command=self.refresh).pack(side="left", padx=8)
        self.file_filter = tk.StringVar(value="Run summaries")
        filt = ttk.Combobox(actions, textvariable=self.file_filter, values=("Run summaries", "All files", "CSV traces", "Reports and plots"),
                            state="readonly", width=19)
        filt.pack(side="left")
        filt.bind("<<ComboboxSelected>>", lambda _: self.refresh())
        self.replay_button = self.run_button(actions, "Replay trace", self.replay)
        self.replay_button.pack(side="right")
        split = ttk.Panedwindow(parent, orient="horizontal")
        split.pack(fill="both", expand=True)
        left, right = ttk.Frame(split), ttk.Frame(split, padding=(8, 0, 0, 0))
        split.add(left, weight=1)
        split.add(right, weight=3)
        self.tree = ttk.Treeview(left, show="tree", selectmode="browse", height=12)
        self.tree.column("#0", width=220, minwidth=130, stretch=True)
        scroll = ttk.Scrollbar(left, command=self.tree.yview)
        hscroll = ttk.Scrollbar(left, orient="horizontal", command=self.tree.xview)
        self.tree.configure(yscrollcommand=scroll.set, xscrollcommand=hscroll.set)
        hscroll.pack(side="bottom", fill="x")
        scroll.pack(side="right", fill="y")
        self.tree.pack(fill="both", expand=True)
        self.tree.bind("<<TreeviewSelect>>", self.select_file)

        self.meta = tk.StringVar(value="Select a run summary or trace.")
        self.meta_label = ttk.Label(right, textvariable=self.meta, style="Status.TLabel", wraplength=540)
        self.meta_label.pack(anchor="w", pady=(0, 6))
        bar = ttk.Frame(right)
        bar.pack(fill="x", pady=(0, 7))
        self.case = tk.StringVar()
        self.case_box = ttk.Combobox(bar, textvariable=self.case, state="disabled", width=22)
        self.case_box.pack(side="left", fill="x", expand=True)
        self.case_box.bind("<<ComboboxSelected>>", lambda _: self.render_report())
        self.artifact = tk.StringVar()
        self.artifact_box = ttk.Combobox(bar, textvariable=self.artifact, state="disabled", width=24)
        self.artifact_box.pack(side="left", padx=6)
        ttk.Button(bar, text="View", command=self.view_artifact).pack(side="left")
        self.inspector = ttk.Notebook(right)
        self.inspector.pack(fill="both", expand=True)
        self.summary_tab = ttk.Frame(self.inspector)
        self.graph_tab = ttk.Frame(self.inspector)
        self.inspector.add(self.summary_tab, text="Result")
        self.inspector.add(self.graph_tab, text="Artifact / graph")
        self.summary = text_view(self.summary_tab)
        self.preview = self.graph_tab
        self.case_options = {}
        self.artifacts = {}
        self.trace_to_replay = None

    def refresh(self):
        paths = evidence_files()
        self.req_paths = {str(path.relative_to(REPORTS)): path for path in paths if path.suffix == ".json" and (
            path.name.startswith(("hil_virtual", "hil_board", "verification_", "report_")) or path.name == "results.json")}
        self.dataset_box.configure(values=tuple(self.req_paths))
        if self.dataset.get() not in self.req_paths:
            self.dataset.set(next(iter(self.req_paths), ""))
        self.show_requirement()
        choice = self.file_filter.get()
        extensions = {"Run summaries": {".json"}, "CSV traces": {".csv"}, "Reports and plots": {".md", ".png"}}
        self.files = [path for path in paths if choice == "All files" or path.suffix in extensions[choice]]
        self.tree.delete(*self.tree.get_children())
        for index, path in enumerate(self.files):
            self.tree.insert("", "end", iid=str(index), text=str(path.relative_to(REPORTS)))
        if self.current in self.files:
            self.tree.selection_set(str(self.files.index(self.current)))

    def open_latest(self, code=None):
        if self.latest is not None:
            self.tabs.select(self.ev_tab)
            self.open_file(self.latest, code)
            if self.latest in self.files:
                index = str(self.files.index(self.latest))
                self.tree.selection_set(index)
                self.tree.see(index)

    def select_file(self, _=None):
        selected = self.tree.selection()
        if selected:
            path = self.files[int(selected[0])]
            if path != self.current:
                self.open_file(path)

    def open_file(self, path, code=None):
        self.current = path
        self.report_data = None
        self.report_code = code
        self.trace_to_replay = None
        self.case_options.clear()
        self.case.set("")
        self.case_box.configure(state="disabled", values=())
        self.set_artifacts([])
        self.meta.set(str(path.relative_to(REPORTS)))
        self.clear_preview()
        self.inspector.select(self.summary_tab)
        try:
            if path.suffix == ".json":
                data = json.loads(path.read_text(encoding="utf-8-sig"))
                if isinstance(data, dict) and data.get("kind"):
                    self.report_data = data
                    for run in data.get("runs", []):
                        suffix = f" · seed {run['seed']}" if "seed" in run else ""
                        self.case_options[run["name"] + suffix] = run
                    if self.case_options:
                        self.case.set("Suite overview")
                        self.case_box.configure(state="readonly", values=("Suite overview", *self.case_options))
                    self.render_report()
                    return
                if isinstance(data, dict) and data and all(isinstance(value, dict) for value in data.values()):
                    self.report_data = {"source": source_label(path),
                                        "runs": [{"name": name, "result": result, "checks": []} for name, result in data.items()]}
                    self.case_options = {case["name"]: case for case in self.report_data["runs"]}
                    self.case.set(next(iter(self.case_options)))
                    self.case_box.configure(state="readonly", values=tuple(self.case_options))
                    self.render_report()
                    return
                write(self.summary, json.dumps(data, indent=2, ensure_ascii=False))
            elif path.suffix in (".png", ".csv"):
                write(self.summary, f"{source_label(path)}\n{path}")
                self.trace_to_replay = path if path.suffix == ".csv" and "fan_timing" not in path.stem else None
                self.view_path(path, {})
            else:
                write(self.summary, path.read_text(encoding="utf-8", errors="replace")[:500_000])
        except (OSError, ValueError, KeyError, TypeError) as exc:
            write(self.summary, f"Cannot read evidence: {exc}")

    def render_report(self):
        data = self.report_data
        case = self.case_options.get(self.case.get())
        verdict = lab.evidence_status(data, self.report_code)
        label = "Suite" if data.get("runs") else data.get("scenario", "Evidence")
        self.meta.set(f"{verdict} · {data.get('source', 'Unidentified source')} · {label}")
        lines, measurements, criteria, paths = lab.inspect_report(self.current, data, case)
        self.set_artifacts(paths)
        if case is None and data.get("kind") in ("safety", "performance"):
            self.artifact_box.configure(values=("Suite comparison graph", *self.artifacts), state="readonly")
            self.artifact.set("Suite comparison graph")
        result = case.get("result", {}) if case is not None else data.get("measurements", {})
        self.trace_to_replay = Path(result["log"]) if result.get("log") else None
        self.inspector.select(self.summary_tab)
        widget = self.summary
        widget.configure(state="normal")
        widget.delete("1.0", "end")
        for key, value in lines:
            widget.insert("end", f"{key}  ·  {value}\n")
        if case is None and data.get("runs"):
            widget.insert("end", "\nCase results\n", "heading")
            for name, run in self.case_options.items():
                results = [check["result"] for check in run.get("checks", [])]
                mark = "FAIL" if "FAIL" in results else "PASS" if results and all(item == "PASS" for item in results) else "NOT RUN"
                widget.insert("end", f"{name}  ·  ")
                widget.insert("end", f"{mark}\n", mark)
        if measurements:
            widget.insert("end", "\nRecorded output\n", "heading")
            for key, value in measurements:
                widget.insert("end", f"{key}  ·  {value}\n")
        if criteria:
            widget.insert("end", "\nReference thresholds for fixed cases\n" if verdict == "EXPLORATORY" else "\nAcceptance checks\n", "heading")
            for name, value, limit, mark in criteria:
                widget.insert("end", f"{name}  ·  {value}  |  {limit}  ·  ")
                widget.insert("end", f"{mark}\n", mark if mark in RESULT_COLORS else ())
        for error in data.get("errors", []):
            widget.insert("end", f"\n{error}\n", "FAIL")
        widget.insert("end", "\nArtifacts\n", "heading")
        for name, path in paths:
            availability = "" if path.is_file() else " (unavailable)"
            widget.insert("end", f"{name}{availability}\n{path}\n")
        widget.configure(state="disabled")
        widget.yview_moveto(0)

    def set_artifacts(self, paths):
        self.artifacts = dict(paths)
        self.artifact_box.configure(values=tuple(self.artifacts), state="readonly" if self.artifacts else "disabled")
        self.artifact.set("Height / RPM trace (CSV)" if "Height / RPM trace (CSV)" in self.artifacts else next(iter(self.artifacts), ""))

    def view_artifact(self):
        if self.artifact.get() == "Suite comparison graph":
            self.clear_preview()
            self.inspector.select(self.graph_tab)
            try:
                self.draw(graphs.suite(self.report_data))
            except (TypeError, ValueError, KeyError) as exc:
                write(text_view(self.preview), f"Cannot plot suite: {exc}")
            return
        path = self.artifacts.get(self.artifact.get())
        if path is None:
            return
        case = self.case_options.get(self.case.get())
        context = case.get("result", {}) if case is not None else (self.report_data or {}).get("measurements", {})
        self.view_path(path, context)

    def clear_preview(self):
        if self.figure is not None:
            self.figure.clear()
        for widget in self.preview.winfo_children():
            widget.destroy()
        self.figure = self.canvas = None

    def view_path(self, path, context):
        self.clear_preview()
        self.inspector.select(self.graph_tab)
        source = (self.report_data or {}).get("source") or source_label(path)
        try:
            if path.suffix == ".csv":
                self.draw(graphs.timing(path, source) if "fan_timing" in path.stem else graphs.trajectory(path, source, context))
            elif path.suffix == ".png":
                from matplotlib.figure import Figure
                from matplotlib.image import imread
                figure = Figure(layout="constrained")
                axis = figure.add_subplot()
                axis.imshow(imread(path))
                axis.axis("off")
                self.draw(figure)
            else:
                write(text_view(self.preview, mono=True), path.read_text(encoding="utf-8", errors="replace")[:500_000])
        except (OSError, ValueError, TypeError, KeyError) as exc:
            write(text_view(self.preview), f"Cannot preview {path.name}: {exc}")

    def draw(self, figure):
        from matplotlib.backends.backend_tkagg import FigureCanvasTkAgg, NavigationToolbar2Tk
        self.figure = figure
        self.canvas = FigureCanvasTkAgg(figure, master=self.preview)
        toolbar = NavigationToolbar2Tk(self.canvas, self.preview, pack_toolbar=False)
        toolbar.pack(side="bottom", fill="x")
        self.canvas.get_tk_widget().pack(fill="both", expand=True)
        self.canvas.draw_idle()

    def replay(self):
        if self.trace_to_replay is None or not self.trace_to_replay.is_file():
            messagebox.showinfo("Trace unavailable", "Choose a run with a recorded height CSV.", parent=self)
            return
        self.launch("Trace replay", [[sys.executable, str(HIL / "live_plot.py"), str(self.trace_to_replay)]], produces_evidence=False)


def main(argv=None):
    from launcher import Launcher

    parser = argparse.ArgumentParser(description="M3 test panel")
    parser.add_argument("--advanced", action="store_true", help="open the full Verification Center")
    args = parser.parse_args(argv)
    window = App() if args.advanced else Launcher(BOARD_CONFIG, run_live)
    window.mainloop()


if __name__ == "__main__":
    main()
