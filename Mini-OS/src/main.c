/**
 * @file main.c
 * @brief Application entry point for the Mini-OS Memory Management Module.
 *
 * Parses command-line options (such as `--no-cls` for redirected/scripted I/O),
 * initializes the MemoryManager in Dynamic / First-Fit mode, and launches the
 * interactive shell loop.
 */

#include "mm_core.h"
#include "mm_shell.h"
#include "mm_types.h"
#include "mm_utils.h"

#include <string.h>

int main(int argc, char *argv[])
{
    /* Disable screen clearing when --no-cls is supplied (useful for logs/tests). */
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--no-cls") == 0) {
            ui_set_auto_cls(false);
        }
    }

    MemoryManager mm;
    mm_init(&mm, MODE_DYNAMIC, ALGO_FIRST);

    return mm_shell_run(&mm);
}
