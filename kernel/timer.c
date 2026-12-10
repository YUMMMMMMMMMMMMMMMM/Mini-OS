#include "timer.h"
#include <stdio.h>

static const scheduler_t *sched;

void timer_init(const scheduler_t *s) { sched = s; }

int kernel_get_tick(void) { return sched ? (int)sched->current_tick : 0; }

void cmd_time(void) {
    int t = kernel_get_tick();
    printf("uptime: %d ticks (%d.%02d s at %d ticks/s)\n",
           t, t / TICK_RATE, (t % TICK_RATE) * 100 / TICK_RATE, TICK_RATE);
}
