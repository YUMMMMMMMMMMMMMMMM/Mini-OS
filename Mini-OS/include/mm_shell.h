/**
 * @file mm_shell.h
 * @brief Interactive command-line REPL shell for the Mini-OS Memory Manager.
 */

#ifndef MM_SHELL_H
#define MM_SHELL_H

#include "mm_types.h"

/**
 * @brief Runs the interactive Mini-OS memory management shell loop until the
 *        user exits or stdin reaches EOF.
 * @param mm Pointer to an initialized MemoryManager instance.
 * @return Process exit code (0 on normal termination).
 */
int mm_shell_run(MemoryManager *mm);

#endif /* MM_SHELL_H */
