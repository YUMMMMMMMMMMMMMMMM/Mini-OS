#include "pcb.h"
#include "trace.h"
#include <stdio.h>
#include <string.h>

const char *proc_state_name(proc_state_t state) {
    switch (state) {
        case PROC_NEW:     return "NEW";
        case PROC_READY:   return "READY";
        case PROC_RUNNING: return "RUNNING";
        case PROC_BLOCKED: return "BLOCKED";
        case PROC_EXIT:    return "EXIT";
        default:           return "UNKNOWN";
    }
}

static pcb_t *find_pcb(scheduler_t *s, int pid) {
    if (!s || pid <= 0) {
        return NULL;
    }
    for (int i = 0; i < MAX_PROCS; i++) {
        if (s->table[i].in_use && s->table[i].pid == pid) {
            return &s->table[i];
        }
    }
    return NULL;
}

static const pcb_t *find_pcb_const(const scheduler_t *s, int pid) {
    if (!s || pid <= 0) {
        return NULL;
    }
    for (int i = 0; i < MAX_PROCS; i++) {
        if (s->table[i].in_use && s->table[i].pid == pid) {
            return &s->table[i];
        }
    }
    return NULL;
}

void sched_init(scheduler_t *s) {
    if (!s) {
        return;
    }
    memset(s, 0, sizeof(*s));
    s->next_pid = 1;
    s->current_tick = 0;
    s->paused = false;
    s->rr_cursor = 0;
    s->on_exit_cleanup = NULL;
    for (int c = 0; c < NUM_CPUS; c++) {
        s->running_pid[c] = -1;
    }
}

void sched_set_cleanup_cb(scheduler_t *s, sched_cleanup_fn cb) {
    if (s) {
        s->on_exit_cleanup = cb;
    }
}

int sched_spawn(scheduler_t *s, const char *name, task_entry_fn entry, int kmem_blocks) {
    if (!s || !name || name[0] == '\0') {
        return -1;
    }

    int slot = -1;
    for (int i = 0; i < MAX_PROCS; i++) {
        if (!s->table[i].in_use || s->table[i].state == PROC_EXIT) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        return -1;
    }

    pcb_t *p = &s->table[slot];
    memset(p, 0, sizeof(*p));
    p->pid = s->next_pid++;
    snprintf(p->name, PROC_NAME_LEN, "%s", name);
    p->state = PROC_NEW;
    snprintf(p->wait_reason, WAIT_REASON_LEN, "NONE");
    p->entry_point = entry;
    p->cpu_ticks = 0;
    p->mailbox_depth = 0;
    p->kmem_blocks = (kmem_blocks > 0) ? kmem_blocks : 0;
    p->assigned_cpu = -1;
    p->in_use = true;

    p->state = PROC_READY;
    trace_log("SCHED spawn PID %d (%s) -> READY", p->pid, p->name);
    return p->pid;
}

bool sched_kill(scheduler_t *s, int pid) {
    pcb_t *p = find_pcb(s, pid);
    if (!p || p->state == PROC_EXIT) {
        return false;
    }

    for (int c = 0; c < NUM_CPUS; c++) {
        if (s->running_pid[c] == pid) {
            s->running_pid[c] = -1;
        }
    }

    if (s->on_exit_cleanup) {
        s->on_exit_cleanup(pid);
    }

    p->state = PROC_EXIT;
    p->assigned_cpu = -1;
    p->kmem_blocks = 0;
    p->mailbox_depth = 0;
    snprintf(p->wait_reason, WAIT_REASON_LEN, "KILLED");
    trace_log("SCHED kill PID %d -> EXIT", pid);
    return true;
}

bool sched_set_blocked(scheduler_t *s, int pid, const char *reason) {
    pcb_t *p = find_pcb(s, pid);
    if (!p || p->state == PROC_EXIT) {
        return false;
    }

    for (int c = 0; c < NUM_CPUS; c++) {
        if (s->running_pid[c] == pid) {
            s->running_pid[c] = -1;
        }
    }

    p->state = PROC_BLOCKED;
    p->assigned_cpu = -1;
    snprintf(p->wait_reason, WAIT_REASON_LEN, "%s",
             (reason && reason[0] != '\0') ? reason : "BLOCKED");
    trace_log("SCHED PID %d -> BLOCKED (%s)", pid, p->wait_reason);
    return true;
}

bool sched_set_ready(scheduler_t *s, int pid) {
    pcb_t *p = find_pcb(s, pid);
    if (!p || p->state == PROC_EXIT || p->state == PROC_RUNNING) {
        return false;
    }

    p->state = PROC_READY;
    p->assigned_cpu = -1;
    snprintf(p->wait_reason, WAIT_REASON_LEN, "NONE");
    trace_log("SCHED PID %d -> READY", pid);
    return true;
}

bool sched_adjust_kmem_blocks(scheduler_t *s, int pid, int delta) {
    pcb_t *p = find_pcb(s, pid);
    if (!p || p->state == PROC_EXIT) {
        return false;
    }
    int updated = p->kmem_blocks + delta;
    p->kmem_blocks = (updated > 0) ? updated : 0;
    return true;
}

bool sched_set_mailbox_depth(scheduler_t *s, int pid, int depth) {
    pcb_t *p = find_pcb(s, pid);
    if (!p || p->state == PROC_EXIT) {
        return false;
    }
    p->mailbox_depth = (depth > 0) ? depth : 0;
    return true;
}

const pcb_t *sched_get_pcb(const scheduler_t *s, int pid) {
    return find_pcb_const(s, pid);
}

static int pick_next_ready_index(scheduler_t *s) {
    for (int offset = 0; offset < MAX_PROCS; offset++) {
        int idx = (s->rr_cursor + offset) % MAX_PROCS;
        pcb_t *cand = &s->table[idx];
        if (cand->in_use && cand->state == PROC_READY) {
            s->rr_cursor = (idx + 1) % MAX_PROCS;
            return idx;
        }
    }
    return -1;
}

void sched_tick(scheduler_t *s) {
    if (!s || s->paused) {
        return;
    }

    s->current_tick++;

    for (int i = 0; i < MAX_PROCS; i++) {
        pcb_t *p = &s->table[i];
        if (p->in_use && p->state == PROC_RUNNING) {
            p->state = PROC_READY;
            p->assigned_cpu = -1;
        }
    }

    for (int c = 0; c < NUM_CPUS; c++) {
        s->running_pid[c] = -1;
        int idx = pick_next_ready_index(s);
        if (idx >= 0) {
            pcb_t *p = &s->table[idx];
            p->state = PROC_RUNNING;
            p->assigned_cpu = c;
            snprintf(p->wait_reason, WAIT_REASON_LEN, "NONE");
            p->cpu_ticks++;
            s->running_pid[c] = p->pid;
            s->cpu_busy_ticks[c]++;
            if (s->last_pid[c] != p->pid) {
                trace_log("SCHED CPU%d dispatch PID %d", c, p->pid);
                s->last_pid[c] = p->pid;
            }
            if (p->entry_point) {
                p->entry_point(p->pid, s->current_tick);
            }
        }
    }
}

void sched_step(scheduler_t *s, uint32_t n_ticks) {
    if (!s) {
        return;
    }
    s->paused = false;
    for (uint32_t i = 0; i < n_ticks; i++) {
        sched_tick(s);
    }
    s->paused = true; /* step always ends paused */
}

void sched_pause(scheduler_t *s) {
    if (s) {
        s->paused = true;
        trace_log("SCHED paused");
    }
}

void sched_resume(scheduler_t *s) {
    if (s) {
        s->paused = false;
        trace_log("SCHED resumed");
    }
}

void cmd_ps(const scheduler_t *s) {
    if (!s) {
        return;
    }
    printf("PID   NAME                 STATE     CPU  TICKS  MBOX  KMEM  WAIT_REASON\n");
    printf("-------------------------------------------------------------------------\n");
    for (int i = 0; i < MAX_PROCS; i++) {
        const pcb_t *p = &s->table[i];
        if (p->in_use) {
            printf("%-5d %-20s %-9s %-4d %-6u %-5d %-5d %s\n",
                   p->pid,
                   p->name,
                   proc_state_name(p->state),
                   p->assigned_cpu,
                   p->cpu_ticks,
                   p->mailbox_depth,
                   p->kmem_blocks,
                   p->wait_reason);
        }
    }
}

void cmd_ps_pid(const scheduler_t *s, int pid) {
    const pcb_t *p = find_pcb_const(s, pid);
    if (!p) {
        printf("[ERR] PID %d not found.\n", pid);
        return;
    }
    printf("=== PCB Detail (PID %d) ===\n", p->pid);
    printf("  Name         : %s\n", p->name);
    printf("  State        : %s\n", proc_state_name(p->state));
    printf("  Assigned CPU : %d (NUM_CPUS=%d)\n", p->assigned_cpu, NUM_CPUS);
    printf("  Wait Reason  : %s\n", p->wait_reason);
    printf("  Entry Point  : 0x%llx\n", (unsigned long long)(uintptr_t)p->entry_point);
    printf("  CPU Ticks    : %u\n", p->cpu_ticks);
    printf("  Mailbox Depth: %d\n", p->mailbox_depth);
    printf("  Kernel Blocks: %d\n", p->kmem_blocks);
}