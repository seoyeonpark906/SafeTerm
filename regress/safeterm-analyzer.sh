#!/bin/sh
# Compile the analyzer alone. Test strings never reach a shell for execution.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -f "$tmp/test"; rmdir "$tmp"' EXIT
cc -std=c99 -Wall -Wextra -Werror -I. safeterm-analyzer.c -x c - -o "$tmp/test" <<'C'
#include "safeterm-analyzer.h"
#include <stdio.h>
#include <string.h>

static unsigned count;

static int check(const char *line, size_t len, enum safeterm_risk expected)
{
    struct safeterm_result r = safeterm_analyze(line, len);
    count++;
    if (r.risk != expected || (expected > SAFETERM_SAFE &&
        (!r.reason || !*r.reason || !r.impact || !*r.impact))) {
        fprintf(stderr, "case %u: expected %d, got %d or missing details\n",
            count, expected, r.risk);
        return 1;
    }
    return 0;
}

int main(void)
{
    char bytes[4097], words[514];
    size_t i;
    int failed = 0;
    const struct { const char *line; enum safeterm_risk risk; } cases[] = {
        {"", SAFETERM_ERROR}, {" ", SAFETERM_ERROR},
        {"echo \"x", SAFETERM_ERROR}, {"x\n", SAFETERM_ERROR},
        {"x\r", SAFETERM_ERROR}, {"echo \\", SAFETERM_ERROR},
        {"pwd", SAFETERM_SAFE}, {"echo \"hi there\"", SAFETERM_SAFE},
        {"echo 'a | reboot'", SAFETERM_SAFE},
        {"rm \"a b\"", SAFETERM_LOW}, {"chmod 600 f", SAFETERM_LOW},
        {"chown a f", SAFETERM_LOW}, {"cp a b", SAFETERM_LOW},
        {"echo a | cat", SAFETERM_MEDIUM}, {"sudo -v", SAFETERM_MEDIUM},
        {"rm -rf f", SAFETERM_MEDIUM}, {"rm -f f", SAFETERM_MEDIUM},
        {"chmod 777 f", SAFETERM_MEDIUM}, {"chown -R a f", SAFETERM_MEDIUM},
        {"cp -r a b", SAFETERM_MEDIUM}, {"sudo ls", SAFETERM_MEDIUM},
        {"unknown", SAFETERM_MEDIUM}, {"echo \"$HOME\"", SAFETERM_MEDIUM},
        {"echo $(pwd)", SAFETERM_MEDIUM},
        {"rm \"/etc/a b\"", SAFETERM_HIGH}, {"rm ..", SAFETERM_HIGH},
        {"sudo chmod 600 a", SAFETERM_HIGH}, {"chgrp g /etc/a", SAFETERM_HIGH},
        {"dd", SAFETERM_HIGH}, {"halt", SAFETERM_HIGH},
        {"mv a /usr", SAFETERM_HIGH}, {"echo a|reboot", SAFETERM_HIGH},
        {"reboot >log", SAFETERM_HIGH}, {"pwd && halt", SAFETERM_HIGH},
        {"echo x;rm /etc/*", SAFETERM_HIGH}, {"echo $(reboot)", SAFETERM_HIGH}
    };
    for (i = 0; i < sizeof cases / sizeof cases[0]; i++)
        failed |= check(cases[i].line, strlen(cases[i].line), cases[i].risk);
    failed |= check(NULL, 0, SAFETERM_ERROR);
    failed |= check("x\0y", 3, SAFETERM_ERROR);
    memset(bytes, 'x', sizeof bytes);
    memcpy(bytes, "echo ", 5);
    failed |= check(bytes, 4096, SAFETERM_SAFE);
    failed |= check(bytes, 4097, SAFETERM_ERROR);
    for (i = 0; i < sizeof words; i += 2)
        memcpy(words + i, "a ", 2);
    failed |= check(words, sizeof words, SAFETERM_ERROR);
    memcpy(bytes, "echo ", 5);
    memcpy(bytes + 5, words, 510);
    failed |= check(bytes, 515, SAFETERM_SAFE);
    printf("%u cases checked\n", count);
    return failed;
}
C
"$tmp/test"
