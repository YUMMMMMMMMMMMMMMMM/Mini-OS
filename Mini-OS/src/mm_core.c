/**
 * @file mm_core.c
 * @brief Core memory allocator engine (zero console I/O).
 *
 * Maintains a sorted, contiguous table of memory blocks covering [0, MEM_TOTAL_KB)
 * across Fixed (Unequal), Fixed (Equal), and Dynamic partitioning modes, with
 * First-Fit, Best-Fit, and Worst-Fit placement algorithms.
 */

#include "mm_core.h"

#include <stddef.h>
#include <string.h>

/* ==========================================================================
 * 1. STATIC PARTITION TABLES & DISPLAY LABELS
 * ========================================================================== */

/** Predefined partition sizes (KB) for Fixed Unequal mode (sum = 1024 KB). */
static const int FIXED_UNEQ_PARTS[] = { 64, 64, 128, 128, 256, 384 };

/** Predefined partition sizes (KB) for Fixed Equal mode (8 * 128 = 1024 KB). */
static const int FIXED_EQ_PARTS[]   = { 128, 128, 128, 128, 128, 128, 128, 128 };

static const char *MODE_NAMES[MODE_COUNT] = {
    "FIXED (unequal)", "FIXED (equal)", "DYNAMIC"
};

static const char *ALGO_NAMES[ALGO_COUNT] = {
    "FIRST-FIT", "BEST-FIT", "WORST-FIT"
};

/* ==========================================================================
 * 2. INTERNAL TABLE HELPERS
 * ========================================================================== */

/**
 * @brief Linear search for the block currently owned by @p pid.
 * @return Block index in mm->table, or -1 if not found.
 */
static int find_by_pid(const MemoryManager *mm, int pid)
{
    for (int i = 0; i < mm->nblk; i++) {
        if (mm->table[i].owner == pid) {
            return i;
        }
    }
    return -1;
}

/**
 * @brief Removes entry @p idx from mm->table while preserving ascending order.
 */
static void remove_entry(MemoryManager *mm, int idx)
{
    if (idx < mm->nblk - 1) {
        memmove(&mm->table[idx], &mm->table[idx + 1],
                (size_t)(mm->nblk - idx - 1) * sizeof(Block));
    }
    mm->nblk--;
}

/* ==========================================================================
 * 3. PUBLIC ENGINE API
 * ========================================================================== */

const char *mm_mode_name(PartitionMode mode)
{
    if (mode >= 0 && mode < MODE_COUNT) {
        return MODE_NAMES[mode];
    }
    return "UNKNOWN";
}

const char *mm_algo_name(FitAlgo algo)
{
    if (algo >= 0 && algo < ALGO_COUNT) {
        return ALGO_NAMES[algo];
    }
    return "UNKNOWN";
}

void mm_reset(MemoryManager *mm)
{
    mm->ok_cnt   = 0;
    mm->fail_cnt = 0;

    /* Dynamic mode begins with one contiguous 1024 KB free hole. */
    if (mm->mode == MODE_DYNAMIC) {
        mm->nblk = 1;
        mm->table[0] = (Block){ 0, MEM_TOTAL_KB, 0, 0 };
        return;
    }

    /* Fixed modes pre-populate static partitions at contiguous base offsets. */
    const int *parts = (mm->mode == MODE_FIXED_EQ) ? FIXED_EQ_PARTS : FIXED_UNEQ_PARTS;
    mm->nblk = (mm->mode == MODE_FIXED_EQ) ? 8 : 6;

    int base = 0;
    for (int i = 0; i < mm->nblk; i++) {
        mm->table[i] = (Block){ base, parts[i], 0, 0 };
        base += parts[i];
    }
}

void mm_init(MemoryManager *mm, PartitionMode mode, FitAlgo algo)
{
    mm->mode = mode;
    mm->algo = algo;
    mm_reset(mm);
}

void mm_set_mode(MemoryManager *mm, PartitionMode mode)
{
    mm->mode = mode;
    mm_reset(mm);
}

void mm_set_algo(MemoryManager *mm, FitAlgo algo)
{
    mm->algo = algo; /* Preserves active allocations */
}

MMStats mm_get_stats(const MemoryManager *mm)
{
    MMStats s;
    memset(&s, 0, sizeof s);

    for (int i = 0; i < mm->nblk; i++) {
        const Block *b = &mm->table[i];
        if (b->owner == 0) {
            s.free_kb += b->size;
            s.holes++;
            if (b->size > s.largest_free_kb) {
                s.largest_free_kb = b->size;
            }
        } else {
            s.used_kb          += b->size;
            s.req_kb           += b->req;
            s.internal_frag_kb += (b->size - b->req);
            s.active_procs++;
        }
    }

    /*
     * External fragmentation ratio: fraction of total free memory that is
     * unusable for a single contiguous request of size largest_free_kb + 1,
     * i.e. 100% when free memory is split into equal non-contiguous holes,
     * and 0% when all free memory resides in a single contiguous hole.
     */
    if (s.free_kb > 0) {
        s.ext_frag_pct = ((s.free_kb - s.largest_free_kb) * 100) / s.free_kb;
    }
    s.ok_cnt   = mm->ok_cnt;
    s.fail_cnt = mm->fail_cnt;
    return s;
}

MMStatus mm_alloc(MemoryManager *mm, int pid, int req, AllocInfo *out)
{
    if (pid < MIN_PID || pid > MAX_PID) return MM_ERR_INVALID_PID;
    if (req < 1 || req > MEM_TOTAL_KB)  return MM_ERR_INVALID_SIZE;
    if (find_by_pid(mm, pid) >= 0)      return MM_ERR_DUP_PID;

    int best = -1;
    int total_free = 0;
    int max_part_size = 0;

    for (int i = 0; i < mm->nblk; i++) {
        const Block *b = &mm->table[i];
        if (b->size > max_part_size) max_part_size = b->size;
        if (b->owner != 0) continue;

        total_free += b->size;
        if (b->size < req) continue;

        if (best < 0) {
            best = i;
            /*
             * Early break is safe here: total_free and max_part_size are only
             * inspected on failure (when best < 0, meaning no break occurred).
             */
            if (mm->algo == ALGO_FIRST) break;
        } else if (mm->algo == ALGO_BEST) {
            if (b->size < mm->table[best].size) best = i;
        } else if (mm->algo == ALGO_WORST) {
            if (b->size > mm->table[best].size) best = i;
        }
    }

    if (best < 0) {
        mm->fail_cnt++;
        if (mm->mode != MODE_DYNAMIC && req > max_part_size) {
            return MM_ERR_NO_MEM_PART_LIMIT;
        }
        if (mm->mode == MODE_DYNAMIC && total_free >= req) {
            return MM_ERR_NO_MEM_EXT_FRAG;
        }
        return MM_ERR_NO_MEM_TOTAL;
    }

    Block *b = &mm->table[best];
    bool did_split = false;
    int orig_size = b->size;

    /*
     * Dynamic exact splitting: carve off the requested payload from the low
     * end of the chosen hole and insert the unused remainder immediately after
     * it to preserve the sorted base-address table invariant.
     */
    if (mm->mode == MODE_DYNAMIC && b->size > req) {
        if (mm->nblk >= MAX_BLOCKS) {
            mm->fail_cnt++;
            return MM_ERR_TABLE_FULL;
        }
        memmove(&mm->table[best + 2], &mm->table[best + 1],
                (size_t)(mm->nblk - best - 1) * sizeof(Block));
        mm->table[best + 1] = (Block){ b->base + req, b->size - req, 0, 0 };
        b->size = req;
        mm->nblk++;
        did_split = true;
    }

    b->req   = req;
    b->owner = pid;
    mm->ok_cnt++;

    if (out) {
        out->pid            = pid;
        out->base           = b->base;
        out->block_size     = b->size;
        out->req_size       = req;
        out->internal_frag  = b->size - req;
        out->did_split      = did_split;
        out->orig_hole_size = orig_size;
        out->rem_hole_size  = did_split ? (orig_size - req) : 0;
    }
    return MM_OK;
}

MMStatus mm_free(MemoryManager *mm, int pid, FreeInfo *out)
{
    if (pid < MIN_PID || pid > MAX_PID) return MM_ERR_INVALID_PID;

    int i = find_by_pid(mm, pid);
    if (i < 0) return MM_ERR_NOT_FOUND;

    int released = mm->table[i].size;
    mm->table[i].req   = 0;
    mm->table[i].owner = 0;

    bool merged_right = false;
    bool merged_left  = false;

    /*
     * Bidirectional coalescing (dynamic mode only):
     * Merge with the right neighbor first so index `i` remains valid, then
     * merge with the left neighbor and decrement `i` so `table[i]` continues
     * to reference the resulting combined hole for FreeInfo reporting.
     */
    if (mm->mode == MODE_DYNAMIC) {
        if (i + 1 < mm->nblk && mm->table[i + 1].owner == 0) {
            mm->table[i].size += mm->table[i + 1].size;
            remove_entry(mm, i + 1);
            merged_right = true;
        }
        if (i > 0 && mm->table[i - 1].owner == 0) {
            mm->table[i - 1].size += mm->table[i].size;
            remove_entry(mm, i);
            i--;
            merged_left = true;
        }
    }

    if (out) {
        out->pid           = pid;
        out->released_size = released;
        out->merged_left   = merged_left;
        out->merged_right  = merged_right;
        out->final_base    = mm->table[i].base;
        out->final_size    = mm->table[i].size;
    }
    return MM_OK;
}

MMStatus mm_compact(MemoryManager *mm, CompactInfo *out)
{
    if (mm->mode != MODE_DYNAMIC) return MM_ERR_NOT_DYNAMIC;

    Block next[MAX_BLOCKS];
    int n_next = 0;
    int cur_base = 0;
    int moved = 0;
    int holes_before = 0;

    /* Slide every allocated block contiguously toward physical address 0. */
    for (int i = 0; i < mm->nblk; i++) {
        const Block *b = &mm->table[i];
        if (b->owner == 0) {
            holes_before++;
            continue;
        }
        Block nb = *b;
        if (nb.base != cur_base) moved++;
        nb.base = cur_base;
        cur_base += nb.size;
        next[n_next++] = nb;
    }

    /* Consolidate all remaining free RAM into one trailing hole. */
    int free_kb = MEM_TOTAL_KB - cur_base;
    if (free_kb > 0) {
        next[n_next++] = (Block){ cur_base, free_kb, 0, 0 };
    }

    memcpy(mm->table, next, (size_t)n_next * sizeof(Block));
    mm->nblk = n_next;

    if (out) {
        out->moved_blocks = moved;
        out->holes_before = holes_before;
        out->free_kb      = free_kb;
        out->free_base    = cur_base;
    }
    return MM_OK;
}
