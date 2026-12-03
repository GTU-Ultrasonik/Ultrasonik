"""Manual M1 demo: play M3 by hand and change speed, top level, limits and gains live.

    python tools/manual.py --port /dev/cu.usbserial-0001   # esp32_simblower firmware on the board
    python tools/manual.py                                 # virtual board
    python tools/manual.py --no-plot                       # console only

Commands are sent every 10 ms in the background, like M3 does, so the board keeps running
(and the LEDs keep showing the outputs) while you type. A live plot shows commanded and
measured speed, power and every command you typed. Type 'help' for the command list.
"""
from __future__ import annotations

import argparse
import queue
import sys
import threading
import time
from collections import deque
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from m1link import (FAULTS, POWER_MAX_PM, RPM_MAX, SIM_ESTOP, SIM_NO_SIGNAL,  # noqa: E402
                    M3Player, SerialBoard, VirtualBoard)

HELP = """
  speed <rpm>       bottom blower speed, 0..6000          e.g. speed 4200
  top <0..3>        top blower level (0 = off)            e.g. top 2
  limit <%>         power limit, 0..90 %                  e.g. limit 50
  kp <x> / ki <x>   PI gains (default kp 0.3, ki 4.0)     e.g. kp 0.1
  rearm             unlock after a stop (link loss, fault, E-stop, power-up)
  cut / connect     M3 goes silent / talks again (link loss test)
  estop / release   press / release the E-stop
  fault / fix       cut / restore the speed signal (blower fault test)
  status            print the state now (also: Enter)
  watch [s]         print the state 4 times a second for s seconds (default 3)
  quit
"""


class LivePlot:
    """Rolling plot drawn from the main thread; samples arrive from the link thread."""

    def __init__(self, seconds: float = 20.0) -> None:
        import matplotlib.pyplot as plt

        self.plt = plt
        n = int(seconds * 100)
        self.seconds = seconds
        self.t, self.cmd, self.rpm, self.bpm, self.tpm, self.lim = (deque(maxlen=n) for _ in range(6))
        self.events: deque = deque(maxlen=40)
        self.state = "-"
        self.limit_pm = POWER_MAX_PM
        self.fig, (self.ax, self.ax2) = plt.subplots(2, 1, figsize=(12, 6.5), sharex=True,
                                                     gridspec_kw={"height_ratios": [3, 2]})
        self.fig.canvas.manager.set_window_title("M1 - manual demo (live)")
        (self.l_cmd,) = self.ax.plot([], [], "--", color="0.45", label="commanded rpm")
        (self.l_rpm,) = self.ax.plot([], [], color="tab:blue", lw=1.8, label="measured rpm")
        self.ax.set_ylabel("speed (rpm)")
        self.ax.set_ylim(0, RPM_MAX * 1.1)
        self.ax.legend(loc="upper left", bbox_to_anchor=(1.01, 1.0), fontsize=8)
        self.ax.grid(alpha=0.3)
        (self.l_bpm,) = self.ax2.plot([], [], color="tab:orange", lw=1.6, label="bottom power %")
        (self.l_tpm,) = self.ax2.plot([], [], color="tab:green", lw=1.6, label="top power %")
        (self.l_lim,) = self.ax2.plot([], [], color="tab:red", ls=":", lw=1.4, label="bottom power limit")
        self.ax2.set_ylabel("power (%)")
        self.ax2.set_ylim(0, 105)
        self.ax2.set_xlabel("time (s)")
        self.ax2.legend(loc="upper left", bbox_to_anchor=(1.01, 1.0), fontsize=8)
        self.ax2.grid(alpha=0.3)
        self.marks: list = []
        self.fig.subplots_adjust(left=0.07, right=0.84, top=0.93, bottom=0.09, hspace=0.12)
        plt.show(block=False)

    def sample(self, cmd: dict, s) -> None:
        if not cmd and self.cmd:            # settings frame: no new speed command
            c = self.cmd[-1] if s.state_name == "run" else 0
        else:
            c = cmd.get("rpm", 0) if cmd.get("flags", 0) & 1 and s.state_name == "run" else 0
        self.t.append(s.t_s)
        self.cmd.append(c)
        self.rpm.append(s.rpm)
        self.bpm.append(s.bottom_pm / 10)
        self.tpm.append(s.top_pm / 10)
        self.lim.append(self.limit_pm / 10)
        self.state = s.state_name

    def mark(self, text: str) -> None:
        if self.t:
            self.events.append((self.t[-1], text))

    def alive(self) -> bool:
        return self.plt.fignum_exists(self.fig.number)

    def draw(self) -> None:
        t = list(self.t)
        n = min(len(t), len(self.cmd), len(self.rpm), len(self.bpm), len(self.tpm), len(self.lim))
        t = t[:n]
        self.l_cmd.set_data(t, list(self.cmd)[:n])
        self.l_rpm.set_data(t, list(self.rpm)[:n])
        self.l_bpm.set_data(t, list(self.bpm)[:n])
        self.l_tpm.set_data(t, list(self.tpm)[:n])
        self.l_lim.set_data(t, list(self.lim)[:n])
        if t:
            lo = max(t[0], t[-1] - self.seconds)
            self.ax.set_xlim(lo, max(lo + self.seconds, t[-1]))
            for m in self.marks:
                m.remove()
            self.marks = []
            for te, text in self.events:
                if te >= lo:
                    self.marks.append(self.ax.axvline(te, color="tab:purple", lw=0.8, alpha=0.6))
                    self.marks.append(self.ax2.axvline(te, color="tab:purple", lw=0.8, alpha=0.6))
                    self.marks.append(self.ax.text(te, RPM_MAX * 1.07, " " + text, fontsize=8,
                                                   color="tab:purple", va="top", rotation=90))
        self.ax.set_title(f"state: {self.state}", fontsize=11)
        self.fig.canvas.draw_idle()
        self.fig.canvas.start_event_loop(0.05)    # unlike plt.pause, does not steal focus


class Runner(threading.Thread):
    def __init__(self, m3: M3Player, link) -> None:
        super().__init__(daemon=True)
        self.m3, self.link = m3, link
        self.rpm, self.top, self.silent = 0, 0, False
        self.kp, self.ki, self.limit_pm = 0.3, 4.0, POWER_MAX_PM
        self.sim = 0
        self.jobs: queue.Queue = queue.Queue()
        self.stop = threading.Event()
        self.error: Exception | None = None

    def run(self) -> None:
        try:
            while not self.stop.is_set():
                try:
                    job = self.jobs.get_nowait()
                except queue.Empty:
                    job = None
                if job == "rearm":
                    self.m3.rearm()
                elif job == "config":
                    self.m3.config(self.kp, self.ki, power_limit_pm=self.limit_pm)
                elif job == "sim":
                    self.link.set_sim(self.sim)
                    self.m3.send(self.rpm, self.top)
                elif self.silent:
                    self.m3.silent(0.01)
                else:
                    self.m3.send(self.rpm, self.top)
        except Exception as e:  # noqa: BLE001 - shown to the user
            self.error = e


def status(m3: M3Player) -> str:
    s = m3.last
    if s is None:
        return "   no fan_state yet"
    return (f"   state {s.state_name:<6} fault {FAULTS.get(s.fault, s.fault):<18} {s.rpm:5d} rpm   "
            f"bottom {s.bottom_pm / 10:5.1f} %   top {s.top_pm / 10:5.1f} %")


def console(r: Runner, m3: M3Player, live: LivePlot | None, done: threading.Event) -> None:
    """Reads commands from the terminal (own thread, so the plot keeps drawing)."""
    print("M1 manual demo. The board starts locked: type 'rearm', then 'speed 3000'. 'help' lists commands.")
    try:
        while not done.is_set():
            # not input(): on macOS the plot backend hooks input() and must not run off the main thread
            print("m1> ", end="", flush=True)
            raw = sys.stdin.readline()
            if not raw:
                break
            line = raw.strip().lower().split()
            if r.error:
                print(f"link stopped: {r.error}")
                break
            if not line or line[0] == "status":
                print(status(m3))
                continue
            cmd, arg = line[0], (line[1] if len(line) > 1 else None)
            try:
                if cmd in ("quit", "exit", "q"):
                    break
                elif cmd == "help":
                    print(HELP)
                    continue
                elif cmd == "speed":
                    r.rpm = max(0, min(RPM_MAX, int(arg)))
                elif cmd == "top":
                    r.top = max(0, min(3, int(arg)))
                elif cmd == "limit":
                    r.limit_pm = max(0, min(POWER_MAX_PM, int(float(arg) * 10)))
                    r.jobs.put("config")
                    if live:
                        live.limit_pm = r.limit_pm
                elif cmd in ("kp", "ki"):
                    setattr(r, cmd, max(0.0, float(arg)))
                    r.jobs.put("config")
                elif cmd == "rearm":
                    r.jobs.put("rearm")
                elif cmd in ("cut", "connect"):
                    r.silent = cmd == "cut"
                elif cmd in ("estop", "release", "fault", "fix"):
                    bit = SIM_ESTOP if cmd in ("estop", "release") else SIM_NO_SIGNAL
                    r.sim = r.sim | bit if cmd in ("estop", "fault") else r.sim & ~bit
                    r.jobs.put("sim")
                elif cmd == "watch":
                    end = time.monotonic() + (float(arg) if arg else 3.0)
                    while time.monotonic() < end:
                        print(status(m3))
                        time.sleep(0.25)
                    continue
                else:
                    print("   unknown command, type 'help'")
                    continue
            except (TypeError, ValueError):
                print("   needs a number, e.g. 'speed 3000'")
                continue
            if live:
                live.mark(" ".join(line))
            time.sleep(0.6)
            print(status(m3))
    finally:
        done.set()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--port")
    ap.add_argument("--no-plot", action="store_true")
    ap.add_argument("--save", metavar="PNG", help="save the plot when you quit")
    a = ap.parse_args()
    link = SerialBoard(a.port) if a.port else VirtualBoard()
    if not a.port:
        from demo import PacedLink
        link = PacedLink(link)
    live = None if a.no_plot else LivePlot()
    m3 = M3Player(link, on_sample=live.sample if live else None)
    r = Runner(m3, link)
    r.start()
    done = threading.Event()
    c = threading.Thread(target=console, args=(r, m3, live, done), daemon=True)
    c.start()
    try:
        while not done.is_set():
            if live and live.alive():
                live.draw()
            else:
                time.sleep(0.05)
    except KeyboardInterrupt:
        print()
    finally:
        done.set()
        if live and a.save:
            live.draw()
            live.fig.savefig(a.save, dpi=110)
            print(f"plot saved: {a.save}")
        r.stop.set()
        r.join(1.0)
        link.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())