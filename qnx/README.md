# QNX build notes — qnx-uci-bench

## Toolchain

- **QNX SDP 8.0** (Software Development Platform), free non-commercial
  licence via QNX Everywhere / myQNX.
- Compiler driver: `qcc -Vgcc_ntox86_64` (GCC targeting QNX Neutrino,
  x86_64). Source the SDP environment first:

  ```sh
  . ~/qnx800/qnxsdp-env.sh        # path depends on install location
  make -f qnx/Makefile.qnx
  # -> qnx/qub-engine-nto  (QNX x86_64 ELF)
  ```

## What is QNX-specific in the source

Everything QNX-only is behind `#ifdef __QNXNTO__` in two files:

| File | QNX-specific behaviour |
|---|---|
| `src/timing.h` | `ClockCycles()` cycle counter + cycles-per-second from the system page (`sys/neutrino.h`, `sys/syspage.h`). |
| `src/engine.c` | `setoption name RealTime value true` applies `SCHED_FIFO` priority 20 via `pthread_setschedparam`; the `info` line after each search additionally reports raw cycles. |

Portable parts (used identically on both OSes): `clock_gettime(
CLOCK_MONOTONIC)` for latency, the whole chess/search core (pure
C99/POSIX, no OS calls).

## Target run

The QNX binary runs on the **QNX 8.0 Quick Start Target Image (QSTI)**
under `qemu-system-x86_64`; see `scripts/run-qemu.sh`. The bench host
tool talks UCI to the engine over the QEMU serial/stdio channel exactly
as it does to the Linux binary, so runs are directly comparable.

## Status (honest)

The Linux build is built and verified locally (perft + bench — see the
project prep log). The QNX cross-build and target run require the SDP
installation; the exact remaining step is recorded in the prep log.
