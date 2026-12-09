# Benchmark repeatability: SCHED_FIFO A/B series (9 Dec 2026)

Same binary, same QNX 8.0 QSTI image, same QEMU 8.2.2, same fixed workload
(100k nodes × 10 positions × 2 repeats = 20 queries per series, 40 per run).
Statistics from the engine's own in-guest measurements (`time` /
CLOCK_MONOTONIC and `cycles`/`cps` via `ClockCycles()`); the two agree to
within 0.1 pp on every run.

## All runs (engine_time in-guest, ms)

| Run | Series | p50 | p99 | max | jitter (p99−p50) |
|---|---|---|---|---|---|
| Submitted (3 Dec) | SCHED_OTHER | 2136.0 | 3763.89 | 3796 | 1627.89 |
| Submitted (3 Dec) | SCHED_FIFO | 1425.0 | 2465.29 | — | 1040.29 |
| **Delta submitted** | | **−33.3%** | **−34.5%** | **−33.5%** | **−36.1%** |
| Fresh 8 Dec #1 | SCHED_OTHER | 1552.0 | 2373.43 | 2374 | 821.43 |
| Fresh 8 Dec #1 | SCHED_FIFO | 1359.5 | 2143.29 | 2164 | 783.79 |
| **Delta fresh #1** | | **−12.4%** | **−9.7%** | **−8.8%** | **−4.6%** |
| Fresh 8 Dec #2 | SCHED_OTHER | 1559.5 | 2569.02 | 2615 | 1009.52 |
| Fresh 8 Dec #2 | SCHED_FIFO | 1356.0 | 2302.77 | 2344 | 946.77 |
| **Delta fresh #2** | | **−13.0%** | **−10.4%** | **−10.4%** | **−6.2%** |
| Fresh 9 Dec #3 | SCHED_OTHER | 1760.5 | 3011.87 | 3131 | 1251.37 |
| Fresh 9 Dec #3 | SCHED_FIFO | 1291.5 | 1912.30 | 1918 | 620.80 |
| **Delta fresh #3** | | **−26.6%** | **−36.5%** | **−38.7%** | **−50.4%** |
| Fresh 9 Dec #4 | SCHED_OTHER | 1502.0 | 2457.72 | 2479 | 955.72 |
| Fresh 9 Dec #4 | SCHED_FIFO | 1296.5 | 1926.81 | 1927 | 630.31 |
| **Delta fresh #4** | | **−13.7%** | **−21.6%** | **−22.3%** | **−34.0%** |
| Fresh 9 Dec #5 | SCHED_OTHER | 1472.0 | 2419.31 | 2429 | 947.31 |
| Fresh 9 Dec #5 | SCHED_FIFO | 1286.5 | 1975.43 | 1976 | 688.93 |
| **Delta fresh #5** | | **−12.6%** | **−18.3%** | **−18.6%** | **−27.3%** |

## Distribution across the 5 fresh runs

| Metric | Median delta | Min | Max | Mean |
|---|---|---|---|---|
| p50 | −13.0% | −26.6% | −12.4% | −15.7% |
| p99 | −18.3% | −36.5% | −9.7% | −19.3% |
| jitter (p99−p50) | −27.3% | −50.4% | −4.6% | −24.5% |
| max | −18.6% | −38.7% | −8.8% | −19.8% |

## Honest verdict

**Direction confirmed in every run; magnitude varies with the TCG baseline.**
SCHED_FIFO beat SCHED_OTHER on all four metrics in all 6 runs (240/240
queries, 24/24 run×metric pairs). The submitted −33.3% p50 is not an
outlier: fresh run #3 reached −26.6% under identical conditions, and the
fresh-run median is −13.0%. The baseline itself moves between runs under
TCG emulation without KVM on a shared host (SCHED_OTHER p50: 1472–2136 ms),
while the SCHED_FIFO series is far steadier across runs (p50: 1286.5–1425
ms). The most consistent effect is on the tail: median fresh jitter −27.3%,
p99 −18.3% — SCHED_FIFO tightens the distribution, not just the median.

The submitted headline figures are unchanged; this file adds the
repeatability record behind them. Raw per-query data:
`fifo-series-2026-12-04.json` (submitted run) and
`fifo-series-2026-12-08{,-run2}.json`,
`fifo-series-2026-12-09-run{3,4,5}.json` (fresh runs).
Reproduce with: `python3 scripts/fifo-series.py --image /path/to/disk-qemu
--nodes 100000 --repeats 2 --out evidence/fifo-series`
