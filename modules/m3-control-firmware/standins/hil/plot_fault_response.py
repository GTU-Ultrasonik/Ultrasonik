import matplotlib.pyplot as plt
import numpy as np
from pathlib import Path

scenarios = [
    "Camera Loss",
    "Bridged Only",
    "M1 Fault",
    "Emergency Stop",
    "Fan State Lost"
]

measured = [185, 185, 1, 1, 91]
limits = [200, 200, 100, 100, 100]

y = np.arange(len(scenarios))

fig, ax = plt.subplots(figsize=(11, 5))

ax.barh(
    y, limits,
    height=0.6,
    color="#e2e8f0",
    label="Acceptance limit"
)

ax.barh(
    y, measured,
    height=0.35,
    color="#16a34a",
    label="Measured response"
)

for i, (value, limit) in enumerate(
    zip(measured, limits)
):
    ax.text(
        value + 3,
        i,
        f"{value} ms",
        va="center",
        fontsize=10
    )

    ax.vlines(
        limit,
        i - 0.35,
        i + 0.35,
        color="red",
        linestyle="--"
    )

ax.set_yticks(y, scenarios)
ax.invert_yaxis()

ax.set_xlim(0, 225)
ax.set_xlabel("Command Disable Response (ms)")

ax.set_title(
    "Ultrasonik — M3 Fault Response\n"
    "Virtual HIL | Seed 21 | 5/5 PASS",
    fontweight="bold"
)

ax.grid(axis="x", alpha=0.2)
ax.legend(loc="lower right")

fig.tight_layout()

output = (
    Path(__file__).resolve().parents[2]
    / "reports"
    / "generated"
    / "fault_response_virtual.png"
)

output.parent.mkdir(parents=True, exist_ok=True)

fig.savefig(output, dpi=200)
print(f"Saved: {output}")

plt.show()