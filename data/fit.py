#!/usr/bin/env python3
"""Fits one weight per kind of instruction and one limit per power license to the limits-*.csv files.

Every row is a loop of 8 cycles: how many of each instruction it has, the license that the counters showed for at least
90 % of the time, cycles per iteration, and the share of cycles in which nothing was dispatched. A loop "stops" if that
share is over 1 %. The model: a loop stops if the sum of its weights is over the limit of its license.

Fitted on the rows of the set "fit"; the rows of the set "test" are random mixes that are not among them.
Sapphire and Emerald Rapids are fitted together, on the loops in which both agree. Needs numpy and scipy."""
import csv
import os

import numpy as np
from scipy.optimize import minimize

HERE = os.path.dirname(os.path.abspath(__file__))


def read(name):
    rows = list(csv.DictReader(open(os.path.join(HERE, "limits-%s.csv" % name))))
    kinds = [k for k in rows[0] if k not in ("set", "loop", "license", "cycles", "empty_percent")]
    return {tuple((k, int(r[k])) for k in kinds if r[k] != "0"): (r["set"], r["license"], float(r["empty_percent"]) > 1) for r in rows}


def fit(name, chips, kinds, licenses):
    data = [read(c) for c in chips]
    ok = lambda mix, d: d[mix][1] in licenses and all(k in kinds for k, _ in mix)
    use = [m for m in data[0] if ok(m, data[0]) and data[0][m][0] == "fit" and all(d.get(m) == data[0][m] for d in data)]
    vec = lambda mixes: np.array([[dict(m).get(k, 0) for k in kinds] for m in mixes], float)
    lic = np.array([[data[0][m][1] == l for l in licenses] for m in use], float)
    stops = np.array([data[0][m][2] for m in use])
    A, sign, n = np.hstack([vec(use) / 8, -lic]), np.where(stops, -1, 1), len(kinds)

    def loss(p):  # logistic, with a very small penalty on the weights
        z = sign * (A @ p)
        return np.logaddexp(0, z).mean() + 2e-5 * (p[:n] ** 2).sum(), A.T @ (sign / (1 + np.exp(-z))) / len(use) + np.r_[4e-5 * p[:n], np.zeros(len(licenses))]

    p = minimize(loss, np.r_[np.full(n, 5.0), np.full(len(licenses), 20.0)], jac=True, method="L-BFGS-B", options=dict(maxiter=20000, maxfun=40000)).x
    weight, limit = p[:n] / p[0], p[n:] * 8 / p[0]
    print("%s: %d loops" % (name, len(use)))
    print("  weights:", ", ".join("%s %.2f" % x for x in zip(kinds, weight)))
    print("  limits: ", ", ".join("license %s: %.1f per 8 cycles" % x for x in zip(licenses, limit)))
    for chip, d in zip(chips, data):
        test = [m for m in d if ok(m, d) and d[m][0] == "test"]
        over = vec(test) @ weight - np.array([limit[licenses.index(d[m][1])] for m in test])
        wrong = (over > 0) != np.array([d[m][2] for m in test])
        print("  %s, random mixes: %d of %d right, the others within %.1f of the limit" % (chip, (~wrong).sum(), len(test), abs(over[wrong]).max()))


YMM = ["load256", "iadd256", "fadd256", "fmul256", "fma256", "store256", "load128", "iadd128", "scalar"]
fit("Alder Lake", ["alderlake"], YMM, ["1", "3"])
fit("Sapphire and Emerald Rapids", ["sapphirerapids", "emeraldrapids"], YMM + ["load512", "iadd512"], ["1", "3"])
