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

## Demo video

**[qnx-uci-bench — deterministic UCI chess-engine latency on QNX 8.0](https://www.youtube.com/watch?v=Xd9kCXme3-U)** (under 3 minutes)

| Time | What you see |
|---|---|
| 0:00 | The problem: deterministic latency for a fixed workload on QNX 8.0 |
| 0:10 | Clean qcc build with the QNX SDP 8.0 toolchain (zero warnings) |
| 0:25 | QEMU boots the QNX 8.0 guest (QSTI image) |
| 0:45 | UCI session live in the guest; perft 5 = 4,865,609 nodes, bit-exact |
| 1:10 | QNX instrumentation: "SCHED_FIFO priority 20 applied", cycles/cps fields |
| 1:35 | Headline result: SCHED_FIFO on vs off series — p50 −33%, jitter −36%, stdev halved; HTML bench report (repeatability across six series: see Measured results below) |
| 2:05 | Public repo + the 15-minute codelab |

## What is in this repository

| Path | What it is |
|---|---|
| `src/engine.c` | The target agent: a self-contained C99/POSIX UCI chess engine (0x88 board, legal move generation, negamax + alpha-beta + quiescence, transposition table, MVV-LVA/killer ordering, material + piece-square evaluation). Per-search timing instrumentation included. |
| `src/timing.h` | Portable monotonic timing (`CLOCK_MONOTONIC`); on QNX additionally `ClockCycles()` cycle counts from the system page. |
| `host/bench.py` | The host tool (Python 3, stdlib only): drives any UCI engine over stdio through the fixed suite in `host/positions.txt`, computes latency statistics, compares two targets, emits JSON + HTML reports. |
| `qnx/Makefile.qnx`, `qnx/README.md` | The QNX SDP 8.0 cross-build (qcc, x86_64) and notes on exactly which source paths are QNX-specific. |
| `scripts/run-qemu.sh` | Boots the QNX 8.0 Quick Start Target Image in `qemu-system-x86_64` (1 vCPU, 512 MB) for the target run. |
| `scripts/selftest.sh` | Perft verification of the move generator against published node counts. |
| `scripts/qemu-bridge.py` | Boots the QSTI and bridges the guest serial console to stdio, so `host/bench.py` can drive the in-guest engine end-to-end. |
| `scripts/fifo-series.py` | The SCHED_FIFO on/off A/B series inside the guest: runs the fixed-work suite with the `RealTime` option off and on, statistics from the engine's in-guest `time`/`cycles` fields. |
| `scripts/verify_evidence.py` | One-command audit of the published numbers: recomputes every statistic and delta of all six A/B series from the raw per-query samples in `evidence/` and checks them against the published table (PASS/FAIL, exit code). |
| `codelab/CODELAB.md` | A 15-minute codelab: measure any fixed workload on QNX 8.0 with this project's exact pattern. |
| `evidence/` | Committed proof: QEMU guest console log, bridge boot transcript, and the bench reports (JSON + HTML) quoted below. |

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

## Measured results — inside the QNX 8.0 guest (2026-12-03)

Every number in this first block was produced **by the engine running
on QNX itself**, timed with QNX's own cycle counter — not observed
from the host. Full logs: [`evidence/`](evidence/).

- **Correctness, bit-exact.** The qcc-built engine reproduced every
  published perft count exactly, at these in-guest times: startpos
  d3 8,902 (12 ms), d4 197,281 (238 ms), **d5 4,865,609 (2,691 ms)**;
  Kiwipete d3 97,862 (57 ms); en-passant-pin d4 43,238 (52 ms);
  promotion d3 9,467 (7 ms). Identical counts on both OSes prove the
  workload itself is the same; any latency difference is the OS,
  never the program. ([`evidence/qemu-console-log.txt`](evidence/qemu-console-log.txt))
- **Real-time scheduling, live in the guest.**
  `setoption name RealTime value true` answers
  `info string realtime: SCHED_FIFO priority 20 applied`.
- **Cycle-accurate timing, live in the guest.** A 100,000-node search
  reported `info depth 4 score cp 80 nodes 100000 time 1328
  nps 75300 cycles 1986762720 cps 1496156413` → `bestmove e2a6`
  (cycles ÷ cps = 1.328 s — the cycle counter and the wall clock
  agree). Across the full bench series run inside the guest
  (20 fixed-work queries of 100,000 nodes), the engine's own search
  clock averaged **1,529.7 ms per query (min 871 / max 2,295 ms)**,
  with `ClockCycles()` counts captured in **20 of 20 samples**.
  ([`evidence/report-qnx-qemu.json`](evidence/report-qnx-qemu.json),
  [`evidence/qemu-bridge-boot.log`](evidence/qemu-bridge-boot.log))
- **SCHED_FIFO on vs off, measured inside the guest (2026-12-04).**
  The full fixed-work series (20 queries of 100,000 nodes) run twice
  in the same guest boot — default scheduling vs `RealTime` on.
  In-guest search time: **p50 2,136 → 1,425 ms (−33%),
  p99 3,764 → 2,465 ms (−35%), max 3,796 → 2,524 ms (−34%),
  jitter (p99−p50) 1,628 → 1,040 ms (−36%)**; standard deviation
  roughly halved (843.6 → 427.3 ms). The `ClockCycles()`-derived
  times agree with the wall clock to under 1 ms at p50 — two
  independent in-guest clocks confirming each other. Same binary,
  same workload, same guest; the scheduling class is the only
  variable. ([`evidence/fifo-series-2026-12-04.json`](evidence/fifo-series-2026-12-04.json),
  driver [`scripts/fifo-series.py`](scripts/fifo-series.py))

- **Repeatability — six A/B series, 240 queries (2026-12-08/09).** The
  series above was re-run five more times, fresh, with the identical
  binary (BuildID `fd52ad3a…`), the identical QSTI image and the
  identical procedure. **SCHED_FIFO beat default scheduling on all four
  metrics (p50, p99, max, jitter) in all 6 runs — 24 of 24 run×metric
  pairs, no exception.** The magnitude varies with the TCG baseline
  (fresh p50 deltas −12.4% … −26.6%, median −13.0%; p99 median −18.3%;
  jitter median −27.3%), and the SCHED_FIFO series itself is far
  steadier across runs (p50 1,286.5–1,425 ms) than its baseline
  (1,472–2,136 ms): the effect is on the tail, not just the median.
  Full table and per-run analysis:
  [`evidence/repeatability-2026-12-09.md`](evidence/repeatability-2026-12-09.md).
  **Verify it yourself in one command** — every published number is
  recomputed from the committed raw per-query samples:
  `python3 scripts/verify_evidence.py` (exit 0 = all reproduce).

### Context — host-observed end-to-end bench (TCG emulation)

The same series as seen from the host (`host/bench.py`, 10 positions
× 2 repeats = 20 queries, 100,000 nodes per query, 1,000 ms
deadline):

| Target | p50 | p95 | p99 | max | jitter (p99−p50) | deadline misses |
|---|---|---|---|---|---|---|
| Linux (native, this host) | 223.8 ms | 367.4 ms | 378.4 ms | 381.2 ms | 154.7 ms | 0/20 |
| QNX 8.0 in QEMU (TCG emulation) | 1,461.1 ms | 2,264.8 ms | 2,292.3 ms | 2,299.2 ms | 831.2 ms | 19/20 |

> **Read this table correctly:** the bench host has no KVM
> (`/dev/kvm` absent), so QEMU ran QNX under TCG software emulation.
> The QNX column is **end-to-end pipeline latency under TCG
> emulation on a KVM-less VM — emulator throughput, not QNX
> scheduler behaviour** (roughly 6–7× per-node slowdown), and must
> not be read as an OS comparison. The determinism comparison itself
> needs a KVM-enabled host or real hardware; the in-guest numbers
> above are the QNX results this run actually proves.

## Reviewer Verification Guide

Every claim in the submission, mapped to the exact code, the
committed evidence, and the command that reproduces it. No claim in
this project requires taking our word for anything.

| # | Claim | Where in the code | Evidence | Reproduce it |
|---|---|---|---|---|
| 1 | The target agent is cross-built with the **QNX SDP 8.0 toolchain** for QNX Neutrino x86_64 | `qnx/Makefile.qnx:15` (`QCC = qcc`), `qnx/Makefile.qnx:17` (`-Vgcc_ntox86_64`), build rule `qnx/Makefile.qnx:25` | Build is clean with `-Wall -Wextra` (zero warnings); the guest runs the resulting binary — [`evidence/qemu-console-log.txt`](evidence/qemu-console-log.txt) | `. ~/qnx800/qnxsdp-env.sh && make -f qnx/Makefile.qnx` |
| 2 | The binary **runs on QNX 8.0** (Quick Start Target Image, QEMU x86_64) | Boot chain: `scripts/run-qemu.sh:33-41` (machine `pc` — the QSTI's `devb-eide` finds no controller on q35) | Guest banner `QNX noname 8.0.0 … x86_64` and the engine answering UCI in the guest — [`evidence/qemu-console-log.txt`](evidence/qemu-console-log.txt) | `QNX_IMAGE=/path/to/disk-qemu ./scripts/run-qemu.sh`, then `/data/qub-engine-nto` in the guest |
| 3 | Searches are timed with QNX's **`ClockCycles()`** cycle counter and the system-page cycles-per-second | `src/timing.h:32-35` (`ClockCycles()`), `src/timing.h:38-41` (`SYSPAGE_ENTRY(qtime)->cycles_per_sec`), both behind `#ifdef __QNXNTO__` at `src/timing.h:15,30`; captured per search at `src/engine.c:781` and `src/engine.c:819`; printed in the `info` line at `src/engine.c:957-961` | `cycles 1986762720 cps 1496156413` in the guest console log; `cycles` present in 20/20 bench samples — [`evidence/qemu-bridge-boot.log`](evidence/qemu-bridge-boot.log), [`evidence/report-qnx-qemu.json`](evidence/report-qnx-qemu.json) | In the guest: `position fen <Kiwipete FEN>` + `go nodes 100000`; read `cycles`/`cps` in the `info` line |
| 4 | **`SCHED_FIFO`** real-time scheduling is applied at runtime via the UCI `RealTime` option | Option declared `src/engine.c:872`; `setoption` dispatch `src/engine.c:879-883`; `apply_realtime_option()` at `src/engine.c:829-852`, calling `pthread_setschedparam(..., SCHED_FIFO, ...)` at `src/engine.c:835` | Guest answers `info string realtime: SCHED_FIFO priority 20 applied` — [`evidence/qemu-console-log.txt`](evidence/qemu-console-log.txt) | In the guest: `setoption name RealTime value true` |
| 5 | The workload is **bit-exact**: perft counts match the published values on both OSes | `perft` command `src/engine.c:969-976`; expected counts pinned in `scripts/selftest.sh:24-28` | In-guest suite (incl. startpos d5 4,865,609) — [`evidence/qemu-console-log.txt`](evidence/qemu-console-log.txt) | `make check` on Linux; the same commands in the guest |
| 6 | The host tool computes the latency statistics honestly (percentiles, jitter, deadline misses) from fixed-work queries | `host/bench.py:42-50` (percentile), fixed-work query `host/bench.py:89-113`, statistics block `host/bench.py:149-165` (p50/p95/p99, jitter = p99−p50, misses) | [`evidence/report-qnx-qemu.json`](evidence/report-qnx-qemu.json) + rendered [`evidence/report-qnx-qemu.html`](evidence/report-qnx-qemu.html); Linux-only baseline in `evidence/report-linux-baseline.json` | `python3 host/bench.py --engine ./qub-engine --label linux --out report` |
| 7 | The QNX bench run is **end-to-end**: the host tool drove the engine *inside* the guest over its serial console | `scripts/qemu-bridge.py:65-82` (QEMU + serial-socket chardev), `scripts/qemu-bridge.py:99` (`stty -echo`), engine start `scripts/qemu-bridge.py:112` | Full guest transcript of the 20-query run — [`evidence/qemu-bridge-boot.log`](evidence/qemu-bridge-boot.log) | `python3 host/bench.py --engine ./qub-engine --label linux --engine2 "python3 scripts/qemu-bridge.py --image /path/to/disk-qemu" --label2 qnx-qemu --out report-qnx-qemu` |
| 8 | One source tree, two OSes: everything QNX-specific is isolated behind `#ifdef __QNXNTO__` | Guards at `src/timing.h:15,30`, `src/engine.c:31`, `src/engine.c:829`, `src/engine.c:957`; inventory in `qnx/README.md:18-23` | Same perft counts from the gcc build (`make check`) and the qcc build (row 5) | `make && make check` vs the row-1 qcc build |
| 9 | **SCHED_FIFO measurably tightens the in-guest latency distribution**: p50 −33%, p99 −35%, max −34%, jitter −36% vs default scheduling, same binary/workload/guest | Toggle: `src/engine.c:829-852` (row 4); A/B driver `scripts/fifo-series.py` (suite runner + statistics from the in-guest `time`/`cycles`/`cps` fields) | [`evidence/fifo-series-2026-12-04.json`](evidence/fifo-series-2026-12-04.json) (both series, 20/20 samples, cycles in 20/20) + guest transcript [`evidence/fifo-series-2026-12-04.log`](evidence/fifo-series-2026-12-04.log) | `python3 scripts/fifo-series.py --image /path/to/disk-qemu --nodes 100000 --repeats 2 --out evidence/fifo-series` |
| 10 | **The effect repeats**: 6 A/B series (submitted + 5 fresh), 240 queries — SCHED_FIFO better on p50/p99/max/jitter in **every** run; fresh medians p50 −13.0%, p99 −18.3%, jitter −27.3% | A/B driver `scripts/fifo-series.py`; verifier `scripts/verify_evidence.py` (recomputes all statistics from the raw `samples` arrays with the `host/bench.py` percentile definition) | [`evidence/repeatability-2026-12-09.md`](evidence/repeatability-2026-12-09.md) + the six `evidence/fifo-series-*.json` files (raw per-query samples) | `python3 scripts/verify_evidence.py` — prints PASS/FAIL per check, exit 0 when every published number reproduces |

The rendered HTML bench report and the full guest console transcript
are committed under [`evidence/`](evidence/) — open
`report-qnx-qemu.html` for the formatted table, and
`qemu-console-log.txt` for the boot banner, the in-guest perft suite
and the SCHED_FIFO / cycles lines quoted above.

## Build & run

### Linux baseline (works anywhere)

```sh
make                 # gcc -> ./qub-engine
make check           # perft self-test vs published node counts
printf 'uci\nposition startpos\ngo depth 7\nquit\n' | ./qub-engine
```

### Host bench (Linux vs Linux self-check)

```sh
python3 host/bench.py --engine ./qub-engine --label linux \
    --nodes 50000 --repeats 3 --deadline-ms 400 --out report
# -> report.json + report.html
```

### QNX 8.0 target

Requires the **QNX SDP 8.0** (free non-commercial licence via QNX
Everywhere / myQNX) installed on the host:

```sh
. ~/qnx800/qnxsdp-env.sh            # source the SDP environment
make -f qnx/Makefile.qnx            # qcc -> qnx/qub-engine-nto
# add qnx/qub-engine-nto to the QSTI image's data partition
# (mkqnximage local/snippets/data_files.custom, as in codelab/CODELAB.md)
QNX_IMAGE=/path/to/disk-qemu ./scripts/run-qemu.sh
# inside the QNX shell: /data/qub-engine-nto  (UCI over the console)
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
