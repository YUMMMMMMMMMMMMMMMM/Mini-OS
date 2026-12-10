#ifndef KERNEL_TIMER_H
#define KERNEL_TIMER_H
#include "pcb.h"

void timer_init(const scheduler_t *s);
int kernel_get_tick(void);
void cmd_time(void);
#endif
