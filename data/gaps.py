#!/usr/bin/env python3
"""Lengths and spacing of the gaps in records-servers.jsonl (cycles between neighboring loop branches, 31 per recording).

A gap is the time beyond the 8 cycles that each copy of the loop body needs; gaps under 4 cycles (one copy) or 20 (eight
copies) are ignored. The records do not say where in its interval a gap lies; here it comes first."""
import json
import os
from collections import Counter
from statistics import mean, median

for line in open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "records-servers.jsonl")):
    r = json.loads(line)
    work, least = 8 * r["copies"], 4 if r["copies"] == 1 else 20
    gaps, busy, spacing = [], [], {48: [], 90: []}
    for sample in r["cycles"]:
        t, last = 0, {}
        for d in sample:
            gap = d - work
            if gap >= least:
                gaps.append(gap)
                if "any" in last: busy.append(t - last["any"])
                last["any"] = t + gap
            for limit in spacing:
                if gap >= limit:
                    if limit in last: spacing[limit].append(t - last[limit])
                    last[limit] = t + gap
            t += d
    long, short = [g for g in gaps if g >= 48], [g for g in gaps if g < 48]
    print("%s, %s, %d cop%s per branch" % (r["chip"], r["loop"], r["copies"], "y" if r["copies"] == 1 else "ies"))
    print("  gaps of 48 cycles or more: %d, rounded to 8:" % len(long), ", ".join("%d (%d)" % x for x in Counter(8 * round(g / 8) for g in long).most_common(4)))
    print("  shorter gaps: %d, median %d" % (len(short), median(short) if short else 0))
    if r["copies"] == 1: print("  between two gaps of any length: median %d cycles" % median(busy))
    else: print("  from the end of a gap to the start of the next, mean:", ", ".join("%d cycles (gaps of %d or more)" % (mean(v), k) for k, v in spacing.items() if len(v) > 50))
