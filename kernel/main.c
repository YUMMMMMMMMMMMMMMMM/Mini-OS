/* visionOS: boot, shell task, kernel service and timer loop */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#include <sys/select.h>
#include <unistd.h>
#else
#include <conio.h>
#include <windows.h>
#endif
#include "ipc.h"
#include "kmem.h"
#include "timer.h"
#include "trace.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void mm_task_entry(void);

static scheduler_t sched;
static char line[IPC_TEXT_LEN];
static int len, pending_steps, awaiting;
static bool line_ready, need_prompt = true;

/* ---- scripted tasks: c = compute, s = sleep 5 ticks, x = exit, loops ---- */
typedef struct { const char *name; int blocks; const char *steps; } Script;
static const Script scripts[] = {
    { "worker", 3, "ccsccx" }, { "sleeper", 2, "cs" }, { "hog", 8, "c" }
};
static struct { int pid, pc; uint32_t wake; const Script *sc; } job[MAX_PROCS];

static void script_entry(int pid, uint32_t tick) {
    for (int i = 0; i < MAX_PROCS; i++) {
        if (job[i].pid != pid) continue;
        if (!job[i].sc->steps[job[i].pc]) job[i].pc = 0;
        char step = job[i].sc->steps[job[i].pc++];
        if (step == 's') {
            job[i].wake = tick + 5;
            sched_set_blocked(&sched, pid, "TIMER");
        } else if (step == 'x') {
            sched_kill(&sched, pid);
        }
        return;
    }
}

static void spawn_script(const char *name) {
    for (size_t k = 0; k < sizeof scripts / sizeof scripts[0]; k++) {
        if (strcmp(name, scripts[k].name) != 0) continue;
        int pid = sched_spawn(&sched, name, script_entry, 0);
        if (pid < 0) { puts("Process table full."); return; }
        if (!kmem_alloc(pid, scripts[k].blocks)) {
            sched_kill(&sched, pid);
            puts("Not enough kernel memory.");
            return;
        }
        for (int i = 0; i < MAX_PROCS; i++) {
            const pcb_t *p = job[i].pid ? sched_get_pcb(&sched, job[i].pid) : NULL;
            if (!p || p->state == PROC_EXIT) {
                job[i].pid = pid; job[i].pc = 0; job[i].wake = 0; job[i].sc = &scripts[k];
                break;
            }
        }
        printf("Spawned PID %d (%s).\n", pid, name);
        return;
    }
    puts("usage: spawn <worker|sleeper|hog>");
}

/* ---- module hook ---- */
static void mm_entry(int pid, uint32_t tick) {
    (void)tick;
    mm_task_entry();
    ipc_wait(pid);
}

static bool mm_alive(void) {
    const pcb_t *p = sched_get_pcb(&sched, TASK_MM);
    return p && p->state != PROC_EXIT;
}

static void run_module(const char *name) {
    if (strcmp(name, "mm") != 0) { puts("usage: run mm"); return; }
    if (mm_alive()) { puts("mm is already running."); return; }
    for (int i = 0; i < MAX_PROCS; i++)      /* clear an old, killed mm */
        if (sched.table[i].pid == TASK_MM) sched.table[i].in_use = false;
    int next = sched.next_pid;
    sched.next_pid = TASK_MM;                /* PID 2 is reserved for mm */
    sched_spawn(&sched, "mm", mm_entry, 0);
    sched.next_pid = next;
    puts("[kernel] module 'mm' running as PID 2");
}

/* ---- kernel side ---- */
static void cmd_top(void) {
    puts("=== top ===\nPID  NAME             STATE     TICKS");
    for (int i = 0; i < MAX_PROCS; i++) {
        const pcb_t *p = &sched.table[i];
        if (p->in_use)
            printf("%-4d %-16s %-9s %u\n", p->pid, p->name, proc_state_name(p->state), p->cpu_ticks);
    }
    for (int c = 0; c < NUM_CPUS; c++) {
        unsigned pct = sched.current_tick ? sched.cpu_busy_ticks[c] * 100u / sched.current_tick : 0;
        printf("CPU%d utilization since boot: %u%%\n", c, pct);
    }
    printf("Memory blocks: total %d, used %d, free %d\n",
           KMEM_BLOCKS, kmem_used(), KMEM_BLOCKS - kmem_used());
}

static void kernel_service(void) {
    IpcMsg m;
    while (ipc_recv(TASK_KERNEL, &m)) {
        char cmd[16] = "", arg[16] = "";
        sscanf(m.text, "%15s %15s", cmd, arg);
        int n = atoi(arg);
        if (!strcmp(cmd, "time")) cmd_time();
        else if (!strcmp(cmd, "ps")) { if (*arg) cmd_ps_pid(&sched, n); else cmd_ps(&sched); }
        else if (!strcmp(cmd, "mem")) cmd_mem();
        else if (!strcmp(cmd, "top")) cmd_top();
        else if (!strcmp(cmd, "run")) run_module(arg);
        else if (!strcmp(cmd, "spawn")) spawn_script(arg);
        else if (!strcmp(cmd, "kill")) {
            if (n == TASK_SHELL) puts("The shell cannot be killed.");
            else puts(sched_kill(&sched, n) ? "Killed." : "No such live PID.");
        }
        else if (!strcmp(cmd, "pause")) { sched_pause(&sched); puts("Paused."); }
        else if (!strcmp(cmd, "resume")) { sched_resume(&sched); puts("Resumed."); }
        else if (!strcmp(cmd, "step")) pending_steps = n > 0 ? n : 1;
        else if (!strcmp(cmd, "trace")) {
            if (!strcmp(arg, "on")) trace_set(true);
            else if (!strcmp(arg, "off")) trace_set(false);
            else trace_dump(n);
        }
        else printf("Unknown command '%s'. Type 'help'.\n", cmd);
    }
}

/* ---- shell task: talks to kernel and module only by IPC ---- */
static void to_module(int type, int a0, int a1) {
    IpcMsg m = { .type = type, .src = TASK_SHELL, .dst = TASK_MM,
                 .tick = kernel_get_tick(), .arg = { a0, a1, 0 } };
    if (!mm_alive()) puts("Module not running. Type 'run mm'.");
    else if (ipc_send(&m)) {
        awaiting++;
        if (sched.paused) puts("Request queued; 'step' or 'resume' lets mm answer.");
    }
}

static int pick(const char *s, const char *a, const char *b, const char *c) {
    return !strcmp(s, a) ? 0 : !strcmp(s, b) ? 1 : !strcmp(s, c) ? 2 : -1;
}

static void shell_command(const char *text) {
    char cmd[16] = "", a[16] = "", b[16] = "";
    if (sscanf(text, "%15s %15s %15s", cmd, a, b) < 1) return;
    if (!strcmp(cmd, "help")) {
        puts("Kernel: help clear time ps [pid] top mem spawn <worker|sleeper|hog> kill <pid>\n"
             "        trace [on|off|N] pause step [n] resume run mm exit\n"
             "Module: mode <uneq|eq|dyn> algo <first|best|worst> alloc <pid> <kb> free <pid>\n"
             "        compact map stats reset demo [1|2|3|0=all]");
    } else if (!strcmp(cmd, "clear")) {
#ifdef _WIN32
        system("cls");
#else
        fputs("\033[2J\033[H", stdout);
#endif
    } else if (!strcmp(cmd, "exit")) exit(0);
    else if (!strcmp(cmd, "alloc")) to_module(MSG_MM_ALLOC, atoi(a), atoi(b));
    else if (!strcmp(cmd, "free")) to_module(MSG_MM_FREE, atoi(a), 0);
    else if (!strcmp(cmd, "compact")) to_module(MSG_MM_COMPACT, 0, 0);
    else if (!strcmp(cmd, "map")) to_module(MSG_MM_MAP, 0, 0);
    else if (!strcmp(cmd, "stats")) to_module(MSG_MM_STATS, 0, 0);
    else if (!strcmp(cmd, "reset")) to_module(MSG_MM_RESET, 0, 0);
    else if (!strcmp(cmd, "demo")) to_module(MSG_MM_DEMO, atoi(a), 0);
    else if (!strcmp(cmd, "mode")) to_module(MSG_MM_SETMODE, pick(a, "uneq", "eq", "dyn"), 0);
    else if (!strcmp(cmd, "algo")) to_module(MSG_MM_SETALGO, pick(a, "first", "best", "worst"), 0);
    else {
        IpcMsg m = { .type = MSG_SYS, .src = TASK_SHELL, .dst = TASK_KERNEL };
        snprintf(m.text, sizeof m.text, "%s", text);
        ipc_send(&m);
        kernel_service();                     /* trap into the kernel */
        if (!strcmp(cmd, "top") && mm_alive()) to_module(MSG_MM_TOPLINE, 0, 0);
    }
}

static void shell_entry(int pid, uint32_t tick) {
    (void)tick;
    IpcMsg r;
    while (ipc_recv(pid, &r)) {
        if (r.type == MSG_MM_REPLY_LINE) puts(r.text);
        else if (r.type == MSG_MM_REPLY_DONE && awaiting > 0) { awaiting--; need_prompt = true; }
    }
    if (line_ready) {
        line_ready = false;
        need_prompt = true;
        shell_command(line);
    }
    sched_set_blocked(&sched, pid, "KEYBOARD");
}

/* ---- timer and keyboard ---- */
static void one_tick(bool stepping) {
    for (int i = 0; i < MAX_PROCS; i++) {     /* wake sleeping tasks */
        const pcb_t *p = job[i].pid ? sched_get_pcb(&sched, job[i].pid) : NULL;
        if (p && p->state == PROC_BLOCKED && sched.current_tick + 1 >= job[i].wake)
            sched_set_ready(&sched, job[i].pid);
    }
    if (stepping) sched_step(&sched, 1); else sched_tick(&sched);
}

static void key(int ch) {
    if (ch == '\r' || ch == '\n') { line[len] = '\0'; len = 0; line_ready = true; }
    else if (len < (int)sizeof line - 1) line[len++] = (char)ch;
}

static void poll_keyboard(void) {             /* waits about one tick */
    bool accept = !line_ready && (!awaiting || sched.paused);
#ifdef _WIN32
    Sleep(1000 / TICK_RATE);
    while (accept && !line_ready && _kbhit()) {
        int ch = _getch();
        if (ch == '\b') { if (len > 0) { len--; fputs("\b \b", stdout); } }
        else { putchar(ch == '\r' ? '\n' : ch); key(ch); }
    }
#else
    fd_set set;
    struct timeval tv = { 0, 1000000 / TICK_RATE };
    FD_ZERO(&set);
    if (accept) FD_SET(0, &set);
    if (select(1, &set, NULL, NULL, &tv) > 0) {
        char ch;
        do {
            if (read(0, &ch, 1) != 1) exit(0);
            key(ch);
        } while (ch != '\n');
    }
#endif
    fflush(stdout);
}

static void on_exit_cleanup(int pid) {
    ipc_cleanup(pid);
    kmem_free_all(pid);
    if (pid == TASK_MM) awaiting = 0;
}

int main(void) {
    sched_init(&sched); timer_init(&sched); ipc_init(&sched); kmem_init(&sched);
    sched_set_cleanup_cb(&sched, on_exit_cleanup);
    sched_spawn(&sched, "shell", shell_entry, 0);
    sched.next_pid = TASK_MM + 1;
    puts("visionOS booted. Type 'help'.");
    for (;;) {
        if (need_prompt && !line_ready && (!awaiting || sched.paused)) {
            printf("mini-os> ");
            fflush(stdout);
            need_prompt = false;
        }
        poll_keyboard();
        const pcb_t *sh = sched_get_pcb(&sched, TASK_SHELL);
        if (line_ready || sh->mailbox_depth > 0) {
            sched_set_ready(&sched, TASK_SHELL);
            if (sched.paused) shell_entry(TASK_SHELL, sched.current_tick);
        }
        if (!sched.paused && !pending_steps) one_tick(false);
        if (pending_steps) {
            while (pending_steps > 0) { one_tick(true); pending_steps--; }
            printf("Stepped to tick %d (paused).\n", kernel_get_tick());
            need_prompt = true;
        }
    }
}
