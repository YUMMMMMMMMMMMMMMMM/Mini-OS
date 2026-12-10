#ifndef KERNEL_PCB_H
#define KERNEL_PCB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef NUM_CPUS
#define NUM_CPUS 1
#endif

#ifndef TICK_RATE
#define TICK_RATE 10
#endif

#define MAX_PROCS       32
#define PROC_NAME_LEN   32
#define WAIT_REASON_LEN 32

typedef enum {
    PROC_NEW = 0,
    PROC_READY,
    PROC_RUNNING,
    PROC_BLOCKED,
    PROC_EXIT
} proc_state_t;

typedef void (*task_entry_fn)(int pid, uint32_t tick);
typedef void (*sched_cleanup_fn)(int pid);

typedef struct {
    int pid;
    char name[PROC_NAME_LEN];
    proc_state_t state;
    char wait_reason[WAIT_REASON_LEN];
    task_entry_fn entry_point;
    uint32_t cpu_ticks;
    int mailbox_depth;
    int kmem_blocks;
    int assigned_cpu;
    bool in_use;
} pcb_t;

typedef struct {
    pcb_t table[MAX_PROCS];
    int next_pid;
    uint32_t current_tick;
    bool paused;
    int rr_cursor;
    int running_pid[NUM_CPUS];
    int last_pid[NUM_CPUS];            /* for context-switch tracing */
    uint32_t cpu_busy_ticks[NUM_CPUS]; /* for CPU utilization in top */
    sched_cleanup_fn on_exit_cleanup;
} scheduler_t;

/* Core lifecycle & dispatch */
void sched_init(scheduler_t *s);
void sched_set_cleanup_cb(scheduler_t *s, sched_cleanup_fn cb);
int sched_spawn(scheduler_t *s, const char *name, task_entry_fn entry, int kmem_blocks);
bool sched_kill(scheduler_t *s, int pid);

/* Single-writer state & metric helpers for Kernel / MM / IPC */
bool sched_set_blocked(scheduler_t *s, int pid, const char *reason);
bool sched_set_ready(scheduler_t *s, int pid);
bool sched_adjust_kmem_blocks(scheduler_t *s, int pid, int delta);
bool sched_set_mailbox_depth(scheduler_t *s, int pid, int depth);
const pcb_t *sched_get_pcb(const scheduler_t *s, int pid);

/* Tick & simulation controls */
void sched_tick(scheduler_t *s);
void sched_step(scheduler_t *s, uint32_t n_ticks);
void sched_pause(scheduler_t *s);
void sched_resume(scheduler_t *s);

/* Shell inspection commands */
void cmd_ps(const scheduler_t *s);
void cmd_ps_pid(const scheduler_t *s, int pid);
const char *proc_state_name(proc_state_t state);

#endif