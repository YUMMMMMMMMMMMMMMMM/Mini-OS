#ifndef KERNEL_KMEM_H
#define KERNEL_KMEM_H
#include "pcb.h"

#define KMEM_BLOCKS   64
#define KMEM_BLOCK_KB 4

void kmem_init(scheduler_t *s);
bool kmem_alloc(int pid, int n);     /* all n blocks or none */
int  kmem_free(int pid, int n);      /* returns blocks freed */
void kmem_free_all(int pid);         /* used when a process is killed */
int  kmem_used(void);
void cmd_mem(void);
#endif
