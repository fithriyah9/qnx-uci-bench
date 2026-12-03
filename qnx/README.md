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

## Status

**Done and verified 2026-12-03** (see `evidence/` in the repo root):

- Cross-build with SDP 8.0 `qcc -Vgcc_ntox86_64` (GCC 12.2.0): clean,
  no warnings (`-Wall -Wextra`); `qub-engine-nto` is a native QNX
  x86_64 ELF.
- The QSTI image was built with the SDP's `mkqnximage` (engine added
  to the data partition) and booted under QEMU; the engine answered
  UCI in the guest and reproduced every published perft count exactly
  (startpos d3 8,902 / d4 197,281 / d5 4,865,609; Kiwipete d3 97,862;
  ep-pin d4 43,238; promotion d3 9,467) — `evidence/qemu-console-log.txt`.
- QNX-only paths proven in the guest: `setoption name RealTime value
  true` → "SCHED_FIFO priority 20 applied", and the `info` line
  carries `cycles … cps …` from `ClockCycles()`.
- `host/bench.py` drove both targets end-to-end via
  `scripts/qemu-bridge.py` — `evidence/report-qnx-qemu.json/html`.
  Caveat: this host has no KVM, so the QEMU numbers are TCG-emulation
  bound; see the report notes in the Devpost draft.
