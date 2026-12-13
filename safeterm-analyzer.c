#include "safeterm-analyzer.h"

#include <ctype.h>
#include <string.h>

#define MAX_INPUT 4096
#define MAX_ARGS 256

/* Create an analysis result */
static struct safeterm_result
make_result(enum safeterm_risk risk, const char *reason)
{
    struct safeterm_result result;

    result.risk = risk;
    result.reason = reason;

    return result;
}

/* Extract the executable name from a path */
static const char *
command_name(const char *path)
{
    const char *name = strrchr(path, '/');

    return name ? name + 1 : path;
}

/* Check whether a path is a system directory */
static int
is_system_path(const char *path)
{
    static const char *paths[] = {
        "/etc", "/usr", "/bin", "/sbin",
        "/lib", "/lib64", "/boot", "/dev",
        "/proc", "/sys", "/var", "/root",
        "/home"
    };

    size_t i;
    size_t n;

    if (strcmp(path, "/") == 0)
        return 1;

    for (i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        n = strlen(paths[i]);

        if (strncmp(path, paths[i], n) == 0 &&
            (path[n] == '\0' || path[n] == '/'))
            return 1;
    }

    return 0;
}

/* Check paths with uncertain expansion or traversal */
static int
is_uncertain_path(const char *path)
{
    if (strcmp(path, ".") == 0 ||
        strcmp(path, "..") == 0 ||
        strstr(path, "../") != NULL ||
        strstr(path, "/..") != NULL)
        return 1;

    return 0;
}

/* Analyze a command without executing it */
struct safeterm_result
safeterm_analyze(const char *line, size_t len)
{
    char buffer[MAX_INPUT + 1];
    char *args[MAX_ARGS];
    char *p;

    const char *cmd;

    size_t argc = 0;
    size_t i;
    size_t start = 0;

    int sudo_used = 0;
    int recursive = 0;
    int force = 0;
    int system_path = 0;
    int uncertain_path = 0;
    int wide_permission = 0;
    int end_options = 0;

    if (line == NULL || len == 0)
        return make_result(SAFETERM_SAFE, NULL);

    if (len > MAX_INPUT)
        return make_result(SAFETERM_HIGH,
            "Command exceeds analysis limit");

    if (memchr(line, '\0', len) != NULL)
        return make_result(SAFETERM_HIGH,
            "Invalid command input");

    memcpy(buffer, line, len);
    buffer[len] = '\0';

    /* Preserve existing warning UI test commands */
    if (strcmp(buffer, "echo SAFETERM_TEST_SAFE") == 0)
        return make_result(SAFETERM_SAFE, NULL);

    if (strcmp(buffer, "echo SAFETERM_TEST_LOW") == 0)
        return make_result(SAFETERM_LOW, "Test caution");

    if (strcmp(buffer, "echo SAFETERM_TEST_MEDIUM") == 0 ||
        strcmp(buffer, "echo SAFETERM_TEST_RISK") == 0)
        return make_result(SAFETERM_MEDIUM,
            "Test input requires approval");

    if (strcmp(buffer, "echo SAFETERM_TEST_HIGH") == 0)
        return make_result(SAFETERM_HIGH,
            "High-impact test input");

    /* Complex shell syntax requires manual review */
    if (strpbrk(buffer, ";|&<>`$\\\"'()*?[]{}~!#\n\r") != NULL)
        return make_result(SAFETERM_MEDIUM,
            "Complex shell syntax requires review");

    /* Split command into tokens */
    p = buffer;

    while (*p != '\0') {
        while (isspace((unsigned char)*p))
            p++;

        if (*p == '\0')
            break;

        if (argc >= MAX_ARGS)
            return make_result(SAFETERM_MEDIUM,
                "Too many command arguments");

        args[argc++] = p;

        while (*p != '\0' &&
            !isspace((unsigned char)*p))
            p++;

        if (*p != '\0')
            *p++ = '\0';
    }

    if (argc == 0)
        return make_result(SAFETERM_SAFE, NULL);

    /* Detect administrator privileges */
    if (strcmp(command_name(args[0]), "sudo") == 0) {
        sudo_used = 1;
        start = 1;

        if (start >= argc || args[start][0] == '-')
            return make_result(SAFETERM_MEDIUM,
                "Administrator command requires review");
    }

    cmd = command_name(args[start]);

    /* Analyze options and target paths */
    for (i = start + 1; i < argc; i++) {

        if (!end_options && strcmp(args[i], "--") == 0) {
            end_options = 1;
            continue;
        }

        if (!end_options && args[i][0] == '-') {

            if (strcmp(args[i], "--recursive") == 0)
                recursive = 1;

            if (strcmp(args[i], "--force") == 0)
                force = 1;

            if (args[i][1] != '-') {
                if (strchr(args[i] + 1, 'r') ||
                    strchr(args[i] + 1, 'R'))
                    recursive = 1;

                if (strchr(args[i] + 1, 'f'))
                    force = 1;
            }

            continue;
        }

        if (is_system_path(args[i]))
            system_path = 1;

        if (is_uncertain_path(args[i]))
            uncertain_path = 1;

        if (strcmp(args[i], "777") == 0 ||
            strcmp(args[i], "0777") == 0 ||
            strcmp(args[i], "a+rwx") == 0 ||
            strcmp(args[i], "o+w") == 0)
            wide_permission = 1;
    }

    /* File deletion */
    if (strcmp(cmd, "rm") == 0) {

        if (system_path)
            return make_result(SAFETERM_HIGH,
                "Deletion of a system path");

        if (sudo_used || uncertain_path)
            return make_result(SAFETERM_HIGH,
                "Privileged or uncertain deletion");

        if (recursive && force)
            return make_result(SAFETERM_MEDIUM,
                "Recursive and forced deletion");

        if (recursive || force)
            return make_result(SAFETERM_MEDIUM,
                "Recursive or forced deletion");

        return make_result(SAFETERM_LOW,
            "File deletion");
    }

    /* Permission changes */
    if (strcmp(cmd, "chmod") == 0) {

        if (system_path || sudo_used)
            return make_result(SAFETERM_HIGH,
                "Critical permission change");

        if (recursive || wide_permission || uncertain_path)
            return make_result(SAFETERM_MEDIUM,
                "Broad permission change");

        return make_result(SAFETERM_LOW,
            "File permission change");
    }

    /* Ownership changes */
    if (strcmp(cmd, "chown") == 0 ||
        strcmp(cmd, "chgrp") == 0) {

        if (system_path || sudo_used)
            return make_result(SAFETERM_HIGH,
                "Critical ownership change");

        if (recursive || uncertain_path)
            return make_result(SAFETERM_MEDIUM,
                "Broad ownership change");

        return make_result(SAFETERM_LOW,
            "File ownership change");
    }

    /* Disk and filesystem operations */
    if (strcmp(cmd, "dd") == 0 ||
        strcmp(cmd, "mkfs") == 0 ||
        strncmp(cmd, "mkfs.", 5) == 0 ||
        strcmp(cmd, "fdisk") == 0 ||
        strcmp(cmd, "wipefs") == 0)
        return make_result(SAFETERM_HIGH,
            "Disk or filesystem operation");

    /* System power operations */
    if (strcmp(cmd, "shutdown") == 0 ||
        strcmp(cmd, "reboot") == 0 ||
        strcmp(cmd, "poweroff") == 0 ||
        strcmp(cmd, "halt") == 0)
        return make_result(SAFETERM_HIGH,
            "System power operation");

    /* File movement and overwriting */
    if (strcmp(cmd, "mv") == 0 ||
        strcmp(cmd, "cp") == 0) {

        if (system_path || sudo_used)
            return make_result(SAFETERM_HIGH,
                "Modification of a critical path");

        if (force || recursive || uncertain_path)
            return make_result(SAFETERM_MEDIUM,
                "Potential overwrite or bulk operation");

        return make_result(SAFETERM_LOW,
            "File movement or copying");
    }

    if (sudo_used)
        return make_result(SAFETERM_MEDIUM,
            "Administrator privileges requested");

    /* Common commands with low expected impact */
    if (strcmp(cmd, "ls") == 0 ||
        strcmp(cmd, "pwd") == 0 ||
        strcmp(cmd, "echo") == 0 ||
        strcmp(cmd, "cat") == 0 ||
        strcmp(cmd, "whoami") == 0 ||
        strcmp(cmd, "date") == 0 ||
        strcmp(cmd, "cd") == 0 ||
        strcmp(cmd, "clear") == 0 ||
        strcmp(cmd, "true") == 0 ||
        strcmp(cmd, "false") == 0)
        return make_result(SAFETERM_SAFE, NULL);

    /* Unknown commands are not assumed to be safe */
    return make_result(SAFETERM_MEDIUM,
        "Unrecognized command requires review");
}
