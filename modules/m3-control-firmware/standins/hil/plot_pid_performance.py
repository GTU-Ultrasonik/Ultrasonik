from pathlib import Path

import matplotlib.pyplot as plt
import numpy as np


ROOT = (
    Path(__file__).resolve().parents[2]
    / "reports"
    / "generated"
)


def load(filename):
    return np.genfromtxt(
        ROOT / filename,
        delimiter=",",
        names=True,
        dtype=None,
        encoding="utf-8"
    )


def save(fig, filename):
    path = ROOT / filename

    fig.tight_layout()
    fig.savefig(path, dpi=200)

    print(f"Saved: {path}")


def plot_hold_group(cases, title, filename, tolerance):

    fig, axes = plt.subplots(
        len(cases), 1,
        figsize=(12, 9)
    )

    for ax, (label, file, target) in zip(axes, cases):

        d = load(file)

        t = d["t_s"]
        h = d["true_h_mm"]

        mask = t >= 15
        error = h[mask] - target

        ax.plot(
            t[mask],
            error,
            color="#2563eb",
            linewidth=0.8,
            label="Height error"
        )

        ax.axhline(0, color="black", linestyle="--")

        ax.axhline(
            tolerance,
            color="red",
            linestyle="--"
        )

        ax.axhline(
            -tolerance,
            color="red",
            linestyle="--"
        )

        mae = np.mean(np.abs(error))
        max_error = np.max(np.abs(error))
        p2p = np.ptp(error)

        ax.set_title(
            f"{label} | MAE: {mae:.2f} mm | "
            f"Max error: {max_error:.2f} mm"
        )

        ax.set_ylabel("Error (mm)")
        ax.set_xlabel("Time (s)")
        ax.grid(alpha=0.25)

        print(
            f"{label}: "
            f"MAE={mae:.2f}, "
            f"MaxAbs={max_error:.2f}, "
            f"P2P={p2p:.2f} mm"
        )

    fig.suptitle(
        title,
        fontsize=14,
        fontweight="bold"
    )

    save(fig, filename)


# R3.8 — Three hold heights

hold_cases = [
    (
        "Target: 300 mm",
        "hil_hold_virtual_2026-11-29_19-06-14.csv",
        300
    ),
    (
        "Target: 500 mm",
        "hil_hold_virtual_2026-11-29_19-06-16.csv",
        500
    ),
    (
        "Target: 700 mm",
        "hil_hold_virtual_2026-11-29_19-06-18.csv",
        700
    )
]

plot_hold_group(
    hold_cases,
    "R3.8 — Hold Performance | Virtual HIL",
    "r38_hold_performance.png",
    30
)


# R3.8 — Step response

d = load(
    "hil_step_virtual_2026-11-29_19-06-21.csv"
)

t = d["t_s"]
h = d["true_h_mm"]
ref = d["ref_mm"]

fig, ax = plt.subplots(figsize=(12, 5))

ax.plot(t, h, label="Simulated ball height")
ax.plot(t, ref, "--", label="Target height")

ax.axvline(
    15,
    color="black",
    linestyle="--",
    label="Step applied"
)

ax.fill_between(
    t,
    480,
    520,
    where=t >= 15,
    color="green",
    alpha=0.12,
    label="Settling band (±20 mm)"
)

ax.set_xlim(13, 25)

ax.set_title(
    "R3.8 — Step Response: 300 to 500 mm\n"
    "Virtual HIL"
)

ax.set_xlabel("Time (s)")
ax.set_ylabel("Height (mm)")
ax.grid(alpha=0.25)
ax.legend()

mask = t >= 19

print(
    "Step steady-state maximum error:",
    np.max(np.abs(h[mask] - 500))
)

save(fig, "r38_step_response.png")


# R3.9 — Robustness

robustness_cases = [
    (
        "Model scale: 0.7",
        "hil_hold_virtual_2026-11-29_19-06-32.csv",
        500
    ),
    (
        "Model scale: 1.0",
        "hil_hold_virtual_2026-11-29_19-06-34.csv",
        500
    ),
    (
        "Model scale: 1.3",
        "hil_hold_virtual_2026-11-29_19-06-36.csv",
        500
    )
]

plot_hold_group(
    robustness_cases,
    "R3.9 — Robustness | Virtual HIL\n"
    "Gaussian noise sigma = 5 mm | Frame drop = 5%",
    "r39_robustness.png",
    50
)

plt.show()