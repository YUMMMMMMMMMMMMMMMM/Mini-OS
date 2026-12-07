/**
 * @file mm_view.c
 * @brief Console visualization, memory map rendering, statistics, and error output.
 */

#include "mm_view.h"
#include "mm_core.h"

#include <stdio.h>
#include <string.h>

void mm_print_overview_bar(const MemoryManager *mm)
{
    char strip[OVERVIEW_WIDTH + 1];
    memset(strip, '.', OVERVIEW_WIDTH);
    strip[OVERVIEW_WIDTH] = '\0';

    const int kb_per_cell = MEM_TOTAL_KB / OVERVIEW_WIDTH; /* 16 KB */

    for (int i = 0; i < mm->nblk; i++) {
        const Block *b = &mm->table[i];
        int start = b->base / kb_per_cell;
        /* Ceiling division ensures small blocks still occupy at least 1 cell. */
        int end   = (b->base + b->size + kb_per_cell - 1) / kb_per_cell;
        if (end > OVERVIEW_WIDTH) end = OVERVIEW_WIDTH;

        if (b->owner == 0) {
            for (int c = start; c < end; c++) strip[c] = '.';
        } else {
            int req_end = (b->base + b->req + kb_per_cell - 1) / kb_per_cell;
            if (req_end > end) req_end = end;
            for (int c = start; c < req_end; c++) strip[c] = '#';
            for (int c = req_end; c < end; c++)   strip[c] = '~';
        }
    }

    printf("\nRAM Strip (1 char = %d KB):\n", kb_per_cell);
    printf("0 KB [%s] %d KB\n", strip, MEM_TOTAL_KB);
    printf("     Legend: '#' = Active payload   '~' = Internal frag   '.' = Free\n");
}

void mm_print_map(const MemoryManager *mm)
{
    mm_print_overview_bar(mm);
    printf("\nIdx  Address (KB)    Size     Req    IntFrag  State / Owner   Bar (1 char = %d KB)\n",
           BAR_UNIT_KB);
    printf("---  ------------  -------  -------  -------  --------------  ------------------------\n");

    for (int i = 0; i < mm->nblk; i++) {
        const Block *b = &mm->table[i];
        int cells = (b->size + BAR_UNIT_KB - 1) / BAR_UNIT_KB;
        if (cells < 1) cells = 1;

        if (b->owner == 0) {
            const char *tag = (mm->mode == MODE_DYNAMIC) ? "FREE (hole)" : "FREE (part)";
            printf("%3d  %4d - %4d   %4d KB     -        -     %-14s  [",
                   i, b->base, b->base + b->size - 1, b->size, tag);
            for (int k = 0; k < cells; k++) putchar('.');
            printf("]\n");
        } else {
            int ifrag = b->size - b->req;
            int req_cells = (b->req + BAR_UNIT_KB - 1) / BAR_UNIT_KB;
            if (req_cells > cells) req_cells = cells;
            /* Guarantee at least one '~' indicator whenever internal frag > 0. */
            if (ifrag > 0 && req_cells == cells && cells > 1) req_cells--;

            char owner_buf[16];
            snprintf(owner_buf, sizeof owner_buf, "P%d", b->owner);

            printf("%3d  %4d - %4d   %4d KB  %4d KB  %4d KB  %-14s  [",
                   i, b->base, b->base + b->size - 1, b->size, b->req, ifrag, owner_buf);
            for (int k = 0; k < req_cells; k++) putchar('#');
            for (int k = req_cells; k < cells; k++) putchar('~');
            printf("]\n");
        }
    }
}

void mm_print_stats(const MemoryManager *mm)
{
    MMStats s = mm_get_stats(mm);
    printf("\n=== Memory Statistics (%s / %s) ===\n",
           mm_mode_name(mm->mode), mm_algo_name(mm->algo));
    printf("  Total RAM        : %4d KB\n", MEM_TOTAL_KB);
    printf("  Used / Free      : %4d KB / %4d KB\n", s.used_kb, s.free_kb);
    printf("  Active Processes : %4d\n", s.active_procs);
    printf("  Internal Frag    : %4d KB\n", s.internal_frag_kb);
    printf("  Free Holes       : %4d\n", s.holes);
    printf("  Largest Free     : %4d KB\n", s.largest_free_kb);
    printf("  External Frag    : %4d %%\n", s.ext_frag_pct);
    printf("  Alloc OK / FAIL  : %4d / %d\n", s.ok_cnt, s.fail_cnt);
    printf("  Summary          : %s/%s %d/%d KB %dh %d%% %df\n",
           mm_mode_name(mm->mode), mm_algo_name(mm->algo),
           s.used_kb, MEM_TOTAL_KB, s.holes, s.ext_frag_pct, s.fail_cnt);
}

void mm_print_status_error(MMStatus st, int pid, int req)
{
    switch (st) {
    case MM_ERR_INVALID_PID:
        printf("  [ERR] Invalid PID (must be %d..%d).\n", MIN_PID, MAX_PID);
        break;
    case MM_ERR_INVALID_SIZE:
        printf("  [ERR] Invalid size (must be 1..%d KB).\n", MEM_TOTAL_KB);
        break;
    case MM_ERR_DUP_PID:
        printf("  [ERR] Process P%d already holds memory.\n", pid);
        break;
    case MM_ERR_NOT_FOUND:
        printf("  [ERR] Process P%d not found.\n", pid);
        break;
    case MM_ERR_NO_MEM_EXT_FRAG:
        printf("  [ERR] External fragmentation: enough total free RAM for %d KB, "
               "but no single hole fits. Run 'compact'.\n", req);
        break;
    case MM_ERR_NO_MEM_PART_LIMIT:
        printf("  [ERR] Partition limit: %d KB exceeds the largest fixed partition.\n", req);
        break;
    case MM_ERR_NO_MEM_TOTAL:
        printf("  [ERR] Out of memory: insufficient free RAM for %d KB.\n", req);
        break;
    case MM_ERR_TABLE_FULL:
        printf("  [ERR] Block table full (%d entries max); cannot split hole.\n", MAX_BLOCKS);
        break;
    case MM_ERR_NOT_DYNAMIC:
        printf("  [ERR] Compaction is only available in DYNAMIC mode.\n");
        break;
    default:
        break;
    }
}

void mm_print_dashboard_footer(const MemoryManager *mm)
{
    MMStats s = mm_get_stats(mm);
    printf("\n========================================================================\n");
    printf("  Mini-OS :: Memory Management Module (MM)             Pool: %d KB\n", MEM_TOTAL_KB);
    printf("  Mode: %-15s   Algo: %-9s   Used: %4d/%d KB (%d free)\n",
           mm_mode_name(mm->mode), mm_algo_name(mm->algo),
           s.used_kb, MEM_TOTAL_KB, s.holes);
    printf("------------------------------------------------------------------------\n");
    printf("  1) mode      2) algo      3) alloc     4) free      5) compact\n");
    printf("  6) map       7) stats     8) demo      9) reset     ?) help    0) exit\n");
    printf("========================================================================\n");
}
