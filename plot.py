#!/usr/bin/env python3
"""Draws servers-*.png and hosts-*.png from data/records.json: cycles between neighboring loop branches, from branch records.

To get such a list from your own recording:  perf script -F brstack | ./plot.py read
It prints one line per sample, oldest interval first. A sample counts if it has at least 30 records, all of the same branch
and all with a cycle count; the oldest record is left out.

A branch record only says how long a piece of work took. An interval longer than the work needs (8 cycles per copy of the
loop body) is drawn as a gap of the extra length, followed by the work. Where the gap lies within the interval is not known."""
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
THEMES = {"dark": dict(bg="#090a09", text="#e3d6bc", dim="#8f8776", fill="#a9bd52", grid="#202320", head="#b4dba5"),
          "light": dict(bg="#ffffff", text="#1c1f1a", dim="#6b665a", fill="#56700f", grid="#d6d2c4", head="#3c6e2b")}


def read():
    samples = used = 0
    for line in sys.stdin:
        entries = [e.split("/") for e in line.split()]
        if not entries: continue
        samples += 1
        if len(entries) < 30 or any(len(e) < 6 for e in entries) or len({(e[0], e[1]) for e in entries}) > 1: continue
        cycles = [e[5] for e in entries[:-1]]  # the oldest one is often wrong
        if not all(c.isdigit() and int(c) > 0 for c in cycles): continue
        used += 1
        print(*cycles[::-1])
    print("%d of %d samples used" % (used, samples), file=sys.stderr)
    if not used: sys.exit("no sample has 30 or more records of one branch, all with cycles")


def draw(name, end, step, least, title, note, theme):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib import font_manager
    if any(f.name == "IBM Plex Mono" for f in font_manager.fontManager.ttflist): plt.rcParams["font.family"] = "IBM Plex Mono"
    c, panels = THEMES[theme], [p for p in json.load(open(os.path.join(HERE, "data", "records.json"))) if p["graph"] == name]
    n = len(panels); h = 1.5 + 1.62 * n
    fig, axes = plt.subplots(n, 1, figsize=(10, h), sharex=True, facecolor=c["bg"])
    for a, p in zip(axes, panels):
        work, x = 8 * p["copies"], 0
        a.set_facecolor(c["bg"])
        for d in p["cycles"][0][1:]:
            gap = d - work if d - work >= least else 0
            a.bar(x + gap, 2 * work / (d - gap), width=d - gap, align="edge", color=c["fill"], linewidth=0, zorder=2)
            if gap >= .04 * end and x + gap <= end: a.text(x + gap / 2, 1, "%d" % gap, ha="center", va="center", fontsize=9.5, color=c["text"], zorder=3)
            x += d
        assert x >= end
        a.set_xlim(0, end); a.set_ylim(0, 2.35); a.set_yticks([0, 2]); a.set_xticks(range(0, end + 1, step))
        a.axhline(2, color=c["grid"], lw=.8, zorder=0)
        for k in ("top", "right", "left"): a.spines[k].set_visible(False)
        a.spines["bottom"].set_color(c["dim"]); a.tick_params(length=0, colors=c["dim"], labelsize=9)
        t = a.text(0, 1.07, p["chip"], transform=a.transAxes, color=c["head"], fontsize=11, fontweight=600)
        a.annotate("  " + p["note"], xy=(1, 0), xycoords=t, color=c["dim"], fontsize=9.5, va="bottom")
    top, bottom = 1 - .88 / h, .72 / h
    fig.text(.018, (top + bottom) / 2, "vector loads per cycle", rotation=90, ha="center", va="center", color=c["dim"], fontsize=9.5)
    axes[-1].set_xlabel("cycles", color=c["dim"], fontsize=9.5)
    fig.text(.065, 1 - .36 / h, title, color=c["text"], fontsize=14, fontweight=600)
    fig.text(.065, .1 / h, note, color=c["dim"], fontsize=8.2)
    fig.subplots_adjust(left=.065, right=.975, top=top, bottom=bottom, hspace=.5)
    fig.savefig(os.path.join(HERE, "%s-%s.png" % (name, theme)), dpi=165, facecolor=c["bg"])


if sys.argv[1:] == ["read"]:
    read()
else:
    for t in THEMES:
        draw("servers", 2000, 250, 10, "Full speed for about 1,000 cycles, then a stop", "Reconstructed from branch records of zmm_3, eight copies per branch. A gap is the time beyond the 64 cycles of its work (10 or more).", t)
        draw("hosts", 240, 40, 4, "Full speed, then a stop", "Reconstructed from branch records, one recording each. A gap is the time beyond the 8 cycles of an iteration (4 cycles or more).", t)
