# qnx-uci-bench - host (Linux) build.
#
# The same src/engine.c compiles unmodified for QNX Neutrino 8.0 with the
# QNX SDP toolchain; see qnx/Makefile.qnx and the README for that path.
# The Linux binary is the parity/determinism baseline: identical search,
# identical node counts, different OS scheduler underneath.

CC      ?= gcc
CFLAGS  ?= -O2 -std=c99 -Wall -Wextra -D_POSIX_C_SOURCE=200809L
SRC      = src/engine.c
BIN      = qub-engine

all: $(BIN)

$(BIN): $(SRC) src/timing.h
	$(CC) $(CFLAGS) -o $@ $(SRC)

# Quick self-check: known perft node counts for the start position.
check: $(BIN)
	./scripts/selftest.sh ./$(BIN)

clean:
	rm -f $(BIN)

.PHONY: all check clean
