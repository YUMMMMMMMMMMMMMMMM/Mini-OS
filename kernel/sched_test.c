#include "pcb.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void) {
    scheduler_t sched;
    sched_init(&sched);

    sched_spawn(&sched, "shell", NULL, 2);
    sched_spawn(&sched, "idle", NULL, 1);
    sched_spawn(&sched, "mem_mgr", NULL, 4);

    printf("Mini-OS Process & Scheduler Harness (NUM_CPUS=%d, TICK_RATE=%d)\n",
           NUM_CPUS, TICK_RATE);
    printf("Commands: spawn <name> | kill <pid> | ps | ps <pid> | step [n] | pause | resume | quit\n\n");

    char line[128];
    while (printf("sched> ") && fgets(line, sizeof(line), stdin)) {
        line[strcspn(line, "\r\n")] = '\0';

        char cmd[32] = {0};
        char arg1[64] = {0};
        int parsed = sscanf(line, "%31s %63s", cmd, arg1);
        if (parsed <= 0) {
            continue;
        }

        if (strcmp(cmd, "quit") == 0 || strcmp(cmd, "exit") == 0) {
            break;
        } else if (strcmp(cmd, "spawn") == 0 && parsed >= 2) {
            int pid = sched_spawn(&sched, arg1, NULL, 1);
            if (pid > 0) {
                printf("[OK] Spawned '%s' with PID %d\n", arg1, pid);
            } else {
                printf("[ERR] Could not spawn '%s'\n", arg1);
            }
        } else if (strcmp(cmd, "kill") == 0 && parsed >= 2) {
            int pid = atoi(arg1);
            printf(sched_kill(&sched, pid) ? "[OK] Killed PID %d\n" : "[ERR] Kill failed for PID %d\n", pid);
        } else if (strcmp(cmd, "ps") == 0) {
            if (parsed >= 2) {
                cmd_ps_pid(&sched, atoi(arg1));
            } else {
                cmd_ps(&sched);
            }
        } else if (strcmp(cmd, "step") == 0) {
            uint32_t n = (parsed >= 2 && atoi(arg1) > 0) ? (uint32_t)atoi(arg1) : 1;
            sched_step(&sched, n);
            printf("[OK] Advanced %u tick(s) -> tick=%u (paused=%s)\n",
                   n, sched.current_tick, sched.paused ? "YES" : "NO");
        } else if (strcmp(cmd, "pause") == 0) {
            sched_pause(&sched);
            printf("[OK] Scheduler paused at tick %u\n", sched.current_tick);
        } else if (strcmp(cmd, "resume") == 0) {
            sched_resume(&sched);
            printf("[OK] Scheduler resumed at tick %u\n", sched.current_tick);
        } else {
            printf("[ERR] Unknown or incomplete command.\n");
        }
    }
    return 0;
}