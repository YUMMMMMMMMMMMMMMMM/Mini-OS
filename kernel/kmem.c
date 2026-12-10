#include "kmem.h"
#include "trace.h"
#include <stdio.h>
#include <string.h>

static int owner[KMEM_BLOCKS];   /* PID holding each block, 0 = free */
static scheduler_t *sched;

void kmem_init(scheduler_t *s) {
    sched = s;
    memset(owner, 0, sizeof owner);
}

int kmem_used(void) {
    int used = 0;
    for (int i = 0; i < KMEM_BLOCKS; i++)
        if (owner[i] != 0) used++;
    return used;
}

bool kmem_alloc(int pid, int n) {
    const pcb_t *p = sched_get_pcb(sched, pid);
    if (!p || p->state == PROC_EXIT || n <= 0 || n > KMEM_BLOCKS - kmem_used()) {
        trace_log("KMEM alloc FAIL PID %d blocks=%d", pid, n);
        return false;
    }
    for (int i = 0, left = n; i < KMEM_BLOCKS && left > 0; i++) {
        if (owner[i] == 0) {
            owner[i] = pid;
            left--;
        }
    }
    sched_adjust_kmem_blocks(sched, pid, n);
    trace_log("KMEM alloc PID %d blocks=%d", pid, n);
    return true;
}

int kmem_free(int pid, int n) {
    int freed = 0;
    if (pid <= 0) return 0;
    /* free the highest-numbered blocks first */
    for (int i = KMEM_BLOCKS - 1; i >= 0 && freed < n; i--) {
        if (owner[i] == pid) {
            owner[i] = 0;
            freed++;
        }
    }
    if (freed > 0) {
        sched_adjust_kmem_blocks(sched, pid, -freed);
        trace_log("KMEM free PID %d blocks=%d", pid, freed);
    }
    return freed;
}

void kmem_free_all(int pid) {
    kmem_free(pid, KMEM_BLOCKS);
}

void cmd_mem(void) {
    int used = kmem_used();
    printf("Kernel memory: %d blocks of %d KB | used %d | free %d\n",
           KMEM_BLOCKS, KMEM_BLOCK_KB, used, KMEM_BLOCKS - used);
    printf("Map ('#' used, '.' free), 16 blocks per row:\n");
    for (int i = 0; i < KMEM_BLOCKS; i++) {
        if (i % 16 == 0) printf("  %2d  ", i);
        putchar(owner[i] ? '#' : '.');
        if (i % 16 == 15) putchar('\n');
    }
    for (int i = 0; i < MAX_PROCS; i++) {
        const pcb_t *p = &sched->table[i];
        if (p->in_use && p->kmem_blocks > 0)
            printf("  PID %d (%s): %d block(s)\n", p->pid, p->name, p->kmem_blocks);
    }
}
