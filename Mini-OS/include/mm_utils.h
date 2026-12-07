/**
 * @file mm_utils.h
 * @brief Console control, input pausing, and safe string/integer parsing helpers.
 */

#ifndef MM_UTILS_H
#define MM_UTILS_H

#include <stdbool.h>

/**
 * @brief Enables or disables automatic screen clearing between commands.
 * @param enabled True to enable clear_screen(), false to make it a no-op.
 */
void ui_set_auto_cls(bool enabled);

/**
 * @brief Returns whether automatic screen clearing is currently enabled.
 * @return True if auto-clear is active, false otherwise.
 */
bool ui_get_auto_cls(void);

/**
 * @brief Clears the terminal screen when auto-clear is enabled.
 *        Uses ANSI escape sequences on POSIX / TERM-aware terminals and
 *        falls back to `cls` on standard Windows consoles.
 */
void clear_screen(void);

/**
 * @brief Prompts the user to press Enter and waits for a line from stdin.
 *        Exits cleanly if stdin reaches EOF.
 */
void pause_enter(void);

/**
 * @brief Case-insensitive string equality check for ASCII strings.
 * @param a First null-terminated string.
 * @param b Second null-terminated string.
 * @return True if both strings have identical length and case-folded characters.
 */
bool str_eq_ci(const char *a, const char *b);

/**
 * @brief Strictly parses a base-10 integer from a string, rejecting empty inputs,
 *        trailing non-numeric characters, and integer overflow/underflow.
 * @param s   Input null-terminated string.
 * @param out Output pointer storing the parsed integer on success.
 * @return True if the entire string is a valid 32-bit int, false otherwise.
 */
bool parse_int(const char *s, int *out);

/**
 * @brief Splits a mutable line buffer in place on whitespace boundaries.
 * @param line    Mutable null-terminated input buffer (modified in place).
 * @param tokens  Output array of pointers into @p line.
 * @param max_tok Maximum number of tokens to extract.
 * @return Number of tokens parsed (0 .. @p max_tok).
 */
int tokenize(char *line, char *tokens[], int max_tok);

#endif /* MM_UTILS_H */
