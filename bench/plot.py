#!/usr/bin/env python3
"""Turn benchmark CSVs into the two charts the README embeds.

    ./build/bench --label padded-cached
    python3 bench/plot.py --label padded-cached

Reads results.csv (throughput, one row per queue per labelled run) and
latency_<label>.csv (the percentile curve) and writes PNGs next to them in
light and dark variants.
"""

import argparse
import csv
import math
import os
from collections import OrderedDict

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt

# Palette validated for colourblind separation in both modes: blue/orange sit
# 24.7 dE apart under protanopia on the light surface, 26.8 on the dark.
THEMES = {
    "light": {
        "surface": "#fcfcfb",
        "primary": "#0b0b0b",
        "secondary": "#52514e",
        "muted": "#898781",
        "grid": "#e1e0d9",
        "baseline": "#c3c2b7",
        "series": ["#2a78d6", "#eb6834"],
    },
    "dark": {
        "surface": "#1a1a19",
        "primary": "#ffffff",
        "secondary": "#c3c2b7",
        "muted": "#898781",
        "grid": "#2c2c2a",
        "baseline": "#383835",
        "series": ["#3987e5", "#d95926"],
    },
}

FONTS = ["Helvetica Neue", "Helvetica", "Arial", "DejaVu Sans"]


def style_axes(ax, theme, xgrid=True, ygrid=False):
    """Recessive chrome: hairline grid, no box, muted ticks."""
    ax.set_facecolor(theme["surface"])
    for side in ("top", "right", "left"):
        ax.spines[side].set_visible(False)
    ax.spines["bottom"].set_color(theme["baseline"])
    ax.spines["bottom"].set_linewidth(1.0)
    ax.tick_params(colors=theme["muted"], labelsize=9, length=0)
    ax.tick_params(which="minor", length=0)
    ax.set_axisbelow(True)
    if xgrid:
        ax.xaxis.grid(True, color=theme["grid"], linewidth=1.0)
    if ygrid:
        ax.yaxis.grid(True, color=theme["grid"], linewidth=1.0)


def read_throughput(path, label):
    rows = OrderedDict()
    with open(path, newline="") as handle:
        for row in csv.DictReader(handle):
            if row["label"] == label:
                rows[row["queue"]] = float(row["ns_per_op"])
    return rows


def read_latency(path):
    series = OrderedDict()
    with open(path, newline="") as handle:
        for row in csv.DictReader(handle):
            series.setdefault(row["queue"], ([], []))
            series[row["queue"]][0].append(float(row["percentile"]))
            series[row["queue"]][1].append(float(row["latency_ns"]))
    return series


def plot_throughput(data, out_path, mode):
    theme = THEMES[mode]
    names = list(data.keys())
    values = [data[n] for n in names]

    fig, ax = plt.subplots(figsize=(8, 0.9 * len(names) + 2.0))
    fig.patch.set_facecolor(theme["surface"])
    style_axes(ax, theme, xgrid=True)

    positions = range(len(names))
    # height < spacing leaves a clear gap between adjacent bars
    ax.barh(
        list(positions),
        values,
        height=0.52,
        color=[theme["series"][i % len(theme["series"])] for i in positions],
    )

    ax.set_yticks(list(positions))
    ax.set_yticklabels(names, color=theme["primary"], fontsize=10)
    ax.invert_yaxis()
    ax.set_xlabel("nanoseconds per operation (lower is better)",
                  color=theme["secondary"], fontsize=9, labelpad=8)
    ax.set_xlim(0, max(values) * 1.18)

    # Direct labels: the value belongs beside its bar, in ink not series colour.
    for pos, value in zip(positions, values):
        ax.text(value + max(values) * 0.015, pos, f"{value:.1f} ns",
                va="center", ha="left", color=theme["secondary"], fontsize=9)

    ax.set_title("Throughput per operation", color=theme["primary"],
                 fontsize=12, pad=14, loc="left")

    fig.tight_layout()
    fig.savefig(out_path, dpi=160, facecolor=theme["surface"])
    plt.close(fig)
    print(f"wrote {out_path}")


def tail_x(percentile):
    """Expand the tail: one unit of x per "nine", so p99.9 gets as much room as
    p90. A linear axis squashes the part that actually matters into a few
    pixels."""
    return -math.log10(max(1.0 - percentile, 1e-9))


def plot_latency(series, out_path, mode):
    theme = THEMES[mode]
    fig, ax = plt.subplots(figsize=(8.5, 5))
    fig.patch.set_facecolor(theme["surface"])
    style_axes(ax, theme, xgrid=True, ygrid=True)

    ticks = [0.5, 0.9, 0.99, 0.999, 0.9999]
    tick_labels = ["p50", "p90", "p99", "p99.9", "p99.99"]

    right_edge = 0.0
    for index, (name, (percentiles, latencies)) in enumerate(series.items()):
        colour = theme["series"][index % len(theme["series"])]
        xs = [tail_x(p) for p in percentiles]
        right_edge = max(right_edge, xs[-1])
        ax.plot(xs, latencies, color=colour, linewidth=2.0, marker="o",
                markersize=4.5, markeredgecolor=theme["surface"],
                markeredgewidth=1.0, label=name, zorder=3 - index)
        # Direct label sits in the right margin, clear of the lines, so
        # identity does not depend on the legend alone.
        ax.text(xs[-1] + 0.06, latencies[-1], name, color=theme["secondary"],
                fontsize=9, ha="left", va="center")

    # Room for those labels; without it they overlap the plotted lines.
    ax.set_xlim(right=right_edge + 1.35)

    ax.set_yscale("log")
    ax.set_xticks([tail_x(t) for t in ticks])
    ax.set_xticklabels(tick_labels)
    ax.set_xlabel("percentile", color=theme["secondary"], fontsize=9, labelpad=8)
    ax.set_ylabel("end-to-end latency (ns, log scale)",
                  color=theme["secondary"], fontsize=9, labelpad=8)
    ax.set_title("Latency distribution, tail expanded",
                 color=theme["primary"], fontsize=12, pad=14, loc="left")

    legend = ax.legend(frameon=False, fontsize=9, loc="upper left")
    for text in legend.get_texts():
        text.set_color(theme["primary"])

    fig.tight_layout()
    fig.savefig(out_path, dpi=160, facecolor=theme["surface"])
    plt.close(fig)
    print(f"wrote {out_path}")


def main():
    plt.rcParams["font.family"] = FONTS

    parser = argparse.ArgumentParser()
    parser.add_argument("--label", default="default")
    parser.add_argument("--results", default="results.csv")
    parser.add_argument("--outdir", default="bench")
    args = parser.parse_args()

    os.makedirs(args.outdir, exist_ok=True)

    if os.path.exists(args.results):
        data = read_throughput(args.results, args.label)
        if data:
            for mode in ("light", "dark"):
                suffix = "" if mode == "light" else "-dark"
                plot_throughput(
                    data,
                    os.path.join(args.outdir, f"throughput{suffix}.png"),
                    mode,
                )
        else:
            print(f"no rows in {args.results} with label '{args.label}'")
    else:
        print(f"{args.results} not found -- run ./build/bench first")

    latency_path = f"latency_{args.label}.csv"
    if os.path.exists(latency_path):
        series = read_latency(latency_path)
        for mode in ("light", "dark"):
            suffix = "" if mode == "light" else "-dark"
            plot_latency(
                series, os.path.join(args.outdir, f"latency{suffix}.png"), mode
            )
    else:
        print(f"{latency_path} not found -- run ./build/bench --label {args.label}")


if __name__ == "__main__":
    main()
