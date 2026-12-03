#!/usr/bin/env python3
"""
fifo-series.py - SCHED_FIFO on/off A/B series inside the QNX guest.

Boots the QNX 8.0 QSTI through scripts/qemu-bridge.py and runs the
fixed-workload suite (host/positions.txt, `go nodes N`) twice against
the engine *inside* the guest:

  series A: RealTime option off (default scheduling, SCHED_OTHER)
  series B: `setoption name RealTime value true` (SCHED_FIFO, prio 20)

Statistics are computed from the engine's own in-guest measurements -
the `time` (CLOCK_MONOTONIC) and `cycles`/`cps` (ClockCycles() +
system page) fields of each UCI `info` line - so the comparison is
between two scheduling classes on the same OS, same binary, same
fixed work. Host-observed latency is recorded per sample only as
context (under TCG emulation it measures the emulator, not QNX).

Usage:
    python3 scripts/fifo-series.py --image /path/to/disk-qemu \
        [--nodes 100000] [--repeats 2] \
        [--out evidence/fifo-series] [--log evidence/fifo-series.log]

Writes <out>.json. Exit code 0 on success, 1 on failure.
"""

import argparse
import json
import math
import os
import shlex
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "host"))
from bench import percentile  # noqa: E402  (same percentile as bench.py)


class Client:
    """Minimal UCI client that also parses the QNX `cps` field."""

    def __init__(self, cmd):
        self.proc = subprocess.Popen(
            shlex.split(cmd), stdin=subprocess.PIPE,
            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
            text=True, bufsize=1)

    def send(self, line):
        self.proc.stdin.write(line + "\n")
        self.proc.stdin.flush()

    def read_until(self, prefix, timeout_s=180.0):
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

    def set_realtime(self, on):
        self.send(f"setoption name RealTime value {'true' if on else 'false'}")
        line, _ = self.read_until("info string realtime")
        return line

    def query(self, fen, nodes):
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
                    if p in ("nodes", "time", "cycles", "cps") \
                            and i + 1 < len(parts):
                        try:
                            info[p] = int(parts[i + 1])
                        except ValueError:
                            pass
        info["bestmove"] = line.split()[1] if len(line.split()) > 1 else None
        info["latency_ms"] = round(latency_ms, 3)
        return info

    def close(self):
        try:
            self.send("quit")
            self.proc.wait(timeout=10)
        except Exception:
            self.proc.kill()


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


def run_suite(client, fens, nodes, repeats):
    samples = []
    for rep in range(repeats):
        for fen in fens:
            info = client.query(fen, nodes)
            cyc = info.get("cycles")
            cps = info.get("cps")
            samples.append({
                "fen": fen,
                "repeat": rep,
                "bestmove": info.get("bestmove"),
                "nodes": info.get("nodes"),
                "engine_time_ms": info.get("time"),
                "cycles": cyc,
                "cps": cps,
                "cycles_ms": round(cyc * 1000.0 / cps, 3)
                if cyc and cps else None,
                "host_latency_ms": info.get("latency_ms"),
            })
    return samples


def summarise(samples):
    ets = [s["engine_time_ms"] for s in samples
           if s["engine_time_ms"] is not None]
    cms = [s["cycles_ms"] for s in samples if s["cycles_ms"] is not None]
    return {
        "queries": len(samples),
        "engine_time_ms": block(ets),
        "cycles_ms": block(cms),
        "samples": samples,
    }


def main(argv=None):
    ap = argparse.ArgumentParser(description="SCHED_FIFO on/off A/B "
                                             "series inside the QNX guest")
    ap.add_argument("--image", required=True, help="QSTI disk image (raw)")
    ap.add_argument("--nodes", type=int, default=100000)
    ap.add_argument("--repeats", type=int, default=2)
    ap.add_argument("--positions", default=None,
                    help="positions file (default: host/positions.txt)")
    ap.add_argument("--out", default="fifo-series",
                    help="output basename; writes <out>.json")
    ap.add_argument("--log", default=None,
                    help="guest transcript log for the bridge")
    args = ap.parse_args(argv)

    pos_path = args.positions or os.path.join(HERE, "..", "host",
                                              "positions.txt")
    with open(pos_path) as f:
        fens = [ln.strip() for ln in f
                if ln.strip() and not ln.startswith("#")]

    bridge = os.path.join(HERE, "qemu-bridge.py")
    cmd = f"python3 {bridge} --image {args.image}"
    if args.log:
        cmd += f" --log {args.log}"

    client = Client(cmd)
    try:
        client.handshake()
        client.send("ucinewgame")
        client.send("isready")
        client.read_until("readyok")

        resp_off = client.set_realtime(False)
        series_off = run_suite(client, fens, args.nodes, args.repeats)

        resp_on = client.set_realtime(True)
        series_on = run_suite(client, fens, args.nodes, args.repeats)

        client.set_realtime(False)
    finally:
        client.close()

    report = {
        "tool": "qnx-uci-bench scripts/fifo-series.py",
        "generated": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
        "guest": "QNX 8.0 QSTI under QEMU x86_64 (TCG, no KVM on host)",
        "image": args.image,
        "positions": len(fens),
        "repeats": args.repeats,
        "nodes_per_query": args.nodes,
        "realtime_off_response": resp_off,
        "realtime_on_response": resp_on,
        "series": {
            "realtime_off": summarise(series_off),
            "realtime_on": summarise(series_on),
        },
        "notes": "Statistics are computed from the engine's in-guest "
                 "info-line time (CLOCK_MONOTONIC) and cycles/cps "
                 "(ClockCycles() + system page). Host latency is kept "
                 "per sample as context only: under TCG emulation it "
                 "measures the emulator, not QNX scheduling.",
    }
    with open(args.out + ".json", "w") as f:
        json.dump(report, f, indent=2)

    for name, s in report["series"].items():
        e = s["engine_time_ms"]
        c = s["cycles_ms"]
        print(f"{name}: queries={s['queries']} "
              f"engine_time p50={e['p50']}ms p99={e['p99']}ms "
              f"max={e['max']}ms jitter={e['jitter_p99_minus_p50']}ms | "
              f"cycles p50={c['p50']}ms p99={c['p99']}ms "
              f"max={c['max']}ms jitter={c['jitter_p99_minus_p50']}ms")
    print(f"wrote {args.out}.json")
    return 0


if __name__ == "__main__":
    sys.exit(main())
