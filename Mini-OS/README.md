# Mini-OS Memory Management Module (`mm_module`)

**CpE 3106 - Operating Systems, Group 2**

A modular C11 simulation of contiguous physical memory management (**1024 KB** simulated RAM) supporting multiple partitioning strategies, placement algorithms, exact block splitting, bidirectional coalescing, memory compaction, ASCII RAM visualization, and non-destructive guided demos.

## Folder Structure

```text
Mini-OS/
├── include/
│   ├── mm_types.h   # System constants, enums, and core data structures
│   ├── mm_core.h    # Pure allocator engine API (zero console I/O)
│   ├── mm_utils.h   # Screen control, input pause, and safe parsing helpers
│   ├── mm_view.h    # RAM strip, block table, stats, and error formatters
│   ├── mm_demo.h    # Non-destructive guided demonstration entry points
│   └── mm_shell.h   # Interactive REPL shell entry point
├── src/
│   ├── mm_core.c    # Sorted block table, splitting, coalescing, compaction
│   ├── mm_utils.c   # Terminal helpers, str_eq_ci, parse_int, tokenize
│   ├── mm_view.c    # Visualization & diagnostic formatting
│   ├── mm_demo.c    # Guided OS concept demos (isolated sim instances)
│   ├── mm_shell.c   # Interactive shell & command handlers
│   └── main.c       # CLI argument parsing (--no-cls) & initialization
├── Makefile         # Cross-platform build rules (Windows mingw32-make / POSIX)
├── .gitignore       # Ignores build/ and bin/ artifacts
└── README.md        # Project documentation
```

## Module Responsibilities

| Module | Responsibility |
| :--- | :--- |
| `mm_types.h` | Defines `MEM_TOTAL_KB` (1024), `MAX_BLOCKS` (128), `PartitionMode`, `FitAlgo`, `MMStatus`, `Block`, `MemoryManager`, `AllocInfo`, `FreeInfo`, `CompactInfo`, and `MMStats`. |
| `mm_core` | Implements the pure allocator engine (`mm_init`, `mm_reset`, `mm_set_mode`, `mm_set_algo`, `mm_get_stats`, `mm_alloc`, `mm_free`, `mm_compact`) with zero console I/O. |
| `mm_utils` | Provides `clear_screen`, `pause_enter`, `str_eq_ci`, `parse_int`, `tokenize`, and `ui_set_auto_cls`. |
| `mm_view` | Renders the 64-char RAM overview strip (`#`, `~`, `.`), detailed block map, fragmentation statistics, status errors, and dashboard footer. |
| `mm_demo` | Runs 3 isolated non-destructive demos (placement showdown, partitioning comparison, coalescing/compaction walkthrough). |
| `mm_shell` | Implements the interactive `mm>` REPL, optional `mm` prefix parsing, and interactive prompts for omitted arguments. |
| `main` | Handles `--no-cls`, initializes `MemoryManager` in `MODE_DYNAMIC` / `ALGO_FIRST`, and enters `mm_shell_run()`. |

## Building & Running

### Option 1: Using `mingw32-make` (Windows) or `make` (Linux/macOS)

```powershell
mingw32-make clean
mingw32-make
mingw32-make run
```

To run without clearing the screen between commands (useful for logging or piping input):

```powershell
.\bin\mm_module.exe --no-cls
```

### Option 2: Direct `gcc` Compilation

```powershell
gcc -std=c11 -Wall -Wextra -Wpedantic -O2 -Iinclude src/*.c -o bin/mm_module.exe
```

## Interactive Commands

| Command | Aliases | Description |
| :--- | :--- | :--- |
| `mode [uneq\|eq\|dyn]` | `1` | Switch partitioning mode (resets memory pool) |
| `algo [first\|best\|worst]` | `2` | Switch fit algorithm (preserves active allocations) |
| `alloc <pid> <size_kb>` | `3` | Allocate `<size_kb>` KB to process `P<pid>` |
| `free <pid>` | `4` | Release memory held by `P<pid>` |
| `compact` | `5` | Defragment RAM (Dynamic mode only) |
| `map` | `6` | Print RAM strip and full block table |
| `stats` | `7` | Print utilization and fragmentation statistics |
| `demo [1\|2\|3\|all]` | `8` | Run non-destructive guided demos |
| `reset` | `9` | Reset memory pool and counters |
| `cls` | `clear` | Clear the terminal screen |
| `help` | `?`, `h` | Show command reference |
| `exit` | `0`, `q`, `quit` | Exit the module |
