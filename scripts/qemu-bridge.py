#!/usr/bin/env python3
"""
qemu-bridge.py - boot the QNX 8.0 QSTI image in QEMU and bridge the
guest serial console to this process's stdin/stdout, so host tools
(e.g. host/bench.py) can talk UCI to the engine running inside QNX.

Usage:
    python3 scripts/qemu-bridge.py --image /path/to/disk-qemu \
        [--engine /data/qub-engine-nto] [--log boot.log]

The bridge:
  * starts qemu-system-x86_64 with the serial console on a Unix socket
    (machine "pc": the QSTI's devb-eide finds no controller on q35),
  * waits for the guest shell prompt, disables tty echo, starts the
    engine in the guest,
  * then relays stdin -> guest and guest -> stdout verbatim until the
    UCI "quit" command passes through or stdin closes.

It prints nothing of its own to stdout; diagnostics go to stderr and,
optionally, to --log (the full guest transcript, useful as evidence).
"""

import argparse
import os
import socket
import subprocess
import sys
import tempfile
import threading
import time


def wait_for(sock, needles, timeout_s, logf):
    """Read from sock until one of needles appears; return the bytes."""
    sock.settimeout(1.0)
    buf = b""
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        try:
            chunk = sock.recv(4096)
        except socket.timeout:
            chunk = b""
        if chunk:
            buf += chunk
            if logf:
                logf.write(chunk)
                logf.flush()
            if any(n in buf for n in needles):
                return buf
    raise TimeoutError(f"timed out waiting for {needles!r}")


def main(argv=None):
    ap = argparse.ArgumentParser(description="QEMU<->UCI bridge for QNX QSTI")
    ap.add_argument("--image", required=True, help="QSTI disk image (raw)")
    ap.add_argument("--engine", default="/data/qub-engine-nto",
                    help="engine path inside the guest")
    ap.add_argument("--qemu", default="qemu-system-x86_64")
    ap.add_argument("--memory", default="512")
    ap.add_argument("--boot-timeout", type=float, default=180.0)
    ap.add_argument("--log", default=None, help="write guest transcript here")
    args = ap.parse_args(argv)

    logf = open(args.log, "wb") if args.log else None
    sock_path = os.path.join(tempfile.mkdtemp(prefix="qub-qemu-"), "serial.sock")
    qemu_cmd = [
        args.qemu,
        "-machine", "pc",
        "-cpu", "max",
        "-smp", "1",
        "-m", str(args.memory),
        "-drive", f"file={args.image},format=raw,if=ide",
        "-display", "none",
        "-chardev", f"socket,path={sock_path},server=on,wait=off,id=ser0",
        "-serial", "chardev:ser0",
        "-monitor", "none",
        "-netdev", "user,id=net0",
        "-device", "virtio-net-pci,netdev=net0",
        "-object", "rng-random,filename=/dev/urandom,id=rng0",
        "-device", "virtio-rng-pci,rng=rng0",
    ]
    proc = subprocess.Popen(qemu_cmd, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    try:
        # Connect to the serial socket (QEMU creates it at startup).
        sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        for _ in range(100):
            try:
                sock.connect(sock_path)
                break
            except OSError:
                time.sleep(0.1)
        else:
            raise RuntimeError("could not connect to QEMU serial socket")

        wait_for(sock, [b"Startup complete"], args.boot_timeout, logf)
        sock.sendall(b"\n")
        wait_for(sock, [b"# "], 30.0, logf)
        sock.sendall(b"stty -echo\n")
        time.sleep(0.5)
        # Drain anything the shell printed for stty.
        sock.settimeout(0.3)
        try:
            while True:
                chunk = sock.recv(4096)
                if not chunk:
                    break
                if logf:
                    logf.write(chunk)
        except socket.timeout:
            pass
        sock.sendall((args.engine + "\n").encode())
        time.sleep(0.5)

        stop = threading.Event()

        def guest_to_stdout():
            sock.settimeout(0.5)
            while not stop.is_set():
                try:
                    chunk = sock.recv(4096)
                except socket.timeout:
                    continue
                except OSError:
                    break
                if not chunk:
                    break
                if logf:
                    logf.write(chunk)
                    logf.flush()
                sys.stdout.buffer.write(chunk)
                sys.stdout.buffer.flush()

        t = threading.Thread(target=guest_to_stdout, daemon=True)
        t.start()

        # stdin -> guest, line by line; finish after forwarding "quit".
        for line in sys.stdin.buffer:
            sock.sendall(line)
            if line.strip() == b"quit":
                time.sleep(1.0)
                break
        stop.set()
        return 0
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
        if logf:
            logf.close()


if __name__ == "__main__":
    sys.exit(main())
