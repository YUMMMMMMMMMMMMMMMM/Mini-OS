/**
 * @file mm_core.h
 * @brief Public interface for the core Mini-OS memory allocator engine.
 *
 * All functions declared in this module are pure state transitions on
 * MemoryManager and perform zero console I/O, enabling reuse across the
 * interactive shell, automated tests, and non-destructive guided demos.
 */

#ifndef MM_CORE_H
#define MM_CORE_H

#include "mm_types.h"

/**
 * @brief Returns the human-readable label for a PartitionMode enum value.
 * @param mode Partitioning mode identifier.
 * @return Null-terminated static display string (or "UNKNOWN" if out of range).
 */
const char *mm_mode_name(PartitionMode mode);

/**
 * @brief Returns the human-readable label for a FitAlgo enum value.
 * @param algo Placement algorithm identifier.
 * @return Null-terminated static display string (or "UNKNOWN" if out of range).
 */
const char *mm_algo_name(FitAlgo algo);

/**
 * @brief Initializes a MemoryManager with the given mode and algorithm, and
 *        populates its initial partition/hole layout.
 * @param mm   Pointer to the MemoryManager instance to initialize.
 * @param mode Initial partitioning mode.
 * @param algo Initial placement algorithm.
 */
void mm_init(MemoryManager *mm, PartitionMode mode, FitAlgo algo);

/**
 * @brief Resets the memory pool and allocation counters according to mm->mode,
 *        preserving the currently selected mode and placement algorithm.
 * @param mm Pointer to the MemoryManager instance to reset.
 */
void mm_reset(MemoryManager *mm);

/**
 * @brief Switches the partitioning mode and resets the memory pool.
 * @param mm   Pointer to the MemoryManager instance.
 * @param mode New partitioning mode.
 */
void mm_set_mode(MemoryManager *mm, PartitionMode mode);

/**
 * @brief Switches the placement algorithm without disturbing active allocations.
 * @param mm   Pointer to the MemoryManager instance.
 * @param algo New placement algorithm.
 */
void mm_set_algo(MemoryManager *mm, FitAlgo algo);

/**
 * @brief Computes current memory utilization and fragmentation statistics.
 * @param mm Read-only pointer to the MemoryManager instance.
 * @return Populated MMStats snapshot.
 */
MMStats mm_get_stats(const MemoryManager *mm);

/**
 * @brief Allocates memory for process @p pid of size @p req KB using mm->algo.
 *
 * In MODE_DYNAMIC, if the selected hole is strictly larger than @p req, the
 * hole is split exactly into an allocated block of @p req KB and a trailing
 * remainder hole.
 *
 * @param mm  Pointer to the MemoryManager instance.
 * @param pid Process ID in [MIN_PID, MAX_PID].
 * @param req Requested size in KB in [1, MEM_TOTAL_KB].
 * @param out Optional output struct receiving allocation details (may be NULL).
 * @return MM_OK on success, or a specific MMStatus error code on failure.
 */
MMStatus mm_alloc(MemoryManager *mm, int pid, int req, AllocInfo *out);

/**
 * @brief Frees the block owned by process @p pid.
 *
 * In MODE_DYNAMIC, performs bidirectional coalescing with adjacent free holes
 * (merging right first, then left) to prevent unnecessary hole proliferation.
 *
 * @param mm  Pointer to the MemoryManager instance.
 * @param pid Process ID whose memory should be released.
 * @param out Optional output struct receiving release/coalesce details (may be NULL).
 * @return MM_OK on success, or MM_ERR_INVALID_PID / MM_ERR_NOT_FOUND on error.
 */
MMStatus mm_free(MemoryManager *mm, int pid, FreeInfo *out);

/**
 * @brief Defragments physical RAM by sliding all allocated blocks contiguously
 *        toward address 0 and merging all free space into one trailing hole.
 *
 * Only supported in MODE_DYNAMIC.
 *
 * @param mm  Pointer to the MemoryManager instance.
 * @param out Optional output struct receiving compaction metrics (may be NULL).
 * @return MM_OK on success, or MM_ERR_NOT_DYNAMIC if not in dynamic mode.
 */
MMStatus mm_compact(MemoryManager *mm, CompactInfo *out);

#endif /* MM_CORE_H */
