/**
 * @file mm_shell.c
 * @brief Interactive command-line REPL shell and command dispatch handlers.
 */

#include "mm_shell.h"
#include "mm_core.h"
#include "mm_demo.h"
#include "mm_utils.h"
#include "mm_view.h"

#include <stdio.h>
#include <stdlib.h>

/* ==========================================================================
 * 1. STATIC COMMAND HANDLERS
 * ========================================================================== */

static void cmd_help(void)
{
    printf("=== Mini-OS MM Command Reference ===\n");
    printf("  1 | mode  [uneq|eq|dyn]     Switch partitioning mode (resets pool)\n");
    printf("  2 | algo  [first|best|worst] Switch fit algorithm (preserves RAM)\n");
    printf("  3 | alloc <pid> <size_kb>   Allocate memory to process P<pid>\n");
    printf("  4 | free  <pid>             Release memory held by P<pid>\n");
    printf("  5 | compact                 Defragment RAM (Dynamic mode only)\n");
    printf("  6 | map                     Show detailed block table & RAM strip\n");
    printf("  7 | stats                   Show fragmentation & allocation stats\n");
    printf("  8 | demo  [1|2|3|all]       Run non-destructive guided demos\n");
    printf("  9 | reset                   Reset memory pool & counters\n");
    printf("  cls | clear                 Clear screen\n");
    printf("  0 | q | exit                Exit module\n");
    printf("  Tip: Optional 'mm' prefix is supported (e.g., 'mm alloc 1 200').\n");
}

static void cmd_mode(MemoryManager *mm, int argc, char *argv[])
{
    char buf[64];
    const char *arg = NULL;

    if (argc >= 2) {
        arg = argv[1];
    } else {
        printf("  Mode (1=Fixed unequal, 2=Fixed equal, 3=Dynamic): ");
        fflush(stdout);
        if (!fgets(buf, sizeof buf, stdin)) exit(0);
        char *toks[2];
        if (tokenize(buf, toks, 2) >= 1) arg = toks[0];
    }

    PartitionMode next;
    if (!arg) {
        clear_screen();
        printf("  [ERR] No mode specified.\n");
        mm_print_overview_bar(mm);
        return;
    } else if (str_eq_ci(arg, "1") || str_eq_ci(arg, "uneq")) {
        next = MODE_FIXED_UNEQ;
    } else if (str_eq_ci(arg, "2") || str_eq_ci(arg, "eq")) {
        next = MODE_FIXED_EQ;
    } else if (str_eq_ci(arg, "3") || str_eq_ci(arg, "dyn") || str_eq_ci(arg, "dynamic")) {
        next = MODE_DYNAMIC;
    } else {
        clear_screen();
        printf("  [ERR] Unknown mode '%s'. Use 1/uneq, 2/eq, or 3/dyn.\n", arg);
        mm_print_overview_bar(mm);
        return;
    }

    mm_set_mode(mm, next);
    clear_screen();
    printf("  [OK] Mode set to %s. Memory pool reset.\n", mm_mode_name(mm->mode));
    mm_print_overview_bar(mm);
}

static void cmd_algo(MemoryManager *mm, int argc, char *argv[])
{
    char buf[64];
    const char *arg = NULL;

    if (argc >= 2) {
        arg = argv[1];
    } else {
        printf("  Algorithm (1=First-Fit, 2=Best-Fit, 3=Worst-Fit): ");
        fflush(stdout);
        if (!fgets(buf, sizeof buf, stdin)) exit(0);
        char *toks[2];
        if (tokenize(buf, toks, 2) >= 1) arg = toks[0];
    }

    FitAlgo next;
    if (!arg) {
        clear_screen();
        printf("  [ERR] No algorithm specified.\n");
        mm_print_overview_bar(mm);
        return;
    } else if (str_eq_ci(arg, "1") || str_eq_ci(arg, "first")) {
        next = ALGO_FIRST;
    } else if (str_eq_ci(arg, "2") || str_eq_ci(arg, "best")) {
        next = ALGO_BEST;
    } else if (str_eq_ci(arg, "3") || str_eq_ci(arg, "worst")) {
        next = ALGO_WORST;
    } else {
        clear_screen();
        printf("  [ERR] Unknown algorithm '%s'. Use 1/first, 2/best, or 3/worst.\n", arg);
        mm_print_overview_bar(mm);
        return;
    }

    mm_set_algo(mm, next);
    clear_screen();
    printf("  [OK] Algorithm set to %s (active allocations preserved).\n", mm_algo_name(mm->algo));
    mm_print_overview_bar(mm);
}

static void cmd_alloc(MemoryManager *mm, int argc, char *argv[])
{
    char buf1[64], buf2[64];
    int pid = 0, req = 0;
    bool ok_pid = false, ok_req = false;

    if (argc >= 3) {
        ok_pid = parse_int(argv[1], &pid);
        ok_req = parse_int(argv[2], &req);
    } else {
        char *t[2];
        printf("  Process ID (%d-%d): ", MIN_PID, MAX_PID);
        fflush(stdout);
        if (!fgets(buf1, sizeof buf1, stdin)) exit(0);
        if (tokenize(buf1, t, 2) >= 1) ok_pid = parse_int(t[0], &pid);

        printf("  Size in KB (1-%d): ", MEM_TOTAL_KB);
        fflush(stdout);
        if (!fgets(buf2, sizeof buf2, stdin)) exit(0);
        if (tokenize(buf2, t, 2) >= 1) ok_req = parse_int(t[0], &req);
    }

    clear_screen();
    if (!ok_pid || !ok_req) {
        printf("  [ERR] Usage: alloc <pid> <size_kb> (integers required).\n");
        mm_print_overview_bar(mm);
        return;
    }

    AllocInfo info;
    MMStatus st = mm_alloc(mm, pid, req, &info);
    if (st == MM_OK) {
        printf("  [OK] P%d allocated at [%d..%d] (%d KB block, %d KB req, %d KB int. frag)",
               info.pid, info.base, info.base + info.block_size - 1,
               info.block_size, info.req_size, info.internal_frag);
        if (info.did_split) {
            printf(" | split %d KB hole -> %d KB + %d KB hole",
                   info.orig_hole_size, info.block_size, info.rem_hole_size);
        }
        putchar('\n');
    } else {
        mm_print_status_error(st, pid, req);
    }
    mm_print_overview_bar(mm);
}

static void cmd_free(MemoryManager *mm, int argc, char *argv[])
{
    char buf[64];
    int pid = 0;
    bool ok_pid = false;

    if (argc >= 2) {
        ok_pid = parse_int(argv[1], &pid);
    } else {
        char *t[2];
        printf("  Process ID (%d-%d): ", MIN_PID, MAX_PID);
        fflush(stdout);
        if (!fgets(buf, sizeof buf, stdin)) exit(0);
        if (tokenize(buf, t, 2) >= 1) ok_pid = parse_int(t[0], &pid);
    }

    clear_screen();
    if (!ok_pid) {
        printf("  [ERR] Usage: free <pid> (integer required).\n");
        mm_print_overview_bar(mm);
        return;
    }

    FreeInfo info;
    MMStatus st = mm_free(mm, pid, &info);
    if (st == MM_OK) {
        printf("  [FREE] P%d released (%d KB)", info.pid, info.released_size);
        if (info.merged_left && info.merged_right) {
            printf(" | coalesced (left + right) into hole [%d..%d] (%d KB)",
                   info.final_base, info.final_base + info.final_size - 1, info.final_size);
        } else if (info.merged_left) {
            printf(" | coalesced (left) into hole [%d..%d] (%d KB)",
                   info.final_base, info.final_base + info.final_size - 1, info.final_size);
        } else if (info.merged_right) {
            printf(" | coalesced (right) into hole [%d..%d] (%d KB)",
                   info.final_base, info.final_base + info.final_size - 1, info.final_size);
        }
        putchar('\n');
    } else {
        mm_print_status_error(st, pid, 0);
    }
    mm_print_overview_bar(mm);
}

static void cmd_compact(MemoryManager *mm)
{
    CompactInfo info;
    MMStatus st = mm_compact(mm, &info);
    clear_screen();
    if (st == MM_OK) {
        printf("  [COMPACT] Moved %d block(s); merged %d hole(s) into [%d..%d] (%d KB free).\n",
               info.moved_blocks, info.holes_before,
               info.free_base, MEM_TOTAL_KB - 1, info.free_kb);
    } else {
        mm_print_status_error(st, 0, 0);
    }
    mm_print_overview_bar(mm);
}

static void cmd_demo(const MemoryManager *mm, int argc, char *argv[])
{
    const char *which = (argc >= 2) ? argv[1] : "all";

    if (str_eq_ci(which, "1")) {
        demo_placement_showdown();
    } else if (str_eq_ci(which, "2")) {
        demo_partitioning_schemes();
    } else if (str_eq_ci(which, "3")) {
        demo_coalescing_compaction();
    } else if (str_eq_ci(which, "all")) {
        demo_placement_showdown();
        demo_partitioning_schemes();
        demo_coalescing_compaction();
    } else {
        clear_screen();
        printf("  [ERR] Unknown demo '%s'. Use: demo 1 | 2 | 3 | all.\n", which);
        mm_print_overview_bar(mm);
        return;
    }

    clear_screen();
    printf("  [OK] Returned from demo (active memory session untouched).\n");
    mm_print_overview_bar(mm);
}

/* ==========================================================================
 * 2. PUBLIC SHELL LOOP
 * ========================================================================== */

int mm_shell_run(MemoryManager *mm)
{
    clear_screen();
    printf("  [READY] Mini-OS Memory Management Module initialized (%d KB).\n", MEM_TOTAL_KB);
    mm_print_overview_bar(mm);

    char line[256];
    char *tokens[8];

    for (;;) {
        mm_print_dashboard_footer(mm);
        printf("mm> ");
        fflush(stdout);

        if (!fgets(line, sizeof line, stdin)) {
            putchar('\n');
            return 0;
        }

        int ntok = tokenize(line, tokens, 8);
        if (ntok == 0) {
            clear_screen();
            mm_print_overview_bar(mm);
            continue;
        }

        /* Allow optional 'mm' command prefix (e.g., "mm alloc 1 200"). */
        char **cargv = tokens;
        int    cargc = ntok;
        if (cargc > 1 && str_eq_ci(cargv[0], "mm")) {
            cargv++;
            cargc--;
        }

        const char *cmd = cargv[0];

        if (str_eq_ci(cmd, "1") || str_eq_ci(cmd, "mode")) {
            cmd_mode(mm, cargc, cargv);
        } else if (str_eq_ci(cmd, "2") || str_eq_ci(cmd, "algo")) {
            cmd_algo(mm, cargc, cargv);
        } else if (str_eq_ci(cmd, "3") || str_eq_ci(cmd, "alloc")) {
            cmd_alloc(mm, cargc, cargv);
        } else if (str_eq_ci(cmd, "4") || str_eq_ci(cmd, "free")) {
            cmd_free(mm, cargc, cargv);
        } else if (str_eq_ci(cmd, "5") || str_eq_ci(cmd, "compact")) {
            cmd_compact(mm);
        } else if (str_eq_ci(cmd, "6") || str_eq_ci(cmd, "map")) {
            clear_screen();
            mm_print_map(mm);
        } else if (str_eq_ci(cmd, "7") || str_eq_ci(cmd, "stats")) {
            clear_screen();
            mm_print_stats(mm);
        } else if (str_eq_ci(cmd, "8") || str_eq_ci(cmd, "demo")) {
            cmd_demo(mm, cargc, cargv);
        } else if (str_eq_ci(cmd, "9") || str_eq_ci(cmd, "reset")) {
            clear_screen();
            mm_reset(mm);
            printf("  [OK] Memory pool and statistics reset.\n");
            mm_print_overview_bar(mm);
        } else if (str_eq_ci(cmd, "cls") || str_eq_ci(cmd, "clear")) {
            clear_screen();
            mm_print_overview_bar(mm);
        } else if (str_eq_ci(cmd, "?") || str_eq_ci(cmd, "h") || str_eq_ci(cmd, "help")) {
            clear_screen();
            cmd_help();
        } else if (str_eq_ci(cmd, "0") || str_eq_ci(cmd, "q") ||
                   str_eq_ci(cmd, "quit") || str_eq_ci(cmd, "exit")) {
            clear_screen();
            printf("  Exiting Mini-OS Memory Management Module.\n");
            return 0;
        } else {
            clear_screen();
            printf("  [ERR] Unknown command '%s'. Type '?' or 'help' for usage.\n", cmd);
            mm_print_overview_bar(mm);
        }
    }
}
