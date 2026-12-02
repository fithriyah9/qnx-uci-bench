/*
 * timing.h - portable monotonic timing instrumentation for qnx-uci-bench.
 *
 * The same source builds on Linux (glibc/POSIX) and on QNX Neutrino 8.0.
 * On QNX (__QNXNTO__) we additionally read the CPU cycle counter with
 * ClockCycles() so the bench can report both wall-clock latency and raw
 * cycle counts - the two signals a real-time determinism study needs.
 */
#ifndef QUB_TIMING_H
#define QUB_TIMING_H

#include <stdint.h>
#include <time.h>

#ifdef __QNXNTO__
#include <sys/neutrino.h>
#include <sys/syspage.h>
#endif

/* Monotonic time in nanoseconds. CLOCK_MONOTONIC is used on both hosts:
 * it is unaffected by wall-clock adjustments, which is what latency
 * measurement requires. */
static inline uint64_t qub_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

#ifdef __QNXNTO__
/* Raw CPU cycle counter (QNX-specific evidence: sys/neutrino.h). */
static inline uint64_t qub_now_cycles(void)
{
    return ClockCycles();
}

/* Cycles per second from the QNX system page (qtime entry). */
static inline uint64_t qub_cycles_per_sec(void)
{
    return SYSPAGE_ENTRY(qtime)->cycles_per_sec;
}
#else
static inline uint64_t qub_now_cycles(void) { return 0; }
static inline uint64_t qub_cycles_per_sec(void) { return 0; }
#endif

#endif /* QUB_TIMING_H */
