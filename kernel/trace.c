#include "trace.h"
#include "timer.h"
#include <stdarg.h>
#include <stdio.h>

static char buf[TRACE_CAP][TRACE_LEN];
static int head, count;
static bool on = true;

void trace_set(bool enable) { on = enable; }

void trace_log(const char *fmt, ...) {
    if (!on) return;
    char body[100];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(body, sizeof body, fmt, ap);
    va_end(ap);
    snprintf(buf[head], TRACE_LEN, "[t=%d] %s", kernel_get_tick(), body);
    head = (head + 1) % TRACE_CAP;
    if (count < TRACE_CAP) count++;
}

void trace_dump(int n) {
    if (n < 1 || n > count) n = count;
    printf("--- trace (last %d of %d, %s) ---\n", n, count, on ? "ON" : "OFF");
    for (int i = 0; i < n; i++)
        puts(buf[(head - n + i + TRACE_CAP) % TRACE_CAP]);
}
