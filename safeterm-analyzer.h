#ifndef SAFETERM_ANALYZER_H
#define SAFETERM_ANALYZER_H

#include <stddef.h>

/* SafeTerm risk levels */
enum safeterm_risk {
    SAFETERM_ERROR = -1,
    SAFETERM_SAFE = 0,
    SAFETERM_LOW,
    SAFETERM_MEDIUM,
    SAFETERM_HIGH
};

/* Command analysis result */
struct safeterm_result {
    enum safeterm_risk risk;
    /* Static strings. Both are required for warnings. */
    const char *reason;
    const char *impact;
};

/* Analyze a command before execution */
struct safeterm_result safeterm_analyze(
    const char *line,
    size_t len
);

#endif
