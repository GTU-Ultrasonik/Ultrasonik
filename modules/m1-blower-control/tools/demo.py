"""Module demo (Section 4.6, December 4): speed steps on live plots, then the link-loss,
limit, fault and E-stop tests, against the simulated blower.

    python tools/demo.py                    # virtual board, paced in real time
    python tools/demo.py --port COM7        # esp32_simblower firmware on the board (USB)
    python tools/demo.py --no-plot          # console only

Every scene prints what should happen and what the controller reported.
"""
from __future__ import annotations

import argparse
import sys
import time
from collections import deque
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from m1link import (FAULTS, SIM_ESTOP, SIM_NO_SIGNAL, M3Player, SerialBoard,  # noqa: E402
                    VirtualBoard)


class Live:
    def __init__(self, enabled: bool, seconds: float = 12.0):
        self.enabled = enabled
        n = int(seconds * 100)
        self.t, self.cmd, self.rpm, self.pm, self.state = (deque(maxlen=n) for _ in range(5))
        self.title = ""
        if enabled:
            import matplotlib.pyplot as plt

            self.plt = plt
            plt.ion()
            self.fig, (self.ax, self.ax2) = plt.subplots(2, 1, figsize=(10, 6), sharex=True,
                                                         gridspec_kw={"height_ratios": [3, 1]})
            self.fig.canvas.manager.set_window_title("M1 - blower speed control demo")
            (self.l_cmd,) = self.ax.plot([], [], "--", color="0.5", label="commanded rpm")
            (self.l_rpm,) = self.ax.plot([], [], color="tab:blue", label="measured rpm")
            self.ax.set_ylabel("rpm")
            self.ax.set_ylim(0, 6600)
            self.ax.legend(loc="upper left", fontsize=8)
            self.ax.grid(alpha=0.3)
            (self.l_pm,) = self.ax2.plot([], [], color="tab:orange")
            self.ax2.set_ylabel("power ‰")
            self.ax2.set_ylim(0, 1000)
            self.ax2.set_xlabel("s")
            self.ax2.grid(alpha=0.3)
            self.last_draw = 0.0

    def sample(self, cmd: dict, s) -> None:
        self.t.append(s.t_s)
        self.cmd.append(cmd.get("rpm", 0) if cmd.get("flags", 0) & 1 and not cmd.get("flags", 0) & 4 else 0)
        self.rpm.append(s.rpm)
        self.pm.append(s.bottom_pm)
        self.state.append(s.state_name)
        if self.enabled and time.monotonic() - self.last_draw > 0.05:
            self.draw()

    def draw(self) -> None:
        self.last_draw = time.monotonic()
        t = list(self.t)
        self.l_cmd.set_data(t, list(self.cmd))
        self.l_rpm.set_data(t, list(self.rpm))
        self.l_pm.set_data(t, list(self.pm))
        if t:
            self.ax.set_xlim(t[0], max(t[0] + 1, t[-1]))
        self.ax.set_title(f"{self.title}   state: {self.state[-1] if self.state else '-'}", fontsize=10)
        self.plt.pause(0.001)


class PacedLink:
    """Virtual board slowed to real time so the plot can be watched."""

    def __init__(self, link):
        self.link, self.next = link, time.monotonic()
        self.realtime = True

    def cycle(self, data, ms=10):
        self.next += ms / 1000
        d = self.next - time.monotonic()
        if d > 0:
            time.sleep(d)
        return self.link.cycle(data, ms)

    def set_sim(self, flags, gain=0.0):
        self.link.set_sim(flags, gain)

    def close(self):
        self.link.close()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--port")
    ap.add_argument("--no-plot", action="store_true")
    ap.add_argument("--fast", action="store_true", help="virtual board: do not pace in real time")
    a = ap.parse_args()
    link = SerialBoard(a.port) if a.port else VirtualBoard()
    if not a.port and not a.fast:
        link = PacedLink(link)
    live = Live(not a.no_plot)
    m3 = M3Player(link, on_sample=live.sample)

    def scene(title: str, expect: str):
        live.title = title
        print(f"\n== {title}\n   expected: {expect}")

    def report():
        s = m3.last
        print(f"   reported: state {s.state_name}, fault {FAULTS.get(s.fault, s.fault)}, {s.rpm} rpm, "
              f"power {s.bottom_pm / 10:.1f} %")

    try:
        scene("power-up", "state off; enabling commands without re-arm do nothing")
        m3.hold(3000, 0.5)
        report()
        scene("re-arm", "armed after the re-arm flag")
        m3.rearm()
        report()
        scene("speed steps 30 -> 70 -> 50 -> 30 %", "each new speed within 500 ms, little overshoot")
        for rpm in (1800, 4200, 3000, 1800):
            m3.hold(rpm, 1.5)
            report()
        scene("link loss", "M3 goes silent: outputs off within 100 ms, state off (latched)")
        m3.silent(0.5)
        report()
        scene("valid commands again", "still off until re-armed")
        m3.hold(3000, 0.5)
        report()
        m3.rearm()
        scene("limits", "absurd speed and power limit 50 %: never above 50 %")
        m3.config(kp=65.0, ki=65.0, rate_rpm_s=65535, power_limit_pm=500)
        m3.hold(65535, 1.5)
        report()
        m3.config(kp=0.3, ki=4.0, rate_rpm_s=20000, power_limit_pm=900)
        scene("blower fault: speed signal cut", "fault within 300 ms, blower off, latched")
        m3.hold(3000, 1.0)
        link.set_sim(SIM_NO_SIGNAL)
        m3.hold(3000, 0.6)
        report()
        link.set_sim(0)
        m3.hold(3000, 0.4)
        m3.rearm()
        m3.hold(3000, 1.0)
        scene("E-stop", "E-stop in fan_state within 20 ms; no restart until released and re-armed")
        link.set_sim(SIM_ESTOP)
        m3.hold(3000, 0.5)
        report()
        link.set_sim(0)
        m3.hold(3000, 0.5)
        report()
        m3.rearm()
        m3.hold(3000, 1.0)
        report()
        scene("done", "")
        if live.enabled:
            live.draw()
            live.plt.ioff()
            live.plt.show()
    finally:
        link.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
