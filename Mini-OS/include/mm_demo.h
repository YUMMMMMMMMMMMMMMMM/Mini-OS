/**
 * @file mm_demo.h
 * @brief Non-destructive guided demonstrations illustrating OS memory management
 *        concepts using isolated temporary MemoryManager instances.
 */

#ifndef MM_DEMO_H
#define MM_DEMO_H

/**
 * @brief Demo 1/3: Compares First-Fit, Best-Fit, and Worst-Fit on a fragmented
 *        dynamic RAM workload and demonstrates compaction recovery.
 */
void demo_placement_showdown(void);

/**
 * @brief Demo 2/3: Compares Fixed (unequal), Fixed (equal), and Dynamic
 *        partitioning modes under identical First-Fit allocation requests.
 */
void demo_partitioning_schemes(void);

/**
 * @brief Demo 3/3: Walks step-by-step through bidirectional 3-way bridge
 *        coalescing and full memory compaction with live RAM strip visuals.
 */
void demo_coalescing_compaction(void);

#endif /* MM_DEMO_H */
