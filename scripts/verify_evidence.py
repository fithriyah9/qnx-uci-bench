#!/usr/bin/env python3
"""Recompute every published SCHED_FIFO repeatability number from the raw
per-query samples committed under evidence/ — no trust required.

For each of the six A/B series (the submitted 2026-12-03 run plus the five
fresh runs of 2026-12-08/09) this script:
  * recomputes the engine_time statistics (min/p50/p95/p99/max/mean/stdev/
    jitter) from the raw `samples` arrays, using the exact percentile
    definition of host/bench.py, and checks them against the summary
    blocks stored in the same JSON files;
  * recomputes the SCHED_FIFO vs SCHED_OTHER deltas for p50, p99, max and
    jitter and checks the direction (FIFO strictly better) on all four;
  * recomputes the fresh-run median deltas and compares every figure
    against the table published in evidence/repeatability-2026-12-09.md
    (and quoted on the Devpost page).

Exit code 0 means every published number reproduces from the raw data.
Usage: python3 scripts/verify_evidence.py [--evidence-dir evidence]
"""

import argparse
import json
import math
import os
import statistics
import sys

# file -> published deltas in % (p50, p99, max, jitter), from
# evidence/repeatability-2026-12-09.md, rounded to 0.1 as published.
RUNS = [
    ("fifo-series-2026-12-04.json", "submitted 2026-12-03",
     (-33.3, -34.5, -33.5, -36.1)),
    ("fifo-series-2026-12-08.json", "fresh 2026-12-08 #1",
     (-12.4, -9.7, -8.8, -4.6)),
    ("fifo-series-2026-12-08-run2.json", "fresh 2026-12-08 #2",
     (-13.0, -10.4, -10.4, -6.2)),
    ("fifo-series-2026-12-09-run3.json", "fresh 2026-12-09 #3",
     (-26.6, -36.5, -38.7, -50.4)),
    ("fifo-series-2026-12-09-run4.json", "fresh 2026-12-09 #4",
     (-13.7, -21.6, -22.3, -34.0)),
    ("fifo-series-2026-12-09-run5.json", "fresh 2026-12-09 #5",
     (-12.6, -18.3, -18.6, -27.3)),
]
# published fresh-run (5 runs) median deltas in %: p50, p99, max, jitter
PUBLISHED_FRESH_MEDIANS = (-13.0, -18.3, -18.6, -27.3)
TOL_STAT = 0.011   # stored summaries are rounded to 3 decimals
TOL_DELTA = 0.15   # published deltas are rounded to 0.1


def percentile(sorted_vals, pct):
    if not sorted_vals:
        return 0.0
    k = (len(sorted_vals) - 1) * (pct / 100.0)
    lo = math.floor(k)
    hi = math.ceil(k)
    if lo == hi:
        return sorted_vals[int(k)]
    return sorted_vals[lo] * (hi - k) + sorted_vals[hi] * (k - lo)


def block(vals):
    vals = sorted(vals)
    mean = sum(vals) / len(vals)
    var = sum((x - mean) ** 2 for x in vals) / len(vals)
    return {
        "min": round(vals[0], 3),
        "p50": round(percentile(vals, 50), 3),
        "p95": round(percentile(vals, 95), 3),
        "p99": round(percentile(vals, 99), 3),
        "max": round(vals[-1], 3),
        "mean": round(mean, 3),
        "stdev": round(math.sqrt(var), 3),
        "jitter_p99_minus_p50": round(percentile(vals, 99)
                                      - percentile(vals, 50), 3),
    }


def main():
    ap = argparse.ArgumentParser()
    # Default resolves relative to this script's repo, not the caller's
    # cwd, so the verifier also works when invoked from outside the repo
    # (e.g. `python3 /path/to/scripts/verify_evidence.py` from `/`).
    default_evidence = os.path.join(
        os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
        "evidence")
    ap.add_argument("--evidence-dir", default=default_evidence)
    args = ap.parse_args()

    failures = []
    fresh_deltas = []  # per fresh run: (p50, p99, max, jitter) in %
    total_queries = 0

    def check(ok, label, detail=""):
        print(("PASS  " if ok else "FAIL  ") + label
              + ((" — " + detail) if detail else ""))
        if not ok:
            failures.append(label)

    for fname, label, published in RUNS:
        path = os.path.join(args.evidence_dir, fname)
        with open(path) as fh:
            data = json.load(fh)
        deltas = []
        for series_name in ("realtime_off", "realtime_on"):
            series = data["series"][series_name]
            samples = series["samples"]
            total_queries += len(samples)
            recomputed = block([s["engine_time_ms"] for s in samples])
            stored = series["engine_time_ms"]
            bad = [k for k in recomputed
                   if abs(recomputed[k] - stored[k]) > TOL_STAT]
            check(not bad,
                  f"{label} / {series_name}: summary reproduces from "
                  f"{len(samples)} raw samples",
                  ("mismatch on " + ", ".join(bad)) if bad else "")
            if series_name == "realtime_off":
                off = recomputed
            else:
                on = recomputed
        for key, pub in zip(("p50", "p99", "max", "jitter_p99_minus_p50"),
                            published):
            delta = (on[key] - off[key]) / off[key] * 100.0
            deltas.append(delta)
            check(on[key] < off[key],
                  f"{label}: SCHED_FIFO better on {key}",
                  f"delta {delta:+.1f}% (published {pub:+.1f}%)")
            check(abs(delta - pub) <= TOL_DELTA,
                  f"{label}: {key} delta matches published value",
                  f"recomputed {delta:+.2f}% vs published {pub:+.1f}%")
        if not label.startswith("submitted"):
            fresh_deltas.append(tuple(deltas))

    medians = tuple(statistics.median(col) for col in zip(*fresh_deltas))
    for name, got, pub in zip(("p50", "p99", "max", "jitter"),
                              medians, PUBLISHED_FRESH_MEDIANS):
        check(abs(got - pub) <= TOL_DELTA,
              f"fresh-run median {name} delta matches published",
              f"recomputed {got:+.2f}% vs published {pub:+.1f}%")

    print()
    print(f"Total raw queries re-checked: {total_queries} "
          f"(6 runs x 40, both scheduling classes)")
    if failures:
        print(f"RESULT: FAIL — {len(failures)} check(s) did not reproduce")
        return 1
    print("RESULT: PASS — every published repeatability number reproduces "
          "from the committed raw samples")
    return 0


if __name__ == "__main__":
    sys.exit(main())
