/* ==========================================================================
 * mm_module.c  -  Mini-OS Memory Management Module
 * CpE 3106 - Operating Systems, Group 2
 *
 * Simulated Physical RAM : 1024 KB (tracked via sorted block table)
 * Partitioning Modes     : Fixed (Unequal), Fixed (Equal), Dynamic
 * Placement Algorithms   : First-Fit, Best-Fit, Worst-Fit
 * Dynamic Features       : Exact block splitting, bidirectional coalescing,
 *                          and full memory compaction (defragmentation)
 *
 * Build: gcc -std=c11 -Wall -Wextra -Wpedantic -O2 -o mm_module mm_module.c
 * ========================================================================== */

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ==========================================================================
 * 1. CONSTANTS & DATA TYPES
 * ========================================================================== */
#define MEM_TOTAL_KB    1024
#define MAX_BLOCKS      128
#define MIN_PID         1
#define MAX_PID         999
#define OVERVIEW_WIDTH  64      /* 64 chars * 16 KB/char = 1024 KB */
#define BAR_UNIT_KB     32      /* Per-block bar scale: 1 char = 32 KB */

typedef enum {
    MODE_FIXED_UNEQ = 0,
    MODE_FIXED_EQ   = 1,
    MODE_DYNAMIC    = 2,
    MODE_COUNT      = 3
} PartitionMode;

typedef enum {
    ALGO_FIRST = 0,
    ALGO_BEST  = 1,
    ALGO_WORST = 2,
    ALGO_COUNT = 3
} FitAlgo;

typedef enum {
    MM_OK = 0,
    MM_ERR_INVALID_PID,
    MM_ERR_INVALID_SIZE,
    MM_ERR_DUP_PID,
    MM_ERR_NOT_FOUND,
    MM_ERR_NO_MEM_TOTAL,
    MM_ERR_NO_MEM_EXT_FRAG,
    MM_ERR_NO_MEM_PART_LIMIT,
    MM_ERR_TABLE_FULL,
    MM_ERR_NOT_DYNAMIC
} MMStatus;

typedef struct {
    int base;
    int size;
    int req;
    int owner;                  /* 0 = FREE, >0 = Process ID */
} Block;

typedef struct {
    PartitionMode mode;
    FitAlgo       algo;
    Block         table[MAX_BLOCKS];
    int           nblk;
    int           ok_cnt;
    int           fail_cnt;
} MemoryManager;

typedef struct {
    int  pid;
    int  base;
    int  block_size;
    int  req_size;
    int  internal_frag;
    bool did_split;
    int  orig_hole_size;
    int  rem_hole_size;
} AllocInfo;

typedef struct {
    int  pid;
    int  released_size;
    bool merged_left;
    bool merged_right;
    int  final_base;
    int  final_size;
} FreeInfo;

typedef struct {
    int moved_blocks;
    int holes_before;
    int free_kb;
    int free_base;
} CompactInfo;

typedef struct {
    int used_kb;
    int req_kb;
    int free_kb;
    int internal_frag_kb;
    int holes;
    int largest_free_kb;
    int ext_frag_pct;
    int active_procs;
    int ok_cnt;
    int fail_cnt;
} MMStats;

static const int FIXED_UNEQ_PARTS[] = { 64, 64, 128, 128, 256, 384 };
static const int FIXED_EQ_PARTS[]   = { 128, 128, 128, 128, 128, 128, 128, 128 };

static const char *MODE_NAMES[MODE_COUNT] = {
    "FIXED (unequal)", "FIXED (equal)", "DYNAMIC"
};

static const char *ALGO_NAMES[ALGO_COUNT] = {
    "FIRST-FIT", "BEST-FIT", "WORST-FIT"
};

static bool g_auto_cls = true;

/* ==========================================================================
 * 2. CORE ALLOCATOR ENGINE (ZERO CONSOLE I/O)
 * ========================================================================== */
static int find_by_pid(const MemoryManager *mm, int pid)
{
    for (int i = 0; i < mm->nblk; i++) {
        if (mm->table[i].owner == pid) return i;
    }
    return -1;
}

static void remove_entry(MemoryManager *mm, int idx)
{
    if (idx < mm->nblk - 1) {
        memmove(&mm->table[idx], &mm->table[idx + 1],
                (size_t)(mm->nblk - idx - 1) * sizeof(Block));
    }
    mm->nblk--;
}

static void mm_reset(MemoryManager *mm)
{
    mm->ok_cnt   = 0;
    mm->fail_cnt = 0;

    if (mm->mode == MODE_DYNAMIC) {
        mm->nblk = 1;
        mm->table[0] = (Block){ 0, MEM_TOTAL_KB, 0, 0 };
        return;
    }

    const int *parts = (mm->mode == MODE_FIXED_EQ) ? FIXED_EQ_PARTS : FIXED_UNEQ_PARTS;
    mm->nblk = (mm->mode == MODE_FIXED_EQ) ? 8 : 6;

    int base = 0;
    for (int i = 0; i < mm->nblk; i++) {
        mm->table[i] = (Block){ base, parts[i], 0, 0 };
        base += parts[i];
    }
}

static void mm_init(MemoryManager *mm, PartitionMode mode, FitAlgo algo)
{
    mm->mode = mode;
    mm->algo = algo;
    mm_reset(mm);
}

static void mm_set_mode(MemoryManager *mm, PartitionMode mode)
{
    mm->mode = mode;
    mm_reset(mm);
}

static void mm_set_algo(MemoryManager *mm, FitAlgo algo)
{
    mm->algo = algo; /* Preserves active allocations */
}

static MMStats mm_get_stats(const MemoryManager *mm)
{
    MMStats s;
    memset(&s, 0, sizeof s);

    for (int i = 0; i < mm->nblk; i++) {
        const Block *b = &mm->table[i];
        if (b->owner == 0) {
            s.free_kb += b->size;
            s.holes++;
            if (b->size > s.largest_free_kb) s.largest_free_kb = b->size;
        } else {
            s.used_kb          += b->size;
            s.req_kb           += b->req;
            s.internal_frag_kb += (b->size - b->req);
            s.active_procs++;
        }
    }

    if (s.free_kb > 0) {
        s.ext_frag_pct = ((s.free_kb - s.largest_free_kb) * 100) / s.free_kb;
    }
    s.ok_cnt   = mm->ok_cnt;
    s.fail_cnt = mm->fail_cnt;
    return s;
}

static MMStatus mm_alloc(MemoryManager *mm, int pid, int req, AllocInfo *out)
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

static MMStatus mm_free(MemoryManager *mm, int pid, FreeInfo *out)
{
    if (pid < MIN_PID || pid > MAX_PID) return MM_ERR_INVALID_PID;

    int i = find_by_pid(mm, pid);
    if (i < 0) return MM_ERR_NOT_FOUND;

    int released = mm->table[i].size;
    mm->table[i].req   = 0;
    mm->table[i].owner = 0;

    bool merged_right = false;
    bool merged_left  = false;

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

static MMStatus mm_compact(MemoryManager *mm, CompactInfo *out)
{
    if (mm->mode != MODE_DYNAMIC) return MM_ERR_NOT_DYNAMIC;

    Block next[MAX_BLOCKS];
    int n_next = 0;
    int cur_base = 0;
    int moved = 0;
    int holes_before = 0;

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

/* ==========================================================================
 * 3. CONSOLE & VISUALIZATION HELPERS
 * ========================================================================== */
static void clear_screen(void)
{
    if (!g_auto_cls) return;
#ifdef _WIN32
    if (getenv("TERM") != NULL) {
        fputs("\033[2J\033[H", stdout);
    } else {
        (void)system("cls");
    }
#else
    fputs("\033[2J\033[H", stdout);
#endif
    fflush(stdout);
}

static void pause_enter(void)
{
    char buf[64];
    printf("\n[Press Enter to continue...]");
    fflush(stdout);
    if (!fgets(buf, sizeof buf, stdin)) exit(0);
}

static bool str_eq_ci(const char *a, const char *b)
{
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static bool parse_int(const char *s, int *out)
{
    if (!s || !*s) return false;
    char *end = NULL;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0' || v < INT_MIN || v > INT_MAX) {
        return false;
    }
    *out = (int)v;
    return true;
}

static int tokenize(char *line, char *tokens[], int max_tok)
{
    int n = 0;
    char *p = line;
    while (*p && n < max_tok) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        tokens[n++] = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        if (*p) *p++ = '\0';
    }
    return n;
}

static void mm_print_overview_bar(const MemoryManager *mm)
{
    char strip[OVERVIEW_WIDTH + 1];
    memset(strip, '.', OVERVIEW_WIDTH);
    strip[OVERVIEW_WIDTH] = '\0';

    const int kb_per_cell = MEM_TOTAL_KB / OVERVIEW_WIDTH; /* 16 KB */

    for (int i = 0; i < mm->nblk; i++) {
        const Block *b = &mm->table[i];
        int start = b->base / kb_per_cell;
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

static void mm_print_map(const MemoryManager *mm)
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

static void mm_print_stats(const MemoryManager *mm)
{
    MMStats s = mm_get_stats(mm);
    printf("\n=== Memory Statistics (%s / %s) ===\n",
           MODE_NAMES[mm->mode], ALGO_NAMES[mm->algo]);
    printf("  Total RAM        : %4d KB\n", MEM_TOTAL_KB);
    printf("  Used / Free      : %4d KB / %4d KB\n", s.used_kb, s.free_kb);
    printf("  Active Processes : %4d\n", s.active_procs);
    printf("  Internal Frag    : %4d KB\n", s.internal_frag_kb);
    printf("  Free Holes       : %4d\n", s.holes);
    printf("  Largest Free     : %4d KB\n", s.largest_free_kb);
    printf("  External Frag    : %4d %%\n", s.ext_frag_pct);
    printf("  Alloc OK / FAIL  : %4d / %d\n", s.ok_cnt, s.fail_cnt);
    printf("  Summary          : %s/%s %d/%d KB %dh %d%% %df\n",
           MODE_NAMES[mm->mode], ALGO_NAMES[mm->algo],
           s.used_kb, MEM_TOTAL_KB, s.holes, s.ext_frag_pct, s.fail_cnt);
}

static void print_status_error(MMStatus st, int pid, int req)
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

/* ==========================================================================
 * 4. NON-DESTRUCTIVE GUIDED DEMOS
 * ========================================================================== */
static void demo_placement_showdown(void)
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
               ALGO_NAMES[a],
               (s6 == MM_OK) ? "OK" : "FAIL",
               (s7 == MM_OK) ? "OK" : "EXT_FRAG",
               st.holes, st.ext_frag_pct, recovery);
    }
    pause_enter();
}

static void demo_partitioning_schemes(void)
{
    clear_screen();
    printf("========================================================================\n");
    printf("  DEMO 2/3 :: Partitioning Schemes Comparison (First-Fit)\n");
    printf("========================================================================\n");
    printf("Workload: P1=45 KB, P2=110 KB, P3=210 KB, P4=300 KB, P5=60 KB.\n\n");

    printf("%-16s  %-8s  %-10s  %-10s  %-8s\n",
           "Mode", "OK/FAIL", "Used KB", "IntFrag", "Free KB");
    printf("----------------  --------  ----------  ----------  --------\n");

    const int reqs[] = { 45, 110, 210, 300, 60 };
    for (int m = 0; m < MODE_COUNT; m++) {
        MemoryManager sim;
        mm_init(&sim, (PartitionMode)m, ALGO_FIRST);
        for (int i = 0; i < 5; i++) {
            mm_alloc(&sim, i + 1, reqs[i], NULL);
        }
        MMStats st = mm_get_stats(&sim);
        printf("%-16s  %d / %-4d  %4d KB     %4d KB     %4d KB\n",
               MODE_NAMES[m], st.ok_cnt, st.fail_cnt,
               st.used_kb, st.internal_frag_kb, st.free_kb);
    }
    pause_enter();
}

static void demo_coalescing_compaction(void)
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

    FreeInfo fi;
    mm_free(&sim, 3, &fi);
    printf("\nStep 2: Freed P3 -> 3-way bridge coalescing (left + right) into [%d..%d] (%d KB).\n",
           fi.final_base, fi.final_base + fi.final_size - 1, fi.final_size);
    mm_print_overview_bar(&sim);

    CompactInfo ci;
    mm_compact(&sim, &ci);
    printf("\nStep 3: Compacted RAM -> moved %d block(s), merged %d holes into 1 contiguous %d KB hole.\n",
           ci.moved_blocks, ci.holes_before, ci.free_kb);
    mm_print_overview_bar(&sim);

    pause_enter();
}

/* ==========================================================================
 * 5. INTERACTIVE SHELL & COMMAND HANDLERS
 * ========================================================================== */
static void print_dashboard_footer(const MemoryManager *mm)
{
    MMStats s = mm_get_stats(mm);
    printf("\n========================================================================\n");
    printf("  Mini-OS :: Memory Management Module (MM)             Pool: %d KB\n", MEM_TOTAL_KB);
    printf("  Mode: %-15s   Algo: %-9s   Used: %4d/%d KB (%d free)\n",
           MODE_NAMES[mm->mode], ALGO_NAMES[mm->algo], s.used_kb, MEM_TOTAL_KB, s.holes);
    printf("------------------------------------------------------------------------\n");
    printf("  1) mode      2) algo      3) alloc     4) free      5) compact\n");
    printf("  6) map       7) stats     8) demo      9) reset     ?) help    0) exit\n");
    printf("========================================================================\n");
}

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
    printf("  [OK] Mode set to %s. Memory pool reset.\n", MODE_NAMES[mm->mode]);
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
    printf("  [OK] Algorithm set to %s (active allocations preserved).\n", ALGO_NAMES[mm->algo]);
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
        print_status_error(st, pid, req);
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
        print_status_error(st, pid, 0);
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
        print_status_error(st, 0, 0);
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
 * 6. MAIN LOOP
 * ========================================================================== */
int main(int argc, char *argv[])
{
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--no-cls") == 0) g_auto_cls = false;
    }

    MemoryManager mm;
    mm_init(&mm, MODE_DYNAMIC, ALGO_FIRST);

    clear_screen();
    printf("  [READY] Mini-OS Memory Management Module initialized (%d KB).\n", MEM_TOTAL_KB);
    mm_print_overview_bar(&mm);

    char line[256];
    char *tokens[8];

    for (;;) {
        print_dashboard_footer(&mm);
        printf("mm> ");
        fflush(stdout);

        if (!fgets(line, sizeof line, stdin)) {
            putchar('\n');
            return 0;
        }

        int ntok = tokenize(line, tokens, 8);
        if (ntok == 0) {
            clear_screen();
            mm_print_overview_bar(&mm);
            continue;
        }

        char **cargv = tokens;
        int    cargc = ntok;
        if (cargc > 1 && str_eq_ci(cargv[0], "mm")) {
            cargv++;
            cargc--;
        }

        const char *cmd = cargv[0];

        if (str_eq_ci(cmd, "1") || str_eq_ci(cmd, "mode")) {
            cmd_mode(&mm, cargc, cargv);
        } else if (str_eq_ci(cmd, "2") || str_eq_ci(cmd, "algo")) {
            cmd_algo(&mm, cargc, cargv);
        } else if (str_eq_ci(cmd, "3") || str_eq_ci(cmd, "alloc")) {
            cmd_alloc(&mm, cargc, cargv);
        } else if (str_eq_ci(cmd, "4") || str_eq_ci(cmd, "free")) {
            cmd_free(&mm, cargc, cargv);
        } else if (str_eq_ci(cmd, "5") || str_eq_ci(cmd, "compact")) {
            cmd_compact(&mm);
        } else if (str_eq_ci(cmd, "6") || str_eq_ci(cmd, "map")) {
            clear_screen();
            mm_print_map(&mm);
        } else if (str_eq_ci(cmd, "7") || str_eq_ci(cmd, "stats")) {
            clear_screen();
            mm_print_stats(&mm);
        } else if (str_eq_ci(cmd, "8") || str_eq_ci(cmd, "demo")) {
            cmd_demo(&mm, cargc, cargv);
        } else if (str_eq_ci(cmd, "9") || str_eq_ci(cmd, "reset")) {
            clear_screen();
            mm_reset(&mm);
            printf("  [OK] Memory pool and statistics reset.\n");
            mm_print_overview_bar(&mm);
        } else if (str_eq_ci(cmd, "cls") || str_eq_ci(cmd, "clear")) {
            clear_screen();
            mm_print_overview_bar(&mm);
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
            mm_print_overview_bar(&mm);
        }
    }
}
