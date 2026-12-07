/**
 * @file mm_utils.c
 * @brief Console screen control, input pausing, and safe string/number utilities.
 */

#include "mm_utils.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

/** Controls whether clear_screen() clears the console between commands. */
static bool g_auto_cls = true;

void ui_set_auto_cls(bool enabled)
{
    g_auto_cls = enabled;
}

bool ui_get_auto_cls(void)
{
    return g_auto_cls;
}

void clear_screen(void)
{
    if (!g_auto_cls) return;
#ifdef _WIN32
    /* MSYS2/mintty/Git-Bash define TERM and support ANSI CSI sequences cleanly. */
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

void pause_enter(void)
{
    char buf[64];
    printf("\n[Press Enter to continue...]");
    fflush(stdout);
    /* Exit cleanly if stdin reaches EOF (e.g., piped test scripts). */
    if (!fgets(buf, sizeof buf, stdin)) exit(0);
}

bool str_eq_ci(const char *a, const char *b)
{
    while (*a && *b) {
        /* Cast to unsigned char to avoid UB on negative signed char values. */
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

bool parse_int(const char *s, int *out)
{
    if (!s || !*s) return false;
    char *end = NULL;
    errno = 0;
    long v = strtol(s, &end, 10);
    /* Reject range errors, non-digits, trailing garbage, and 64-bit long overflow. */
    if (errno != 0 || end == s || *end != '\0' || v < INT_MIN || v > INT_MAX) {
        return false;
    }
    *out = (int)v;
    return true;
}

int tokenize(char *line, char *tokens[], int max_tok)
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
