/**
 * @file mm_demo.c
 * @brief Non-destructive guided demonstrations of OS memory management concepts.
 *
 * Each demo creates a stack-allocated MemoryManager instance (`sim`) so the
 * user's live interactive session remains completely untouched.
 */

#include "mm_demo.h"
#include "mm_core.h"
#include "mm_utils.h"
#include "mm_view.h"

#include <stddef.h>
#include <stdio.h>

void demo_placement_showdown(void)
{
    clear_screen();
    printf("========================================================================\n");
    printf("  DEMO 1/3 :: Placement Algorithm Showdown (Dynamic Partitioning)\n");
    printf("========================================================================\n");
    printf("Workload: Fill 1024 KB (P1=200, P2=150, P3=250, P4=100, P5=324),\n");
    printf("          free P2 (150 KB) and P4 (100 KB), then alloc P6=90, P7=140.\n\n");

    printf("%-12s  %-8s  %-8s  %-8s  %-10s  %s\n",
           "Algorithm", "P6(90)", "P7(140)", "Holes", "ExtFrag", "After Compact");
    printf("------------  --------  --------  --------  ----------  ----------------\n");

    /*
     * Demonstrates how First-Fit/Worst-Fit can split the 150 KB hole for P6(90),
     * leaving two non-contiguous 60 KB + 100 KB holes that block P7(140) until
     * compaction, whereas Best-Fit places P6(90) into the tighter 100 KB hole.
     */
    for (int a = 0; a < ALGO_COUNT; a++) {
        MemoryManager sim;
        mm_init(&sim, MODE_DYNAMIC, (FitAlgo)a);

        mm_alloc(&sim, 1, 200, NULL);
        mm_alloc(&sim, 2, 150, NULL);
        mm_alloc(&sim, 3, 250, NULL);
        mm_alloc(&sim, 4, 100, NULL);
        mm_alloc(&sim, 5, 324, NULL);
        mm_free(&sim, 2, NULL);
        mm_free(&sim, 4, NULL);

        MMStatus s6 = mm_alloc(&sim, 6, 90, NULL);
        MMStatus s7 = mm_alloc(&sim, 7, 140, NULL);
        MMStats st = mm_get_stats(&sim);

        const char *recovery = "Not needed";
        if (s7 == MM_ERR_NO_MEM_EXT_FRAG) {
            mm_compact(&sim, NULL);
            MMStatus retry = mm_alloc(&sim, 7, 140, NULL);
            recovery = (retry == MM_OK) ? "P7 RECOVERED" : "Failed";
        }

        printf("%-12s  %-8s  %-8s  %-8d  %3d %%       %s\n",
               mm_algo_name((FitAlgo)a),
               (s6 == MM_OK) ? "OK" : "FAIL",
               (s7 == MM_OK) ? "OK" : "EXT_FRAG",
               st.holes, st.ext_frag_pct, recovery);
    }
    pause_enter();
}

void demo_partitioning_schemes(void)
{
    clear_screen();
    printf("========================================================================\n");
    printf("  DEMO 2/3 :: Partitioning Schemes Comparison (First-Fit)\n");
    printf("========================================================================\n");
    printf("Workload: P1=45 KB, P2=110 KB, P3=210 KB, P4=300 KB, P5=60 KB.\n\n");

    printf("%-16s  %-8s  %-10s  %-10s  %-8s\n",
           "Mode", "OK/FAIL", "Used KB", "IntFrag", "Free KB");
    printf("----------------  --------  ----------  ----------  --------\n");

    /* Highlights internal fragmentation and partition limits vs. dynamic exact fit. */
    const int reqs[] = { 45, 110, 210, 300, 60 };
    for (int m = 0; m < MODE_COUNT; m++) {
        MemoryManager sim;
        mm_init(&sim, (PartitionMode)m, ALGO_FIRST);
        for (int i = 0; i < 5; i++) {
            mm_alloc(&sim, i + 1, reqs[i], NULL);
        }
        MMStats st = mm_get_stats(&sim);
        printf("%-16s  %d / %-4d  %4d KB     %4d KB     %4d KB\n",
               mm_mode_name((PartitionMode)m), st.ok_cnt, st.fail_cnt,
               st.used_kb, st.internal_frag_kb, st.free_kb);
    }
    pause_enter();
}

void demo_coalescing_compaction(void)
{
    clear_screen();
    printf("========================================================================\n");
    printf("  DEMO 3/3 :: Bidirectional Coalescing & Compaction Walkthrough\n");
    printf("========================================================================\n");

    MemoryManager sim;
    mm_init(&sim, MODE_DYNAMIC, ALGO_FIRST);
    mm_alloc(&sim, 1, 150, NULL);
    mm_alloc(&sim, 2, 150, NULL);
    mm_alloc(&sim, 3, 150, NULL);
    mm_alloc(&sim, 4, 150, NULL);
    mm_alloc(&sim, 5, 200, NULL);

    mm_free(&sim, 2, NULL);
    mm_free(&sim, 4, NULL);
    printf("Step 1: Freed P2 and P4 (creates two 150 KB holes flanking P3).\n");
    mm_print_overview_bar(&sim);

    /* Freeing the middle block (P3) triggers 3-way coalescing (left + P3 + right). */
    FreeInfo fi;
    mm_free(&sim, 3, &fi);
    printf("\nStep 2: Freed P3 -> 3-way bridge coalescing (left + right) into [%d..%d] (%d KB).\n",
           fi.final_base, fi.final_base + fi.final_size - 1, fi.final_size);
    mm_print_overview_bar(&sim);

    /* Compaction slides P5 downward next to P1, consolidating both free regions. */
    CompactInfo ci;
    mm_compact(&sim, &ci);
    printf("\nStep 3: Compacted RAM -> moved %d block(s), merged %d holes into 1 contiguous %d KB hole.\n",
           ci.moved_blocks, ci.holes_before, ci.free_kb);
    mm_print_overview_bar(&sim);

    pause_enter();
}
