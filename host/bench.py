#!/usr/bin/env python3
"""
bench.py - qnx-uci-bench host tool.

Drives a UCI chess engine (the qnx-uci-bench target agent) through a
fixed suite of positions and measures *response latency determinism*:
for every position it sends `go nodes N` (a fixed, reproducible amount
of search work) and timestamps how long the engine takes to answer
with `bestmove`.

Because the work per query is fixed and the search is deterministic,
latency spread is OS scheduling noise: p50/p95/p99/max, jitter and
deadline misses are exactly the numbers that separate a general-purpose
OS from a real-time OS. Run it against the Linux build and against the
QNX 8.0 build (same source, qcc, QEMU x86_64) and it emits a comparison
report in JSON + HTML.

Usage:
    python3 host/bench.py --engine ./qub-engine --label linux \
        [--engine2 ./qub-engine-nto --label2 qnx] \
        [--nodes 200000] [--repeats 3] [--deadline-ms 100] \
        [--out report] [--positions host/positions.txt]

For a QNX target inside QEMU, pass a wrapper command as --engine2, e.g.
a script that boots/attaches QEMU and bridges stdio to the guest shell
(see scripts/run-qemu.sh). The tool only needs a command whose
stdin/stdout speak UCI.

Exit code 0 on success, 1 on engine/protocol failure.
"""

import argparse
import html
import json
import math
import shlex
import subprocess
import sys
import time


def percentile(sorted_vals, pct):
    if not sorted_vals:
        return 0.0
    k = (len(sorted_vals) - 1) * (pct / 100.0)
    lo = math.floor(k)
    hi = math.ceil(k)
    if lo == hi:
        return sorted_vals[int(k)]
    return sorted_vals[lo] * (hi - k) + sorted_vals[hi] * (k - lo)


class Engine:
    """Minimal UCI client over a subprocess pipe."""

    def __init__(self, cmd):
        self.proc = subprocess.Popen(
            shlex.split(cmd),
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            bufsize=1,
        )

    def send(self, line):
        self.proc.stdin.write(line + "\n")
        self.proc.stdin.flush()

    def read_until(self, prefix, timeout_s=120.0):
        """Read lines until one starts with `prefix`; return (line, lines)."""
        deadline = time.monotonic() + timeout_s
        lines = []
        while time.monotonic() < deadline:
            line = self.proc.stdout.readline()
            if not line:
                raise RuntimeError("engine closed stdout unexpectedly")
            lines.append(line.rstrip("\n"))
            if line.startswith(prefix):
                return line.rstrip("\n"), lines
        raise TimeoutError(f"timed out waiting for '{prefix}'")

    def handshake(self):
        self.send("uci")
        self.read_until("uciok")
        self.send("isready")
        self.read_until("readyok")

    def query(self, fen, nodes):
        """Run one fixed-work query; return (latency_ms, info_dict)."""
        self.send(f"position fen {fen}")
        t0 = time.perf_counter()
        self.send(f"go nodes {nodes}")
        line, lines = self.read_until("bestmove")
        latency_ms = (time.perf_counter() - t0) * 1000.0
        info = {}
        for ln in lines:
            if ln.startswith("info ") and " nodes " in ln:
                parts = ln.split()
                for i, p in enumerate(parts):
                    if p in ("depth", "score", "nodes", "time", "nps",
                             "cycles") and i + 1 < len(parts):
                        try:
                            info[p] = int(parts[i + 1])
                        except ValueError:
                            pass
                    if p == "cp" and i + 1 < len(parts):
                        try:
                            info["score_cp"] = int(parts[i + 1])
                        except ValueError:
                            pass
        info["bestmove"] = line.split()[1] if len(line.split()) > 1 else None
        return latency_ms, info

    def close(self):
        try:
            self.send("quit")
            self.proc.wait(timeout=5)
        except Exception:
            self.proc.kill()


def run_target(cmd, label, fens, nodes, repeats, deadline_ms):
    eng = Engine(cmd)
    samples = []
    try:
        eng.handshake()
        eng.send("ucinewgame")
        eng.send("isready")
        eng.read_until("readyok")
        for rep in range(repeats):
            for fen in fens:
                lat, info = eng.query(fen, nodes)
                samples.append({
                    "fen": fen,
                    "repeat": rep,
                    "latency_ms": round(lat, 3),
                    "bestmove": info.get("bestmove"),
                    "nodes": info.get("nodes"),
                    "engine_time_ms": info.get("time"),
                    "cycles": info.get("cycles"),
                })
    finally:
        eng.close()

    lats = sorted(s["latency_ms"] for s in samples)
    mean = sum(lats) / len(lats)
    var = sum((x - mean) ** 2 for x in lats) / len(lats)
    stats = {
        "label": label,
        "command": cmd,
        "queries": len(lats),
        "nodes_per_query": nodes,
        "deadline_ms": deadline_ms,
        "latency_ms": {
            "min": round(lats[0], 3),
            "p50": round(percentile(lats, 50), 3),
            "p95": round(percentile(lats, 95), 3),
            "p99": round(percentile(lats, 99), 3),
            "max": round(lats[-1], 3),
            "mean": round(mean, 3),
            "stdev": round(math.sqrt(var), 3),
            "jitter_p99_minus_p50": round(percentile(lats, 99) - percentile(lats, 50), 3),
        },
        "deadline_misses": sum(1 for x in lats if x > deadline_ms),
        "samples": samples,
    }
    return stats


def render_html(report):
    rows = ""
    for t in report["targets"]:
        s = t["latency_ms"]
        rows += (
            "<tr>"
            f"<td>{html.escape(t['label'])}</td>"
            f"<td>{t['queries']}</td>"
            f"<td>{s['p50']}</td><td>{s['p95']}</td><td>{s['p99']}</td>"
            f"<td>{s['max']}</td><td>{s['mean']}</td><td>{s['stdev']}</td>"
            f"<td>{s['jitter_p99_minus_p50']}</td>"
            f"<td>{t['deadline_misses']}</td>"
            "</tr>"
        )
    return f"""<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8">
<title>qnx-uci-bench report</title>
<style>
body {{ font-family: system-ui, sans-serif; margin: 2rem; }}
table {{ border-collapse: collapse; }}
th, td {{ border: 1px solid #999; padding: 0.35rem 0.6rem; text-align: right; }}
th:first-child, td:first-child {{ text-align: left; }}
</style></head><body>
<h1>qnx-uci-bench — response-latency determinism report</h1>
<p>Fixed workload per query: <b>{report['nodes_per_query']} search nodes</b>
over {report['positions']} fixed positions, {report['repeats']} repeat(s).
Deadline budget: {report['deadline_ms']} ms per query.
Latency = host-measured time from <code>go</code> to <code>bestmove</code>.</p>
<table>
<tr><th>Target</th><th>Queries</th><th>p50 ms</th><th>p95 ms</th>
<th>p99 ms</th><th>max ms</th><th>mean ms</th><th>stdev ms</th>
<th>jitter (p99−p50) ms</th><th>deadline misses</th></tr>
{rows}
</table>
<p>Generated {html.escape(report['generated'])} by host/bench.py.
Lower spread (p99, max, jitter, misses) = more deterministic scheduling.</p>
</body></html>
"""


def main(argv=None):
    ap = argparse.ArgumentParser(description="qnx-uci-bench host bench tool")
    ap.add_argument("--engine", required=True,
                    help="command for target 1 (UCI over stdio)")
    ap.add_argument("--label", default="target-1")
    ap.add_argument("--engine2", help="command for target 2 (optional)")
    ap.add_argument("--label2", default="target-2")
    ap.add_argument("--nodes", type=int, default=200000,
                    help="fixed search nodes per query (default 200000)")
    ap.add_argument("--repeats", type=int, default=3)
    ap.add_argument("--deadline-ms", type=float, default=100.0)
    ap.add_argument("--positions", default=None,
                    help="positions file (default: positions.txt beside this script)")
    ap.add_argument("--out", default="report",
                    help="output basename; writes <out>.json and <out>.html")
    args = ap.parse_args(argv)

    import os
    pos_path = args.positions or os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "positions.txt")
    with open(pos_path) as f:
        fens = [ln.strip() for ln in f
                if ln.strip() and not ln.startswith("#")]

    targets = []
    try:
        targets.append(run_target(args.engine, args.label, fens,
                                  args.nodes, args.repeats, args.deadline_ms))
        if args.engine2:
            targets.append(run_target(args.engine2, args.label2, fens,
                                      args.nodes, args.repeats,
                                      args.deadline_ms))
    except Exception as exc:  # protocol/transport failure: say so plainly
        print(f"bench failed: {exc}", file=sys.stderr)
        return 1

    report = {
        "tool": "qnx-uci-bench host/bench.py",
        "generated": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
        "positions": len(fens),
        "repeats": args.repeats,
        "nodes_per_query": args.nodes,
        "deadline_ms": args.deadline_ms,
        "targets": targets,
    }
    with open(args.out + ".json", "w") as f:
        json.dump(report, f, indent=2)
    with open(args.out + ".html", "w") as f:
        f.write(render_html(report))

    for t in targets:
        s = t["latency_ms"]
        print(f"{t['label']}: queries={t['queries']} "
              f"p50={s['p50']}ms p95={s['p95']}ms p99={s['p99']}ms "
              f"max={s['max']}ms jitter={s['jitter_p99_minus_p50']}ms "
              f"misses={t['deadline_misses']}/{t['queries']}")
    print(f"wrote {args.out}.json and {args.out}.html")
    return 0


if __name__ == "__main__":
    sys.exit(main())
