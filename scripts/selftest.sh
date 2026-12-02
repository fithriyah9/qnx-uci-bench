#!/bin/sh
# selftest.sh - perft verification against published node counts.
# Usage: ./scripts/selftest.sh ./qub-engine
set -eu
BIN="${1:?usage: selftest.sh <engine-binary>}"

check() {
    fen="$1"; depth="$2"; want="$3"
    got=$(printf 'position fen %s\nperft %s\nquit\n' "$fen" "$depth" | "$BIN" \
          | sed -n "s/^perft $depth: \([0-9]*\) nodes.*/\1/p")
    if [ "$got" = "$want" ]; then
        echo "OK   perft $depth = $got  ($fen)"
    else
        echo "FAIL perft $depth: got $got, want $want  ($fen)"
        exit 1
    fi
}

START="rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
KIWI="r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1"
POS3="8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1"
POS4="r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1"

check "$START" 3 8902
check "$START" 4 197281
check "$KIWI"  3 97862
check "$POS3"  4 43238
check "$POS4"  3 9467
echo "perft self-test: all counts match"
