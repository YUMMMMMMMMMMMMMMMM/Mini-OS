/**
 * @file mm_view.h
 * @brief Console visualization, statistics reporting, and error formatting
 *        for the Mini-OS Memory Management Module.
 */

#ifndef MM_VIEW_H
#define MM_VIEW_H

#include "mm_types.h"

/**
 * @brief Renders the 64-character horizontal RAM overview strip (16 KB/char)
 *        showing active payload ('#'), internal fragmentation ('~'), and free ('.').
 * @param mm Read-only pointer to the MemoryManager instance.
 */
void mm_print_overview_bar(const MemoryManager *mm);

/**
 * @brief Prints the overview strip followed by the full sorted block table
 *        with per-block addresses, sizes, internal fragmentation, and ASCII bars.
 * @param mm Read-only pointer to the MemoryManager instance.
 */
void mm_print_map(const MemoryManager *mm);

/**
 * @brief Prints detailed utilization, fragmentation, and allocation counters.
 * @param mm Read-only pointer to the MemoryManager instance.
 */
void mm_print_stats(const MemoryManager *mm);

/**
 * @brief Prints a human-readable error message corresponding to an MMStatus code.
 * @param st  Status code returned by mm_alloc(), mm_free(), or mm_compact().
 * @param pid Relevant process ID (used in duplicate/not-found messages).
 * @param req Relevant requested size in KB (used in out-of-memory messages).
 */
void mm_print_status_error(MMStatus st, int pid, int req);

/**
 * @brief Prints the interactive command menu footer summarizing current mode,
 *        algorithm, used RAM, and free hole count.
 * @param mm Read-only pointer to the MemoryManager instance.
 */
void mm_print_dashboard_footer(const MemoryManager *mm);

#endif /* MM_VIEW_H */
