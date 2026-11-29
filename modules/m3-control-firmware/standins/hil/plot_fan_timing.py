import argparse
import csv
from pathlib import Path

import matplotlib.pyplot as plt
import numpy as np


LIMIT_MS = 12.0


def main():
    parser = argparse.ArgumentParser()

    parser.add_argument(
        "csv_file",
        type=Path
    )

    parser.add_argument(
        "--fault-at",
        type=float,
        default=None
    )

    args = parser.parse_args()

    with args.csv_file.open(
        encoding="utf-8"
    ) as f:
        rows = list(csv.DictReader(f))

    valid = [
        r for r in rows
        if r["interval_ms"] != ""
    ]

    if not valid:
        raise ValueError("No timing samples found")

    times = np.array([
        float(r["t_s"]) for r in valid
    ])

    intervals = np.array([
        float(r["interval_ms"]) for r in valid
    ])
    intervals = np.round(intervals, 6)

    seq_delta = np.array([
        int(r["seq_delta"]) for r in valid
    ])

    violations = int(
        np.sum(intervals > LIMIT_MS)
    )

    seq_errors = int(
        np.sum(seq_delta != 1)
    )

    fig, axes = plt.subplots(
        3, 1,
        figsize=(13, 10),
        constrained_layout=True
    )

    # 1. Timing over the complete run

    ax = axes[0]

    ax.plot(
        times,
        intervals,
        linewidth=0.5,
        color="#2563eb"
    )

    ax.axhline(
        LIMIT_MS,
        color="red",
        linestyle="--",
        label="12 ms acceptance limit"
    )

    ax.set_title("Ultrasonik — M3 Fan Command Timing (Virtual HIL)\n")
    ax.set_xlabel("Time (s)")
    ax.set_ylabel("Interval (ms)")
    ax.set_ylim(
        0,
        max(14, intervals.max() + 1)
    )
    ax.legend()
    ax.grid(alpha=0.25)

    # 2. Interval distribution

    ax = axes[1]

    ax.hist(
        intervals,
       bins=np.arange(
        -0.5,
        max(15, np.ceil(intervals.max()) + 1),
        1.0
        ),
        color="#2563eb",
        edgecolor="white"
    )

    ax.axvline(
        LIMIT_MS,
        color="red",
        linestyle="--",
        label="Acceptance limit"
    )

    ax.set_title("Fan Command Interval Distribution")
    ax.set_xlabel("Interval (ms)")
    ax.set_ylabel("Frequency")
    ax.legend()
    ax.grid(alpha=0.25)

    # 3. Sequence integrity

    ax = axes[2]

    ax.plot(
        times,
        seq_delta,
        linewidth=0.8,
        color="#16a34a"
    )

    ax.axhline(
        1,
        linestyle="--",
        color="black",
        label="Expected sequence increment"
    )

    ax.set_title("Sequence Number Integrity")
    ax.set_xlabel("Time (s)")
    ax.set_ylabel("Sequence delta")
    ax.legend()
    ax.grid(alpha=0.25)

    if args.fault_at is not None:
        for ax in (axes[0], axes[2]):
            ax.axvline(
                args.fault_at,
                color="orange",
                linestyle="--"
            )

    fig.suptitle(
        "Ultrasonik — M3 Fan Command Timing\n"
        f"Samples: {len(rows):,} | "
        f"Max: {intervals.max():.3f} ms | "
        f"Violations: {violations} | "
        f"Sequence errors: {seq_errors}",
        fontsize=14,
        fontweight="bold"
    )

    output = args.csv_file.with_suffix(".png")

    fig.savefig(
        output,
        dpi=200,
        bbox_inches="tight"
    )

    print(f"Samples: {len(rows)}")
    print(f"Mean: {intervals.mean():.3f} ms")
    print(f"Max: {intervals.max():.3f} ms")
    print(f"P95: {np.percentile(intervals, 95):.3f} ms")
    print(f"P99: {np.percentile(intervals, 99):.3f} ms")
    print(f"Timing violations: {violations}")
    print(f"Sequence errors: {seq_errors}")
    print(f"Saved: {output}")
    mask = (times >= 100) & (times <= 101)

    if np.any(mask):
        fig_zoom, ax = plt.subplots(figsize=(13, 4))

        ax.plot(
            times[mask],
            intervals[mask],
            marker=".",
            linewidth=0.8,
            color="#2563eb"
        )

        ax.axhline(
            12,
            color="red",
            linestyle="--",
            label="12 ms acceptance limit"
        )

        ax.set_title("Fan Command Timing — 1 Second Detail")
        ax.set_xlabel("Time (s)")
        ax.set_ylabel("Interval (ms)")
        ax.set_ylim(0, 14)
        ax.legend()
        ax.grid(alpha=0.25)

        fig_zoom.tight_layout()

        fig_zoom.savefig(
            output.with_name(output.stem + "_zoom.png"),
            dpi=200,
            bbox_inches="tight"
        )
    plt.show()


if __name__ == "__main__":
    main()