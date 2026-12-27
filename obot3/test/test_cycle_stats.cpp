// Host test of cycle_stats.h: the net time of a scope, with what interrupted
// it taken out, on a clock that the test sets
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include "cycle_stats.h"

static int checks, failures;
#define CHECK(condition) \
    do { \
        checks++; \
        if (!(condition)) { \
            failures++; \
            std::printf("line %d: %s\n", __LINE__, #condition); \
        } \
    } while (0)

static uint32_t now;
static uint32_t cpu_clock() { return now; }
using Timer = CycleTimer<cpu_clock>;
using HighestTimer = CycleTimer<cpu_clock, true>;
struct NoLock {
    NoLock() {}     // the firmware's switches the interrupts off
};

static CycleStats background{"background"}, interrupt{"interrupt"}, fast{"fast"};

// An interrupt handler of `cycles`, which the fast one interrupts for `fast_cycles` if that is not 0
static void run_interrupt(uint32_t cycles, uint32_t fast_cycles = 0) {
    const Timer timer(interrupt);
    now += cycles / 2;
    if (fast_cycles != 0) {
        const HighestTimer fast_timer(fast);
        now += fast_cycles;
    }
    now += cycles - cycles / 2;
}

int main() {
    for (const uint32_t start : {0u, 0xFFFFFF00u}) {        // the second one wraps the counter in the middle
        now = start;
        cycle_stats_stolen = 0;
        background = {"background"};
        interrupt = {"interrupt"};
        fast = {"fast"};
        CHECK(!background.started && background.count == 0 && background.min == 0xFFFFFFFF && background.max == 0);

        // alone: the time is the clock's, and there is no period yet
        {
            const Timer timer(background);
            now += 100;
        }
        CHECK(background.count == 1 && background.min == 100 && background.max == 100 && background.sum == 100);
        CHECK(background.started && background.period_min == 0xFFFFFFFF && background.period_max == 0);

        // interrupted: the interrupt's cycles are its own, also those of an interrupt in the interrupt
        now += 50;
        {
            const Timer timer(background);
            now += 30;
            run_interrupt(40);
            now += 30;
            run_interrupt(20, 7);
            now += 10;
        }
        CHECK(background.count == 2 && background.min == 70 && background.max == 100 && background.sum == 170);
        CHECK(background.period_min == 150 && background.period_max == 150);
        CHECK(interrupt.count == 2 && interrupt.min == 20 && interrupt.max == 40 && interrupt.sum == 60);
        CHECK(interrupt.period_min == 70 && interrupt.period_max == 70);        // from start to start: 40 + 30
        CHECK(fast.count == 1 && fast.min == 7 && fast.max == 7 && fast.sum == 7);
        CHECK(cycle_stats_stolen.load() == 100 + 70 + 60 + 7);

        // taken: the numbers since the last time, and the period goes on from the last start
        const CycleStats taken = cycle_stats_take<NoLock>(background);
        CHECK(taken.count == 2 && taken.min == 70 && taken.max == 100 && taken.sum == 170 && taken.period_max == 150);
        CHECK(background.count == 0 && background.sum == 0 && background.min == 0xFFFFFFFF && background.max == 0);
        CHECK(background.period_min == 0xFFFFFFFF && background.period_max == 0 && background.started);
        now += 1000;
        {
            const Timer timer(background);
            now += 5;
        }
        CHECK(background.count == 1 && background.min == 5 && background.max == 5 && background.period_min == 1137 && background.period_max == 1137);
    }

    // many short runs: the sum is 64 bit and the count goes on
    background = {"background"};
    for (int i = 0; i < 100000; i++) {
        const Timer timer(background);
        now += 100000;
    }
    CHECK(background.count == 100000 && background.sum == 10'000'000'000ull && background.min == 100000 && background.max == 100000);

    std::printf("cycle stats: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
