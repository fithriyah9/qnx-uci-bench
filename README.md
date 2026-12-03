# qnx-uci-bench — Real-Time UCI Bench & Latency Observatory for QNX 8.0

**Category: Developer Tooling & Host Tools — QNX Global Hackathon**

How deterministic is your OS, really? `qnx-uci-bench` answers with numbers,
not adjectives. It runs a **fixed, fully deterministic workload** — a UCI
chess engine searching an exact node budget over fixed positions — on a
target OS, and measures the response-latency distribution: **p50 / p95 /
p99 / max latency, jitter, and deadline misses**. Run the identical binary
source on Linux and on **QNX Neutrino 8.0** and the two reports show, in
milliseconds, what a real-time OS buys a deadline-driven control loop —
the same loop shape found in automotive, robotics and medical devices,
with the chess search standing in as a reproducible, CPU-bound workload.

## What is in this repository

| Path | What it is |
|---|---|
| `src/engine.c` | The target agent: a self-contained C99/POSIX UCI chess engine (0x88 board, legal move generation, negamax + alpha-beta + quiescence, transposition table, MVV-LVA/killer ordering, material + piece-square evaluation). Per-search timing instrumentation included. |
| `src/timing.h` | Portable monotonic timing (`CLOCK_MONOTONIC`); on QNX additionally `ClockCycles()` cycle counts from the system page. |
| `host/bench.py` | The host tool (Python 3, stdlib only): drives any UCI engine over stdio through the fixed suite in `host/positions.txt`, computes latency statistics, compares two targets, emits JSON + HTML reports. |
| `qnx/Makefile.qnx`, `qnx/README.md` | The QNX SDP 8.0 cross-build (qcc, x86_64) and notes on exactly which source paths are QNX-specific. |
| `scripts/run-qemu.sh` | Boots the QNX 8.0 Quick Start Target Image in `qemu-system-x86_64` (1 vCPU, 512 MB) for the target run. |
| `scripts/selftest.sh` | Perft verification of the move generator against published node counts. |

## The QNX connection (evidence, not adjectives)

- The target agent is built with the **QNX SDP 8.0 toolchain**
  (`qcc -Vgcc_ntox86_64`) into a native QNX x86_64 binary and runs on the
  **QNX 8.0 Quick Start Target Image under QEMU x86_64**.
- QNX-specific APIs are used where they matter and are isolated behind
  `#ifdef __QNXNTO__`:
  - `ClockCycles()` + system-page cycles-per-second (`sys/neutrino.h`,
    `sys/syspage.h`) — every search reports raw cycles alongside
    wall-clock time in its UCI `info` line.
  - `SCHED_FIFO` scheduling via `pthread_setschedparam`, switchable at
    runtime with the UCI option `setoption name RealTime value true` —
    so the bench can measure the same workload with and without
    run-to-completion scheduling.
- The host tool is a QNX *development* tool in the plain sense: it builds
  nothing into the target, it **tests and analyses software that targets
  QNX 8.0** — fixed-workload latency certification for QNX binaries.

## Build & run

### Linux baseline (works anywhere)

```sh
make                 # gcc -> ./qub-engine
make check           # perft self-test vs published node counts
printf 'uci\nposition startpos\ngo depth 10\nquit\n' | ./qub-engine
```

### Host bench (Linux vs Linux self-check)

```sh
python3 host/bench.py --engine ./qub-engine --label linux \
    --nodes 200000 --repeats 3 --deadline-ms 100 --out report
# -> report.json + report.html
```

### QNX 8.0 target

Requires the **QNX SDP 8.0** (free non-commercial licence via QNX
Everywhere / myQNX) installed on the host:

```sh
. ~/qnx800/qnxsdp-env.sh            # source the SDP environment
make -f qnx/Makefile.qnx            # qcc -> qnx/qub-engine-nto
QNX_IMAGE=/path/to/qnx-qsti.img ./scripts/run-qemu.sh
# inside the QNX shell: /qub-engine-nto  (UCI over the console)
```

Then point the host tool at the QEMU session. This repo ships a bridge
(`scripts/qemu-bridge.py`) that boots the image, starts the engine in
the guest and relays its stdio:

```sh
python3 host/bench.py --engine ./qub-engine --label linux \
    --engine2 "python3 scripts/qemu-bridge.py --image /path/to/disk-qemu" \
    --label2 qnx-qemu --out report-qnx-vs-linux
```

Verified end-to-end 2026-12-03 — build, in-guest perft suite, the
SCHED_FIFO option, `ClockCycles()` instrumentation and a full
two-target bench run are recorded in `evidence/`.

## Reading the report

The workload per query is a fixed node count, so an ideal OS returns
nearly identical latencies. **p99, max, jitter (p99−p50) and deadline
misses are the determinism score**; p50 is just speed. A general-purpose
OS under load shows a long tail; the RTOS run is expected to keep the
tail short — that difference is the product this tool measures, for any
deadline-driven workload, not just chess.

## Licence

MIT — see `LICENSE`.

## Author

FITHRIYAH — built for the QNX Global Hackathon (Devpost). The engine is
an original C implementation following the architecture of the author's
long-running Python UCI engine (0x88 board, negamax + quiescence +
transposition table, fixed node budgets).
