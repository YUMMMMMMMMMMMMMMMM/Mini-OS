#ifndef KERNEL_TRACE_H
#define KERNEL_TRACE_H
#include <stdbool.h>

#define TRACE_CAP 64
#define TRACE_LEN 128

void trace_set(bool on);
void trace_log(const char *fmt, ...);
void trace_dump(int n);   /* last n events; n < 1 means all */
#endif
