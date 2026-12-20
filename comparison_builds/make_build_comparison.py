"""Draw build_comparison.png from builds.json (WMF_CUBE / WMF_CUBE_SWIR50 at 100 and 200 MHz).

    python3 make_build_comparison.py      # needs matplotlib

Panels (one measure per panel, shared build order and colours):
  time per scene, energy per scene, device utilisation per resource.
"""

import json
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

HERE = Path(__file__).resolve().parent
# Reference categorical palette, slots 1-3 (validated all-pairs in light mode); text stays in text inks.
SERIES = ["#257de0", "#f47230", "#00b894"]
TEXT, TEXT_2, GRID = "#191919", "#666666", "#e6e6e6"
BAR = 0.62


def style(ax):
    for side in ("top", "right", "left"):
        ax.spines[side].set_visible(False)
    ax.spines["bottom"].set_color(GRID)
    ax.tick_params(colors=TEXT_2, length=0, labelsize=9)
    ax.xaxis.grid(True, color=GRID, linewidth=0.8)
    ax.set_axisbelow(True)


def hbar_panel(ax, builds, key, title, fmt):
    names = [b["name"] for b in builds]
    values = [b[key] for b in builds]
    y = range(len(builds))[::-1]
    ax.barh(list(y), values, height=BAR, color=SERIES[: len(builds)], edgecolor="white", linewidth=2)
    for yi, v in zip(y, values):
        ax.text(v, yi, "  " + fmt(v), va="center", ha="left", color=TEXT, fontsize=9)
    ax.set_yticks(list(y), names, color=TEXT, fontsize=9)
    ax.set_xlim(0, max(values) * 1.3)
    ax.set_title(title, loc="left", color=TEXT, fontsize=10.5, pad=8)
    style(ax)


def utilisation_panel(ax, builds, resources, device):
    n = len(builds)
    width = 0.8 / n
    for i, build in enumerate(builds):
        xs = [r + (i - (n - 1) / 2) * width for r in range(len(resources))]
        values = [build["utilisation_percent"][res] for res in resources]
        ax.bar(xs, values, width=width, color=SERIES[i], edgecolor="white", linewidth=2, label=build["name"])
        for x, v in zip(xs, values):
            ax.text(x, v + 0.5, f"{v:.0f}", ha="center", va="bottom", color=TEXT, fontsize=8)
    ax.set_xticks(range(len(resources)), resources, color=TEXT, fontsize=9)
    top = max(max(b["utilisation_percent"].values()) for b in builds)
    ax.set_ylim(0, min(100, top * 1.3))
    ax.set_ylabel(f"% of {device}", color=TEXT_2, fontsize=9)
    ax.set_title("Device utilisation after place & route", loc="left", color=TEXT, fontsize=10.5, pad=8)
    for side in ("top", "right", "left"):
        ax.spines[side].set_visible(False)
    ax.spines["bottom"].set_color(GRID)
    ax.tick_params(colors=TEXT_2, length=0, labelsize=9)
    ax.yaxis.grid(True, color=GRID, linewidth=0.8)
    ax.set_axisbelow(True)
    ax.legend(frameon=False, fontsize=9, loc="upper left", ncol=n, labelcolor=TEXT)


def main() -> None:
    data = json.loads((HERE / "builds.json").read_text())
    builds = data["builds"]
    fig = plt.figure(figsize=(12, 7.2))
    grid = fig.add_gridspec(2, 2, height_ratios=[1, 1.25], hspace=0.45, wspace=0.55)
    hbar_panel(fig.add_subplot(grid[0, 0]), builds, "scene_seconds",
               "Time per scene (1280 × 1242 px, RTL sim cycles)", lambda v: f"{v:.2f} s")
    hbar_panel(fig.add_subplot(grid[0, 1]), builds, "scene_joules",
               "Energy per scene (Vivado vectorless power × time)", lambda v: f"{v:.1f} J")
    utilisation_panel(fig.add_subplot(grid[1, :]), builds, data["resources"], data["device"].split("-")[0])
    borrowed = [b["name"] for b in builds if "cycles_source" in b and data["device"].split("-")[0] not in b["cycles_source"]]
    if borrowed:
        fig.text(0.125, 0.03, f"{', '.join(borrowed)}: time and energy use cycle counts simulated on the xczu4cg build.",
                 color=TEXT_2, fontsize=9)
    fig.savefig(HERE / "build_comparison.png", dpi=150, bbox_inches="tight", facecolor="white")
    print("wrote", HERE / "build_comparison.png")


if __name__ == "__main__":
    main()
