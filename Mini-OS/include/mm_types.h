/**
 * @file mm_types.h
 * @brief Shared constants, enumerations, and data structures for the Mini-OS
 *        Memory Management Module (CpE 3106 - Operating Systems, Group 2).
 *
 * Simulated Physical RAM : 1024 KB (tracked via a sorted contiguous block table)
 * Partitioning Modes     : Fixed (Unequal), Fixed (Equal), Dynamic
 * Placement Algorithms   : First-Fit, Best-Fit, Worst-Fit
 * Dynamic Features       : Exact block splitting, bidirectional coalescing,
 *                          and full memory compaction (defragmentation)
 */

#ifndef MM_TYPES_H
#define MM_TYPES_H

#include <stdbool.h>

/* ==========================================================================
 * 1. SYSTEM CONFIGURATION CONSTANTS
 * ========================================================================== */

/** Total simulated physical RAM capacity in kilobytes (KB). */
#define MEM_TOTAL_KB    1024

/** Maximum number of partition/hole entries tracked in the block table. */
#define MAX_BLOCKS      128

/** Inclusive lower and upper bounds for simulated process identifiers (PIDs). */
#define MIN_PID         1
#define MAX_PID         999

/** Character width of the horizontal RAM strip (64 chars * 16 KB/char = 1024 KB). */
#define OVERVIEW_WIDTH  64

/** Scale factor for per-block ASCII bars in the detailed memory map (1 char = 32 KB). */
#define BAR_UNIT_KB     32

/* ==========================================================================
 * 2. ENUMERATIONS
 * ========================================================================== */

/**
 * @brief Memory partitioning strategies supported by the simulator.
 */
typedef enum {
    MODE_FIXED_UNEQ = 0, /**< Fixed-size partitions with unequal sizes (6 partitions). */
    MODE_FIXED_EQ   = 1, /**< Fixed-size partitions with uniform 128 KB sizes (8 partitions). */
    MODE_DYNAMIC    = 2, /**< Variable-size partitions with splitting, coalescing, compaction. */
    MODE_COUNT      = 3  /**< Total number of partitioning modes (array bounds sentinel). */
} PartitionMode;

/**
 * @brief Placement (fit) algorithms used to select an eligible free block.
 */
typedef enum {
    ALGO_FIRST = 0, /**< First-Fit: selects the lowest-address free block large enough. */
    ALGO_BEST  = 1, /**< Best-Fit: selects the smallest free block large enough. */
    ALGO_WORST = 2, /**< Worst-Fit: selects the largest available free block. */
    ALGO_COUNT = 3  /**< Total number of placement algorithms (array bounds sentinel). */
} FitAlgo;

/**
 * @brief Status codes returned by the core memory management engine.
 */
typedef enum {
    MM_OK = 0,                /**< Operation succeeded. */
    MM_ERR_INVALID_PID,       /**< PID is outside [MIN_PID, MAX_PID]. */
    MM_ERR_INVALID_SIZE,      /**< Requested size is outside [1, MEM_TOTAL_KB]. */
    MM_ERR_DUP_PID,           /**< A block is already owned by the specified PID. */
    MM_ERR_NOT_FOUND,         /**< No active allocation exists for the specified PID. */
    MM_ERR_NO_MEM_TOTAL,      /**< Total free RAM is insufficient for the request. */
    MM_ERR_NO_MEM_EXT_FRAG,   /**< Dynamic mode: total free RAM suffices, no single hole fits. */
    MM_ERR_NO_MEM_PART_LIMIT, /**< Fixed mode: request exceeds the largest partition size. */
    MM_ERR_TABLE_FULL,        /**< Dynamic split cannot proceed because MAX_BLOCKS is reached. */
    MM_ERR_NOT_DYNAMIC        /**< Compaction requested while not in MODE_DYNAMIC. */
} MMStatus;

/* ==========================================================================
 * 3. DATA STRUCTURES
 * ========================================================================== */

/**
 * @brief Represents one contiguous region (allocated block or free hole/partition)
 *        within simulated physical RAM.
 *
 * Invariant: Across MemoryManager.table[0 .. nblk - 1], blocks are ordered by
 * ascending base address, cover [0, MEM_TOTAL_KB) contiguously without gaps or
 * overlaps, and satisfy sum(size) == MEM_TOTAL_KB.
 */
typedef struct {
    int base;  /**< Starting physical address in KB (0 .. MEM_TOTAL_KB - 1). */
    int size;  /**< Total block/partition span in KB. */
    int req;   /**< Requested payload size in KB (0 when free). */
    int owner; /**< 0 = FREE, >0 = owning Process ID (MIN_PID .. MAX_PID). */
} Block;

/**
 * @brief Complete state of a memory manager instance.
 */
typedef struct {
    PartitionMode mode;              /**< Active partitioning mode. */
    FitAlgo       algo;              /**< Active placement algorithm. */
    Block         table[MAX_BLOCKS]; /**< Sorted table of RAM blocks and holes. */
    int           nblk;              /**< Number of active entries in table[]. */
    int           ok_cnt;            /**< Cumulative successful allocation count. */
    int           fail_cnt;          /**< Cumulative failed allocation count. */
} MemoryManager;

/**
 * @brief Diagnostic details populated upon a successful mm_alloc() call.
 */
typedef struct {
    int  pid;            /**< Allocated process ID. */
    int  base;           /**< Starting address (KB) of the assigned block. */
    int  block_size;     /**< Assigned block size (KB). */
    int  req_size;       /**< Process requested size (KB). */
    int  internal_frag;  /**< Wasted space inside the block (block_size - req_size). */
    bool did_split;      /**< True if a larger dynamic hole was split during allocation. */
    int  orig_hole_size; /**< Size (KB) of the chosen hole prior to splitting. */
    int  rem_hole_size;  /**< Size (KB) of the remainder hole created by splitting (0 if none). */
} AllocInfo;

/**
 * @brief Diagnostic details populated upon a successful mm_free() call.
 */
typedef struct {
    int  pid;           /**< Freed process ID. */
    int  released_size; /**< Size (KB) of the block released by the process. */
    bool merged_left;   /**< True if coalesced with an adjacent free hole on the left. */
    bool merged_right;  /**< True if coalesced with an adjacent free hole on the right. */
    int  final_base;    /**< Starting address (KB) of the resulting free block/hole. */
    int  final_size;    /**< Total size (KB) of the resulting free block/hole. */
} FreeInfo;

/**
 * @brief Diagnostic details populated upon a successful mm_compact() call.
 */
typedef struct {
    int moved_blocks; /**< Number of allocated blocks relocated toward address 0. */
    int holes_before; /**< Number of free holes eliminated/consolidated. */
    int free_kb;      /**< Size (KB) of the single trailing contiguous free hole. */
    int free_base;    /**< Starting address (KB) of the consolidated free hole. */
} CompactInfo;

/**
 * @brief Aggregated utilization and fragmentation metrics for a MemoryManager.
 */
typedef struct {
    int used_kb;          /**< Total KB occupied by allocated blocks. */
    int req_kb;           /**< Sum of requested payload KB across active processes. */
    int free_kb;          /**< Total free KB across all holes/free partitions. */
    int internal_frag_kb; /**< Sum of (block.size - block.req) across allocated blocks. */
    int holes;            /**< Count of free blocks/holes. */
    int largest_free_kb;  /**< Size (KB) of the single largest free hole/partition. */
    int ext_frag_pct;     /**< External fragmentation percentage: ((free - largest)*100)/free. */
    int active_procs;     /**< Number of currently allocated processes. */
    int ok_cnt;           /**< Cumulative successful allocations since last reset. */
    int fail_cnt;         /**< Cumulative failed allocations since last reset. */
} MMStats;

#endif /* MM_TYPES_H */
