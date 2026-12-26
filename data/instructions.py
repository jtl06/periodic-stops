#!/usr/bin/env python3
"""Prints how much each instruction counts, from the instructions-*.csv files.

Every row is a loop of 8 cycles: "count" times the instruction, next to plain loads and integer adds of the same width,
and in some loops one 256-bit floating-point add for a higher license. Rows without an instruction have only the rest.

Ice Lake: 9 loads of 512 bits fit into 8 cycles, so a loop over the limit takes 8/9 cycle for each unit of weight.
Sapphire and Emerald Rapids: at license 3 the time of loops that stop is a line in their weight. The line is fitted to
the loops without an extra instruction, where a 256-bit load is 1 and a 256-bit integer add 0.82 (from fit.py)."""
import csv
import os
import statistics

HERE = os.path.dirname(os.path.abspath(__file__))


def read(name):
    rows = list(csv.DictReader(open(os.path.join(HERE, "instructions-%s.csv" % name))))
    for r in rows:
        r.update({k: float(r[k]) for k in ("count", "loads", "adds", "float_adds", "cycles", "empty_percent")})
    return rows


rows = read("icelake")
alone = {(r["instruction"], r["count"]): r["cycles"] for r in rows if r["loads"] == 0}
print("Ice Lake, 512-bit load = 1")
for r in rows:
    if r["loads"] == 12 and r["instruction"]:
        slow = alone[r["instruction"], r["count"]] > 10.67 and r["kind"] != "gather"
        weight = "too slow by itself" if slow else "%.2f" % ((r["cycles"] * 9 / 8 - 12) / r["count"])
        print("  %-22s %-26s x%-3d %s" % (r["kind"], r["instruction"], r["count"], weight))

for name in ("sapphirerapids", "emeraldrapids"):
    rows = [r for r in read(name) if r["width"] == "256" and r["float_adds"] and r["empty_percent"] > 1]
    base = [r for r in rows if not r["instruction"]]
    slope, start = statistics.linear_regression([r["loads"] + 0.82 * r["adds"] for r in base], [r["cycles"] for r in base])
    print("\n%s, license 3, 256-bit load = 1" % name)
    for r in rows:
        if r["instruction"]:
            weight = ((r["cycles"] - start) / slope - r["loads"] - 0.82 * r["adds"]) / r["count"]
            print("  %-22s %-26s x%-3d %.2f" % (r["kind"], r["instruction"], r["count"], weight))
