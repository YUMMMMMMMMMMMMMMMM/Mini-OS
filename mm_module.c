/* ==========================================================================
 * mm_module.c  -  Mini-OS Memory Management Module (IPC / microkernel edition)
 * CpE 3106 - Operating Systems, Group 2
 *
 * Simulated Physical RAM : 1024 KB (tracked via sorted block table)
 * Partitioning Modes     : Fixed (Unequal), Fixed (Equal), Dynamic
 * Placement Algorithms   : First-Fit, Best-Fit, Worst-Fit
 * Dynamic Features       : Exact block splitting, bidirectional coalescing,
 *                          and full memory compaction (defragmentation)
 *
 * ARCHITECTURE (what changed from the standalone version)
 *   - The allocator engine (section 2) is unchanged and does ZERO console I/O.
 *   - The module no longer reads the keyboard or prints directly. It runs as
 *     its own cooperative task (mm_task_entry) and talks to the shell/kernel
 *     ONLY through IPC messages (section 3 defines the message format).
 *   - Every alloc / free / split / coalesce / compact / failure is logged to
 *     the shared kernel trace via trace_log().
 *   - MSG_MM_TOPLINE returns one summary line for the kernel's `top` command.
 *
 * TWO BUILD MODES
 *   Standalone (default): this file includes a tiny stand-in kernel (mailboxes,
 *     tick counter, trace buffer) and a stand-in shell so you can test now.
 *       gcc -std=c11 -Wall -Wextra -Wpedantic -O2 -o mm_module mm_module.c
 *   Integrated: compile with -DMM_INTEGRATED. The stand-ins are removed and the
 *     real kernel must provide: ipc_send, ipc_recv, kernel_get_tick, trace_log
 *     (prototypes in section 3). Register mm_task_entry as the entry point of
 *     the "mm" module so `run mm` launches it as a separate task.
 * ========================================================================== */

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__GNUC__)
#define MM_PRINTF(a, b) __attribute__((format(printf, a, b)))
#else
#define MM_PRINTF(a, b)
#endif

/* ==========================================================================
 * 1. CONSTANTS & DATA TYPES
 * ========================================================================== */
#define MEM_TOTAL_KB    1024
#define MAX_BLOCKS      128
#define MIN_PID         1
#define MAX_PID         999     /* must match the kernel's PID range */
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
    MM_ERR_NOT_DYNAMIC,
    MM_ERR_NO_FREE_PART,        /* fixed mode: a big-enough partition exists but is busy */
    MM_ERR_BAD_ARG,             /* bad IPC request / argument */
    MM_STATUS_COUNT
} MMStatus;

static const char *STATUS_NAMES[MM_STATUS_COUNT] = {
    "ok", "invalid-pid", "invalid-size", "duplicate-pid", "not-found",
    "out-of-memory", "external-fragmentation", "partition-limit",
    "table-full", "not-dynamic", "no-free-partition", "bad-argument"
};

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
        if (mm->mode != MODE_DYNAMIC) {
            return (req > max_part_size) ? MM_ERR_NO_MEM_PART_LIMIT
                                         : MM_ERR_NO_FREE_PART;
        }
        return (total_free >= req) ? MM_ERR_NO_MEM_EXT_FRAG : MM_ERR_NO_MEM_TOTAL;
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
 * 3. IPC MESSAGE FORMAT & KERNEL INTERFACE
 *
 * AGREE ON THIS WITH THE KERNEL SUB-TEAM. Every message is one fixed-size
 * IpcMsg. Requests go to TASK_MM; replies go back to the requester (src).
 *
 *   Request  : type = MSG_MM_*, arg[] holds parameters (see table below)
 *   Reply    : zero or more MSG_MM_REPLY_LINE (text = one line to print),
 *              then exactly one MSG_MM_REPLY_DONE (status = MMStatus).
 *
 *   MSG_MM_ALLOC    arg0 = pid, arg1 = size_kb
 *   MSG_MM_FREE     arg0 = pid
 *   MSG_MM_COMPACT  (none)
 *   MSG_MM_MAP      (none)       -> RAM strip + block table
 *   MSG_MM_STATS    (none)       -> fragmentation statistics
 *   MSG_MM_SETMODE  arg0 = PartitionMode (0 uneq, 1 eq, 2 dyn)
 *   MSG_MM_SETALGO  arg0 = FitAlgo       (0 first, 1 best, 2 worst)
 *   MSG_MM_RESET    (none)
 *   MSG_MM_DEMO     arg0 = 1 | 2 | 3 | 0 (0 = all)
 *   MSG_MM_TOPLINE  (none)       -> one line for the kernel's `top`
 * ========================================================================== */
#define TASK_SHELL      1
#define TASK_MM         2
#define MAX_TASKS       4
#define IPC_TEXT_LEN    160

typedef enum {
    MSG_NONE = 0,
    MSG_MM_ALLOC,
    MSG_MM_FREE,
    MSG_MM_COMPACT,
    MSG_MM_MAP,
    MSG_MM_STATS,
    MSG_MM_SETMODE,
    MSG_MM_SETALGO,
    MSG_MM_RESET,
    MSG_MM_DEMO,
    MSG_MM_TOPLINE,
    MSG_MM_REPLY_LINE,
    MSG_MM_REPLY_DONE
} MsgType;

typedef struct {
    int  type;                  /* MsgType */
    int  src;                   /* sender task id */
    int  dst;                   /* receiver task id */
    int  tick;                  /* kernel tick when sent */
    int  status;                /* MMStatus (valid in MSG_MM_REPLY_DONE) */
    int  arg[3];                /* request parameters */
    char text[IPC_TEXT_LEN];    /* reply line (MSG_MM_REPLY_LINE) */
} IpcMsg;

/* Provided by the kernel (or by the stand-ins in section 7). */
bool ipc_send(const IpcMsg *msg);                 /* enqueue into msg->dst mailbox */
bool ipc_recv(int task_id, IpcMsg *out);          /* dequeue from task's mailbox   */
int  kernel_get_tick(void);                       /* current timer tick count      */
void trace_log(const char *fmt, ...) MM_PRINTF(1, 2); /* shared trace buffer       */

/* ==========================================================================
 * 4. MODULE-SIDE OUTPUT (every line becomes an IPC reply message)
 * ========================================================================== */
static int g_reply_to = TASK_SHELL;

static void mm_emit(const char *fmt, ...) MM_PRINTF(1, 2);
static void mm_emit(const char *fmt, ...)
{
    IpcMsg m;
    memset(&m, 0, sizeof m);
    m.type = MSG_MM_REPLY_LINE;
    m.src  = TASK_MM;
    m.dst  = g_reply_to;
    m.tick = kernel_get_tick();

    va_list ap;
    va_start(ap, fmt);
    vsnprintf(m.text, sizeof m.text, fmt, ap);
    va_end(ap);

    (void)ipc_send(&m);
}

static void mm_emit_overview_bar(const MemoryManager *mm)
{
    char strip[OVERVIEW_WIDTH + 1];
    const int kb_per_cell = MEM_TOTAL_KB / OVERVIEW_WIDTH; /* 16 KB */

    /* Each cell shows the state of the block covering the cell's midpoint,
     * so blocks that are not 16 KB-aligned no longer steal cells from
     * their neighbours. */
    for (int c = 0; c < OVERVIEW_WIDTH; c++) {
        int  mid = c * kb_per_cell + kb_per_cell / 2;
        char ch  = '.';
        for (int i = 0; i < mm->nblk; i++) {
            const Block *b = &mm->table[i];
            if (mid >= b->base && mid < b->base + b->size) {
                if (b->owner != 0) ch = (mid < b->base + b->req) ? '#' : '~';
                break;
            }
        }
        strip[c] = ch;
    }
    strip[OVERVIEW_WIDTH] = '\0';

    mm_emit("%s", "");
    mm_emit("RAM Strip (1 char = %d KB, approximate):", kb_per_cell);
    mm_emit("0 KB [%s] %d KB", strip, MEM_TOTAL_KB);
    mm_emit("     Legend: '#' = Active payload   '~' = Internal frag   '.' = Free");
}

static void mm_emit_map(const MemoryManager *mm)
{
    mm_emit_overview_bar(mm);
    mm_emit("%s", "");
    mm_emit("Idx  Address (KB)    Size     Req    IntFrag  State / Owner   Bar (1 char = %d KB)",
            BAR_UNIT_KB);
    mm_emit("---  ------------  -------  -------  -------  --------------  ------------------------");

    for (int i = 0; i < mm->nblk; i++) {
        const Block *b = &mm->table[i];
        int cells = (b->size + BAR_UNIT_KB - 1) / BAR_UNIT_KB;
        if (cells < 1) cells = 1;
        if (cells > 32) cells = 32;

        char bar[40];
        int  n = 0;

        if (b->owner == 0) {
            const char *tag = (mm->mode == MODE_DYNAMIC) ? "FREE (hole)" : "FREE (part)";
            for (int k = 0; k < cells; k++) bar[n++] = '.';
            bar[n] = '\0';
            mm_emit("%3d  %4d - %4d   %4d KB     -        -     %-14s  [%s]",
                    i, b->base, b->base + b->size - 1, b->size, tag, bar);
        } else {
            int ifrag = b->size - b->req;
            int req_cells = (b->req + BAR_UNIT_KB - 1) / BAR_UNIT_KB;
            if (req_cells > cells) req_cells = cells;
            if (ifrag > 0 && req_cells == cells && cells > 1) req_cells--;

            char owner_buf[16];
            snprintf(owner_buf, sizeof owner_buf, "P%d", b->owner);

            for (int k = 0; k < req_cells; k++) bar[n++] = '#';
            for (int k = req_cells; k < cells; k++) bar[n++] = '~';
            bar[n] = '\0';
            mm_emit("%3d  %4d - %4d   %4d KB  %4d KB  %4d KB  %-14s  [%s]",
                    i, b->base, b->base + b->size - 1, b->size, b->req, ifrag,
                    owner_buf, bar);
        }
    }
}

static void mm_emit_stats(const MemoryManager *mm)
{
    MMStats s = mm_get_stats(mm);
    mm_emit("%s", "");
    mm_emit("=== Memory Statistics (%s / %s) ===", MODE_NAMES[mm->mode], ALGO_NAMES[mm->algo]);
    mm_emit("  Total RAM        : %4d KB", MEM_TOTAL_KB);
    mm_emit("  Used / Free      : %4d KB / %4d KB", s.used_kb, s.free_kb);
    mm_emit("  Active Processes : %4d", s.active_procs);
    mm_emit("  Internal Frag    : %4d KB", s.internal_frag_kb);
    mm_emit("  Free Holes       : %4d", s.holes);
    mm_emit("  Largest Free     : %4d KB", s.largest_free_kb);
    mm_emit("  External Frag    : %4d %%", s.ext_frag_pct);
    mm_emit("  Alloc OK / FAIL  : %4d / %d", s.ok_cnt, s.fail_cnt);
}

/* One-line summary for the kernel's `top` (the module's own metrics line). */
static void mm_stats_line(const MemoryManager *mm, char *buf, size_t n)
{
    MMStats s = mm_get_stats(mm);
    snprintf(buf, n, "MM  %s/%s  used %d/%d KB  holes %d  ext-frag %d%%  int-frag %d KB  fails %d",
             MODE_NAMES[mm->mode], ALGO_NAMES[mm->algo], s.used_kb, MEM_TOTAL_KB,
             s.holes, s.ext_frag_pct, s.internal_frag_kb, s.fail_cnt);
}

static void mm_status_message(MMStatus st, int pid, int req, char *buf, size_t n)
{
    switch (st) {
    case MM_ERR_INVALID_PID:
        snprintf(buf, n, "  [ERR] Invalid PID (must be %d..%d).", MIN_PID, MAX_PID);
        break;
    case MM_ERR_INVALID_SIZE:
        snprintf(buf, n, "  [ERR] Invalid size (must be 1..%d KB).", MEM_TOTAL_KB);
        break;
    case MM_ERR_DUP_PID:
        snprintf(buf, n, "  [ERR] Process P%d already holds memory.", pid);
        break;
    case MM_ERR_NOT_FOUND:
        snprintf(buf, n, "  [ERR] Process P%d not found.", pid);
        break;
    case MM_ERR_NO_MEM_EXT_FRAG:
        snprintf(buf, n, "  [ERR] External fragmentation: enough total free RAM for %d KB, "
                         "but no single hole fits. Run 'compact'.", req);
        break;
    case MM_ERR_NO_MEM_PART_LIMIT:
        snprintf(buf, n, "  [ERR] Partition limit: %d KB exceeds the largest fixed partition.", req);
        break;
    case MM_ERR_NO_FREE_PART:
        snprintf(buf, n, "  [ERR] No free partition large enough for %d KB (all fitting partitions are busy).", req);
        break;
    case MM_ERR_NO_MEM_TOTAL:
        snprintf(buf, n, "  [ERR] Out of memory: insufficient free RAM for %d KB.", req);
        break;
    case MM_ERR_TABLE_FULL:
        snprintf(buf, n, "  [ERR] Block table full (%d entries max); cannot split hole.", MAX_BLOCKS);
        break;
    case MM_ERR_NOT_DYNAMIC:
        snprintf(buf, n, "  [ERR] Compaction is only available in DYNAMIC mode.");
        break;
    case MM_ERR_BAD_ARG:
        snprintf(buf, n, "  [ERR] Bad request or argument.");
        break;
    default:
        snprintf(buf, n, "  [ERR] Unknown error.");
        break;
    }
}

/* ==========================================================================
 * 5. NON-DESTRUCTIVE GUIDED DEMOS (output goes out as IPC reply lines)
 * ========================================================================== */
static void demo_placement_showdown(void)
{
    mm_emit("========================================================================");
    mm_emit("  DEMO 1/3 :: Placement Algorithm Showdown (Dynamic Partitioning)");
    mm_emit("========================================================================");
    mm_emit("Workload: Fill 1024 KB (P1=200, P2=150, P3=250, P4=100, P5=324),");
    mm_emit("          free P2 (150 KB) and P4 (100 KB), then alloc P6=90, P7=140.");
    mm_emit("%s", "");
    mm_emit("%-12s  %-8s  %-8s  %-8s  %-10s  %s",
            "Algorithm", "P6(90)", "P7(140)", "Holes", "ExtFrag", "After Compact");
    mm_emit("------------  --------  --------  --------  ----------  ----------------");

    for (int a = 0; a < ALGO_COUNT; a++) {
        MemoryManager sim;
        mm_init(&sim, MODE_DYNAMIC, (FitAlgo)a);

        (void)mm_alloc(&sim, 1, 200, NULL);
        (void)mm_alloc(&sim, 2, 150, NULL);
        (void)mm_alloc(&sim, 3, 250, NULL);
        (void)mm_alloc(&sim, 4, 100, NULL);
        (void)mm_alloc(&sim, 5, 324, NULL);
        (void)mm_free(&sim, 2, NULL);
        (void)mm_free(&sim, 4, NULL);

        MMStatus s6 = mm_alloc(&sim, 6, 90, NULL);
        MMStatus s7 = mm_alloc(&sim, 7, 140, NULL);
        MMStats  st = mm_get_stats(&sim);

        const char *recovery = "Not needed";
        if (s7 == MM_ERR_NO_MEM_EXT_FRAG) {
            (void)mm_compact(&sim, NULL);
            MMStatus retry = mm_alloc(&sim, 7, 140, NULL);
            recovery = (retry == MM_OK) ? "P7 RECOVERED" : "Failed";
        }

        mm_emit("%-12s  %-8s  %-8s  %-8d  %3d %%       %s",
                ALGO_NAMES[a],
                (s6 == MM_OK) ? "OK" : "FAIL",
                (s7 == MM_OK) ? "OK" : "EXT_FRAG",
                st.holes, st.ext_frag_pct, recovery);
    }
}

static void demo_partitioning_schemes(void)
{
    mm_emit("========================================================================");
    mm_emit("  DEMO 2/3 :: Partitioning Schemes Comparison (First-Fit)");
    mm_emit("========================================================================");
    mm_emit("Workload: P1=45 KB, P2=110 KB, P3=210 KB, P4=300 KB, P5=60 KB.");
    mm_emit("%s", "");
    mm_emit("%-16s  %-8s  %-10s  %-10s  %-8s",
            "Mode", "OK/FAIL", "Used KB", "IntFrag", "Free KB");
    mm_emit("----------------  --------  ----------  ----------  --------");

    const int reqs[] = { 45, 110, 210, 300, 60 };
    for (int m = 0; m < MODE_COUNT; m++) {
        MemoryManager sim;
        mm_init(&sim, (PartitionMode)m, ALGO_FIRST);
        for (int i = 0; i < 5; i++) {
            (void)mm_alloc(&sim, i + 1, reqs[i], NULL);
        }
        MMStats st = mm_get_stats(&sim);
        mm_emit("%-16s  %d / %-4d  %4d KB     %4d KB     %4d KB",
                MODE_NAMES[m], st.ok_cnt, st.fail_cnt,
                st.used_kb, st.internal_frag_kb, st.free_kb);
    }
}

static void demo_coalescing_compaction(void)
{
    mm_emit("========================================================================");
    mm_emit("  DEMO 3/3 :: Bidirectional Coalescing & Compaction Walkthrough");
    mm_emit("========================================================================");

    MemoryManager sim;
    mm_init(&sim, MODE_DYNAMIC, ALGO_FIRST);
    (void)mm_alloc(&sim, 1, 150, NULL);
    (void)mm_alloc(&sim, 2, 150, NULL);
    (void)mm_alloc(&sim, 3, 150, NULL);
    (void)mm_alloc(&sim, 4, 150, NULL);
    (void)mm_alloc(&sim, 5, 200, NULL);

    (void)mm_free(&sim, 2, NULL);
    (void)mm_free(&sim, 4, NULL);
    mm_emit("Step 1: Freed P2 and P4 (creates two 150 KB holes flanking P3).");
    mm_emit_overview_bar(&sim);

    FreeInfo fi;
    (void)mm_free(&sim, 3, &fi);
    mm_emit("%s", "");
    mm_emit("Step 2: Freed P3 -> 3-way bridge coalescing (left + right) into [%d..%d] (%d KB).",
            fi.final_base, fi.final_base + fi.final_size - 1, fi.final_size);
    mm_emit_overview_bar(&sim);

    CompactInfo ci;
    (void)mm_compact(&sim, &ci);
    mm_emit("%s", "");
    mm_emit("Step 3: Compacted RAM -> moved %d block(s), merged %d holes into 1 contiguous %d KB hole.",
            ci.moved_blocks, ci.holes_before, ci.free_kb);
    mm_emit_overview_bar(&sim);
}

/* ==========================================================================
 * 6. MODULE TASK: IPC REQUEST HANDLER
 * ========================================================================== */
static void mm_reply_done(const IpcMsg *req, MMStatus st)
{
    IpcMsg r;
    memset(&r, 0, sizeof r);
    r.type   = MSG_MM_REPLY_DONE;
    r.src    = TASK_MM;
    r.dst    = req->src;
    r.tick   = kernel_get_tick();
    r.status = (int)st;
    r.arg[0] = req->type;
    (void)ipc_send(&r);
}

static void mm_handle(MemoryManager *mm, const IpcMsg *m)
{
    MMStatus st = MM_OK;
    char     msg[IPC_TEXT_LEN];
    g_reply_to = m->src;

    switch (m->type) {
    case MSG_MM_ALLOC: {
        int pid = m->arg[0], req = m->arg[1];
        AllocInfo ai;
        st = mm_alloc(mm, pid, req, &ai);
        if (st == MM_OK) {
            mm_emit("  [OK] P%d allocated at [%d..%d] (%d KB block, %d KB req, %d KB int. frag)",
                    ai.pid, ai.base, ai.base + ai.block_size - 1,
                    ai.block_size, ai.req_size, ai.internal_frag);
            trace_log("MM alloc P%d req=%dKB -> base=%d block=%dKB (%s)",
                      pid, req, ai.base, ai.block_size, ALGO_NAMES[mm->algo]);
            if (ai.did_split) {
                mm_emit("       split %d KB hole -> %d KB + %d KB hole",
                        ai.orig_hole_size, ai.block_size, ai.rem_hole_size);
                trace_log("MM split hole %dKB -> %dKB + %dKB",
                          ai.orig_hole_size, ai.block_size, ai.rem_hole_size);
            }
        } else {
            mm_status_message(st, pid, req, msg, sizeof msg);
            mm_emit("%s", msg);
            trace_log("MM alloc FAIL P%d req=%dKB: %s", pid, req, STATUS_NAMES[st]);
        }
        mm_emit_overview_bar(mm);
        break;
    }
    case MSG_MM_FREE: {
        int pid = m->arg[0];
        FreeInfo fi;
        st = mm_free(mm, pid, &fi);
        if (st == MM_OK) {
            const char *how = (fi.merged_left && fi.merged_right) ? "left + right"
                            : fi.merged_left ? "left"
                            : fi.merged_right ? "right" : NULL;
            if (how) {
                mm_emit("  [FREE] P%d released (%d KB) | coalesced (%s) into hole [%d..%d] (%d KB)",
                        fi.pid, fi.released_size, how,
                        fi.final_base, fi.final_base + fi.final_size - 1, fi.final_size);
                trace_log("MM free P%d %dKB, coalesce(%s) -> hole %dKB @%d",
                          pid, fi.released_size, how, fi.final_size, fi.final_base);
            } else {
                mm_emit("  [FREE] P%d released (%d KB)", fi.pid, fi.released_size);
                trace_log("MM free P%d %dKB", pid, fi.released_size);
            }
        } else {
            mm_status_message(st, pid, 0, msg, sizeof msg);
            mm_emit("%s", msg);
            trace_log("MM free FAIL P%d: %s", pid, STATUS_NAMES[st]);
        }
        mm_emit_overview_bar(mm);
        break;
    }
    case MSG_MM_COMPACT: {
        CompactInfo ci;
        st = mm_compact(mm, &ci);
        if (st == MM_OK) {
            mm_emit("  [COMPACT] Moved %d block(s); merged %d hole(s) into [%d..%d] (%d KB free).",
                    ci.moved_blocks, ci.holes_before,
                    ci.free_base, MEM_TOTAL_KB - 1, ci.free_kb);
            trace_log("MM compact: moved=%d holes=%d -> free %dKB @%d",
                      ci.moved_blocks, ci.holes_before, ci.free_kb, ci.free_base);
        } else {
            mm_status_message(st, 0, 0, msg, sizeof msg);
            mm_emit("%s", msg);
            trace_log("MM compact FAIL: %s", STATUS_NAMES[st]);
        }
        mm_emit_overview_bar(mm);
        break;
    }
    case MSG_MM_MAP:
        mm_emit_map(mm);
        break;
    case MSG_MM_STATS:
        mm_emit_stats(mm);
        break;
    case MSG_MM_TOPLINE: {
        char line[IPC_TEXT_LEN];
        mm_stats_line(mm, line, sizeof line);
        mm_emit("%s", line);
        break;
    }
    case MSG_MM_SETMODE:
        if (m->arg[0] < 0 || m->arg[0] >= MODE_COUNT) { st = MM_ERR_BAD_ARG; break; }
        mm_set_mode(mm, (PartitionMode)m->arg[0]);
        mm_emit("  [OK] Mode set to %s. Memory pool reset.", MODE_NAMES[mm->mode]);
        trace_log("MM mode -> %s (pool reset)", MODE_NAMES[mm->mode]);
        mm_emit_overview_bar(mm);
        break;
    case MSG_MM_SETALGO:
        if (m->arg[0] < 0 || m->arg[0] >= ALGO_COUNT) { st = MM_ERR_BAD_ARG; break; }
        mm_set_algo(mm, (FitAlgo)m->arg[0]);
        mm_emit("  [OK] Algorithm set to %s (active allocations preserved).", ALGO_NAMES[mm->algo]);
        trace_log("MM algo -> %s", ALGO_NAMES[mm->algo]);
        mm_emit_overview_bar(mm);
        break;
    case MSG_MM_RESET:
        mm_reset(mm);
        mm_emit("  [OK] Memory pool and statistics reset.");
        trace_log("MM reset (%s)", MODE_NAMES[mm->mode]);
        mm_emit_overview_bar(mm);
        break;
    case MSG_MM_DEMO:
        if (m->arg[0] < 0 || m->arg[0] > 3) { st = MM_ERR_BAD_ARG; break; }
        trace_log("MM demo %d started", m->arg[0]);
        if (m->arg[0] == 0 || m->arg[0] == 1) demo_placement_showdown();
        if (m->arg[0] == 0 || m->arg[0] == 2) demo_partitioning_schemes();
        if (m->arg[0] == 0 || m->arg[0] == 3) demo_coalescing_compaction();
        mm_emit("%s", "");
        mm_emit("  [OK] Demo finished (active memory session untouched).");
        break;
    default:
        st = MM_ERR_BAD_ARG;
        break;
    }

    if (st == MM_ERR_BAD_ARG) {
        mm_status_message(st, 0, 0, msg, sizeof msg);
        mm_emit("%s", msg);
    }
    mm_reply_done(m, st);
}

/* Task entry point. Register this with the kernel's module hook so that
 * `run mm` launches it as a separate task. Cooperative: each time the
 * scheduler gives the task the CPU, it drains its mailbox and returns. */
void mm_task_entry(void)
{
    static MemoryManager mm;
    static bool started = false;

    if (!started) {
        mm_init(&mm, MODE_DYNAMIC, ALGO_FIRST);
        started = true;
        trace_log("MM task started (pool=%d KB, %s, %s)",
                  MEM_TOTAL_KB, MODE_NAMES[mm.mode], ALGO_NAMES[mm.algo]);
    }

    IpcMsg m;
    while (ipc_recv(TASK_MM, &m)) {
        mm_handle(&mm, &m);
    }
}

/* ==========================================================================
 * 7. STAND-IN KERNEL + SHELL (REMOVED WHEN BUILT WITH -DMM_INTEGRATED)
 *    Lets you run and test the module before the real kernel exists.
 *    The real kernel supplies ipc_send / ipc_recv / kernel_get_tick /
 *    trace_log, and the real shell sends the MSG_MM_* requests.
 * ========================================================================== */
#ifndef MM_INTEGRATED

#define MBOX_CAP   512
#define TRACE_CAP  64
#define TRACE_LEN  128

typedef struct {
    IpcMsg q[MBOX_CAP];
    int    head;
    int    count;
} Mailbox;

static Mailbox g_mbox[MAX_TASKS];
static int     g_tick = 0;
static char    g_trace[TRACE_CAP][TRACE_LEN];
static int     g_trace_head = 0;      /* next slot to write */
static int     g_trace_count = 0;
static bool    g_trace_on = true;

bool ipc_send(const IpcMsg *msg)
{
    if (!msg || msg->dst < 0 || msg->dst >= MAX_TASKS) return false;
    Mailbox *mb = &g_mbox[msg->dst];
    if (mb->count >= MBOX_CAP) return false;
    mb->q[(mb->head + mb->count) % MBOX_CAP] = *msg;
    mb->count++;
    return true;
}

bool ipc_recv(int task_id, IpcMsg *out)
{
    if (task_id < 0 || task_id >= MAX_TASKS) return false;
    Mailbox *mb = &g_mbox[task_id];
    if (mb->count == 0) return false;
    *out = mb->q[mb->head];
    mb->head = (mb->head + 1) % MBOX_CAP;
    mb->count--;
    return true;
}

int kernel_get_tick(void)
{
    return g_tick;
}

void trace_log(const char *fmt, ...)
{
    if (!g_trace_on) return;

    char body[IPC_TEXT_LEN];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(body, sizeof body, fmt, ap);
    va_end(ap);

    snprintf(g_trace[g_trace_head], TRACE_LEN, "[t=%d] %.90s", g_tick, body);
    g_trace_head = (g_trace_head + 1) % TRACE_CAP;
    if (g_trace_count < TRACE_CAP) g_trace_count++;
}

static void trace_dump(int n)
{
    if (n < 1 || n > g_trace_count) n = g_trace_count;
    printf("--- trace (last %d of %d events, tracing %s) ---\n",
           n, g_trace_count, g_trace_on ? "ON" : "OFF");
    int start = (g_trace_head - n + TRACE_CAP) % TRACE_CAP;
    for (int i = 0; i < n; i++) {
        puts(g_trace[(start + i) % TRACE_CAP]);
    }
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

/* Shell side of one request/reply exchange:
 *   send request -> let the MM task run (cooperative) -> print reply lines. */
static int shell_request(int type, int a0, int a1, int a2)
{
    IpcMsg m;
    memset(&m, 0, sizeof m);
    m.type   = type;
    m.src    = TASK_SHELL;
    m.dst    = TASK_MM;
    m.tick   = kernel_get_tick();
    m.arg[0] = a0;
    m.arg[1] = a1;
    m.arg[2] = a2;

    if (!ipc_send(&m)) {
        puts("  [shell] IPC send failed (mailbox full).");
        return MM_ERR_BAD_ARG;
    }

    mm_task_entry();    /* scheduler gives the module task a turn */

    int    status = MM_OK;
    IpcMsg r;
    while (ipc_recv(TASK_SHELL, &r)) {
        if (r.type == MSG_MM_REPLY_LINE) {
            puts(r.text);
        } else if (r.type == MSG_MM_REPLY_DONE) {
            status = r.status;
        }
    }
    return status;
}

static void shell_help(void)
{
    puts("=== Mini-OS shell (stand-in) :: memory module commands ===");
    puts("  run mm                       Launch the memory module task");
    puts("  mode  <uneq|eq|dyn>          Switch partitioning mode (resets pool)");
    puts("  algo  <first|best|worst>     Switch fit algorithm (keeps RAM)");
    puts("  alloc <pid> <size_kb>        Allocate memory to process P<pid>");
    puts("  free  <pid>                  Release memory held by P<pid>");
    puts("  compact                      Defragment RAM (Dynamic mode only)");
    puts("  map | stats | reset          Memory map / statistics / reset");
    puts("  demo  [1|2|3|all]            Guided demos");
    puts("  top                          Module line as shown in the kernel's top");
    puts("  trace [on|off|N]             Dump last N trace events / toggle tracing");
    puts("  time                         Uptime in ticks");
    puts("  help | exit");
    puts("  (optional 'mm' prefix works: 'mm alloc 1 200')");
}

int main(void)
{
    puts("Mini-OS (stand-in kernel) - type 'run mm' to start the memory module, 'help' for commands.");

    char  line[256];
    char *tokens[8];

    for (;;) {
        printf("\nmini-os> ");
        fflush(stdout);
        if (!fgets(line, sizeof line, stdin)) { putchar('\n'); return 0; }

        g_tick++;   /* stand-in for the timer interrupt */

        int ntok = tokenize(line, tokens, 8);
        if (ntok == 0) continue;

        char **argv = tokens;
        int    argc = ntok;
        if (argc > 1 && str_eq_ci(argv[0], "mm")) { argv++; argc--; }
        const char *cmd = argv[0];

        int a = 0, b = 0;

        if (str_eq_ci(cmd, "help") || str_eq_ci(cmd, "?")) {
            shell_help();
        } else if (str_eq_ci(cmd, "run")) {
            if (argc >= 2 && str_eq_ci(argv[1], "mm")) {
                mm_task_entry();
                printf("[kernel] module 'mm' running as task %d (talks to the shell via IPC)\n", TASK_MM);
            } else {
                puts("  usage: run mm");
            }
        } else if (str_eq_ci(cmd, "time")) {
            printf("uptime: %d ticks\n", kernel_get_tick());
        } else if (str_eq_ci(cmd, "trace")) {
            if (argc >= 2 && str_eq_ci(argv[1], "on"))       { g_trace_on = true;  puts("tracing ON"); }
            else if (argc >= 2 && str_eq_ci(argv[1], "off")) { g_trace_on = false; puts("tracing OFF"); }
            else if (argc >= 2 && parse_int(argv[1], &a))    trace_dump(a);
            else                                             trace_dump(16);
        } else if (str_eq_ci(cmd, "mode")) {
            int v = -1;
            if (argc >= 2) {
                if (str_eq_ci(argv[1], "uneq") || str_eq_ci(argv[1], "1")) v = MODE_FIXED_UNEQ;
                else if (str_eq_ci(argv[1], "eq") || str_eq_ci(argv[1], "2")) v = MODE_FIXED_EQ;
                else if (str_eq_ci(argv[1], "dyn") || str_eq_ci(argv[1], "dynamic") ||
                         str_eq_ci(argv[1], "3")) v = MODE_DYNAMIC;
            }
            if (v < 0) puts("  usage: mode <uneq|eq|dyn>");
            else       (void)shell_request(MSG_MM_SETMODE, v, 0, 0);
        } else if (str_eq_ci(cmd, "algo")) {
            int v = -1;
            if (argc >= 2) {
                if (str_eq_ci(argv[1], "first") || str_eq_ci(argv[1], "1")) v = ALGO_FIRST;
                else if (str_eq_ci(argv[1], "best") || str_eq_ci(argv[1], "2")) v = ALGO_BEST;
                else if (str_eq_ci(argv[1], "worst") || str_eq_ci(argv[1], "3")) v = ALGO_WORST;
            }
            if (v < 0) puts("  usage: algo <first|best|worst>");
            else       (void)shell_request(MSG_MM_SETALGO, v, 0, 0);
        } else if (str_eq_ci(cmd, "alloc")) {
            if (argc >= 3 && parse_int(argv[1], &a) && parse_int(argv[2], &b))
                (void)shell_request(MSG_MM_ALLOC, a, b, 0);
            else
                puts("  usage: alloc <pid> <size_kb>");
        } else if (str_eq_ci(cmd, "free")) {
            if (argc >= 2 && parse_int(argv[1], &a))
                (void)shell_request(MSG_MM_FREE, a, 0, 0);
            else
                puts("  usage: free <pid>");
        } else if (str_eq_ci(cmd, "compact")) {
            (void)shell_request(MSG_MM_COMPACT, 0, 0, 0);
        } else if (str_eq_ci(cmd, "map")) {
            (void)shell_request(MSG_MM_MAP, 0, 0, 0);
        } else if (str_eq_ci(cmd, "stats")) {
            (void)shell_request(MSG_MM_STATS, 0, 0, 0);
        } else if (str_eq_ci(cmd, "reset")) {
            (void)shell_request(MSG_MM_RESET, 0, 0, 0);
        } else if (str_eq_ci(cmd, "top")) {
            puts("=== top (module section) ===");
            (void)shell_request(MSG_MM_TOPLINE, 0, 0, 0);
        } else if (str_eq_ci(cmd, "demo")) {
            int which = 0;
            const char *w = (argc >= 2) ? argv[1] : "all";
            if (str_eq_ci(w, "all")) which = 0;
            else if (!parse_int(w, &which)) which = -1;
            (void)shell_request(MSG_MM_DEMO, which, 0, 0);
        } else if (str_eq_ci(cmd, "exit") || str_eq_ci(cmd, "quit") || str_eq_ci(cmd, "q")) {
            puts("  Exiting.");
            return 0;
        } else {
            printf("  [ERR] Unknown command '%s'. Type 'help'.\n", cmd);
        }
    }
}

#endif /* MM_INTEGRATED */
