#!/bin/sh
# run-qemu.sh - boot the QNX 8.0 Quick Start Target Image (QSTI) in QEMU
# and expose the engine over stdio so host/bench.py can drive it.
#
# Requirements:
#   * qemu-system-x86_64 on the host.
#   * A QNX 8.0 QSTI disk image, produced by the SDP's Quick Start guide
#     (mkqnximage / the prebuilt QSTI from the QNX Software Center).
#     Set QNX_IMAGE to its path.
#   * qub-engine-nto (built with qnx/Makefile.qnx) copied into the image
#     (mkqnximage --add, or via the image's shared folder / ftp).
#
# The VM is deliberately tiny (1 vCPU, 512 MB): the bench measures
# scheduling determinism, not throughput, and small images boot fast.
#
# NOTE on -machine: the QSTI's devb-eide driver finds no disk controller
# on q35 ("xpt_configure: No eide interfaces found"), so this script uses
# the default pc machine (PIIX3 IDE), exactly like the SDP's own
# mkqnximage runimage. Verified 2026-12-03 (see evidence/).
#
# Usage:
#   QNX_IMAGE=/path/to/qnx-qsti.img ./scripts/run-qemu.sh
# Then, in the QNX shell:  /data/qub-engine-nto   and talk UCI, or let
# scripts/qemu-bridge.py boot the image and relay the guest console to
# host/bench.py (see the two-target example in README.md).
set -eu

QNX_IMAGE="${QNX_IMAGE:?Set QNX_IMAGE to the QNX 8.0 QSTI disk image path}"
QEMU="${QEMU:-qemu-system-x86_64}"
MEM="${QEMU_MEM:-512}"
CPUS="${QEMU_CPUS:-1}"

exec "$QEMU" \
    -machine pc \
    -cpu max \
    -smp "$CPUS" \
    -m "$MEM" \
    -drive file="$QNX_IMAGE",format=raw,if=ide \
    -nographic \
    -serial mon:stdio \
    -netdev user,id=net0 -device e1000,netdev=net0
