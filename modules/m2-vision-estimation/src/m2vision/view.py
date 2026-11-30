"""Live demo view (matplotlib): the processed camera strip and raw / filtered / true height.

    python -m m2vision run --source synth:wave,glare --view
"""
from __future__ import annotations

import threading
from collections import deque

import numpy as np


class LiveView:
    def __init__(self, seconds: float = 6.0, rate_hz: float = 60.0):
        n = int(seconds * rate_hz)
        self.lock = threading.Lock()
        self.t = deque(maxlen=n)
        self.raw = deque(maxlen=n)
        self.filt = deque(maxlen=n)
        self.truth = deque(maxlen=n)
        self.bridged = deque(maxlen=n)
        self.image = None
        self.col = float("nan")
        self.status = ""

    def push(self, msg, meas, frame) -> None:
        with self.lock:
            self.t.append(frame.t_s)
            self.raw.append(msg.raw_mm if msg.raw_valid else np.nan)
            self.filt.append(msg.filt_mm if msg.filt_valid else np.nan)
            self.truth.append(frame.truth_mm if frame.truth_mm is not None else np.nan)
            self.bridged.append(msg.filt_mm if (msg.bridged and msg.filt_valid) else np.nan)
            self.image = frame.image
            self.col = meas.col if meas.raw_valid else float("nan")
            self.status = (f"frame {msg.frame_no}  fps {msg.fps:.1f}  "
                           f"raw {'%.1f' % msg.raw_mm if msg.raw_valid else 'invalid (' + msg.reason + ')'}  "
                           f"filtered {'%.1f' % msg.filt_mm if msg.filt_valid else 'invalid'}"
                           f"{'  BRIDGED' if msg.bridged else ''}")

    def run(self, app) -> None:
        import matplotlib.pyplot as plt
        from matplotlib.animation import FuncAnimation

        g = app.cfg["geometry"]
        y0, y1, _, _ = g["ball_strip"]
        my0 = g["mark_band"][0]
        fig, (ax_img, ax) = plt.subplots(2, 1, figsize=(10, 6), gridspec_kw={"height_ratios": [1, 3]})
        fig.canvas.manager.set_window_title("M2 - vision and height estimation")
        im = ax_img.imshow(np.zeros((y1 - my0 + 10, 640, 3), np.uint8), aspect="equal")
        marker = ax_img.axvline(np.nan, color="lime", lw=1.5)
        ax_img.set_yticks([])
        ax_img.set_title("camera strip (left = bottom grille)", fontsize=9)
        (l_truth,) = ax.plot([], [], color="0.6", lw=3, label="true (synthetic)")
        (l_raw,) = ax.plot([], [], ".", ms=3, color="tab:orange", label="raw")
        (l_filt,) = ax.plot([], [], color="tab:blue", lw=1.5, label="filtered")
        (l_br,) = ax.plot([], [], "o", ms=5, mfc="none", color="tab:red", label="bridged")
        ax.set_xlabel("capture time, s")
        ax.set_ylabel("height, mm")
        ax.legend(loc="upper left", fontsize=8)
        ax.grid(alpha=0.3)
        txt = fig.text(0.01, 0.01, "", fontsize=9, family="monospace")

        def update(_):
            with self.lock:
                if not self.t:
                    return ()
                t = np.array(self.t)
                for line, d in ((l_truth, self.truth), (l_raw, self.raw), (l_filt, self.filt), (l_br, self.bridged)):
                    line.set_data(t, np.array(d))
                if self.image is not None:
                    im.set_data(self.image[my0 - 5:y1 + 5, :, ::-1])
                marker.set_xdata([self.col, self.col])
                txt.set_text(self.status)
            ax.set_xlim(t[0], max(t[0] + 1.0, t[-1]))
            vals = np.concatenate([np.array(self.raw), np.array(self.filt), np.array(self.truth)])
            vals = vals[np.isfinite(vals)]
            if vals.size:
                ax.set_ylim(vals.min() - 30, vals.max() + 30)
            return (l_truth, l_raw, l_filt, l_br, im, marker, txt)

        anim = FuncAnimation(fig, update, interval=50, cache_frame_data=False)
        plt.tight_layout(rect=(0, 0.03, 1, 1))
        plt.show()
        _ = anim
        app.stop_evt.set()
