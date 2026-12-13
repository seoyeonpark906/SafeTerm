#include "safeterm-analyzer.h"

#include <string.h>

#define MAX_INPUT 4096
#define MAX_ARGS 256

/* Create an analysis result */
static struct safeterm_result
make_result(enum safeterm_risk risk, const char *reason, const char *impact)
{
    struct safeterm_result result;

    result.risk = risk;
    result.reason = reason;
    result.impact = impact;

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

/* Apply the existing rules to one nonempty group of words. */
static struct safeterm_result
analyze_words(char **args, size_t argc)
{
    const char *cmd;

    size_t i;
    size_t start = 0;

    int sudo_used = 0;
    int recursive = 0;
    int force = 0;
    int system_path = 0;
    int uncertain_path = 0;
    int wide_permission = 0;
    int end_options = 0;

    /* Detect administrator privileges */
    if (strcmp(command_name(args[0]), "sudo") == 0) {
        sudo_used = 1;
        start = 1;

        if (start >= argc || args[start][0] == '-')
            return make_result(SAFETERM_MEDIUM,
                "Administrator command requires review",
                "Elevated privileges may allow changes to protected resources.");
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
                "Deletion of a system path",
                "Removing system files may prevent services or the OS from starting.");

        if (sudo_used || uncertain_path)
            return make_result(SAFETERM_HIGH,
                "Privileged or uncertain deletion",
                "Files outside the intended directory may be permanently lost.");

        if (recursive && force)
            return make_result(SAFETERM_MEDIUM,
                "Recursive and forced deletion",
                "Entire directory trees may be removed without confirmation.");

        if (recursive || force)
            return make_result(SAFETERM_MEDIUM,
                "Recursive or forced deletion",
                "Files may be removed without confirmation or across a directory tree.");

        return make_result(SAFETERM_LOW,
            "File deletion",
            "Selected files may be permanently lost.");
    }

    /* Permission changes */
    if (strcmp(cmd, "chmod") == 0) {

        if (system_path || sudo_used)
            return make_result(SAFETERM_HIGH,
                "Critical permission change",
                "Protected files may be exposed or become inaccessible to services.");

        if (recursive || wide_permission || uncertain_path)
            return make_result(SAFETERM_MEDIUM,
                "Broad permission change",
                "Multiple files may become accessible to unintended users.");

        return make_result(SAFETERM_LOW,
            "File permission change",
            "Users may gain or lose access to the selected files.");
    }

    /* Ownership changes */
    if (strcmp(cmd, "chown") == 0 ||
        strcmp(cmd, "chgrp") == 0) {

        if (system_path || sudo_used)
            return make_result(SAFETERM_HIGH,
                "Critical ownership change",
                "System services may lose access to required files.");

        if (recursive || uncertain_path)
            return make_result(SAFETERM_MEDIUM,
                "Broad ownership change",
                "Access to many files may transfer to unintended users or groups.");

        return make_result(SAFETERM_LOW,
            "File ownership change",
            "Changing ownership may grant or revoke file access.");
    }

    /* Disk and filesystem operations */
    if (strcmp(cmd, "dd") == 0 ||
        strcmp(cmd, "mkfs") == 0 ||
        strncmp(cmd, "mkfs.", 5) == 0 ||
        strcmp(cmd, "fdisk") == 0 ||
        strcmp(cmd, "wipefs") == 0)
        return make_result(SAFETERM_HIGH,
            "Disk or filesystem operation",
            "Disk contents or filesystem metadata may be overwritten.");

    /* System power operations */
    if (strcmp(cmd, "shutdown") == 0 ||
        strcmp(cmd, "reboot") == 0 ||
        strcmp(cmd, "poweroff") == 0 ||
        strcmp(cmd, "halt") == 0)
        return make_result(SAFETERM_HIGH,
            "System power operation",
            "Running tasks may stop and unsaved work may be lost.");

    /* File movement and overwriting */
    if (strcmp(cmd, "mv") == 0 ||
        strcmp(cmd, "cp") == 0) {

        if (system_path || sudo_used)
            return make_result(SAFETERM_HIGH,
                "Modification of a critical path",
                "Protected files may be replaced or moved, disrupting services.");

        if (force || recursive || uncertain_path)
            return make_result(SAFETERM_MEDIUM,
                "Potential overwrite or bulk operation",
                "Existing files or directory trees may be overwritten.");

        return make_result(SAFETERM_LOW,
            "File movement or copying",
            "Destination files may be replaced or source paths may change.");
    }

    if (sudo_used)
        return make_result(SAFETERM_MEDIUM,
            "Administrator privileges requested",
            "Protected data or system settings may be changed.");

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
        return make_result(SAFETERM_SAFE, NULL, NULL);

    /* Unknown commands are not assumed to be safe */
    return make_result(SAFETERM_MEDIUM,
        "Unrecognized command requires review",
        "The effects of this command cannot be determined.");
}

/* Analyze a command without executing it */
struct safeterm_result
safeterm_analyze(const char *line, size_t len)
{
    char buffer[MAX_INPUT + 1];
    char *args[MAX_ARGS];
    char *p, *out;
    size_t argc = 0, total = 0;
    int complex = 0, in_word = 0;
    char quote = 0, ch;
    struct safeterm_result result = make_result(SAFETERM_SAFE, NULL, NULL);
    struct safeterm_result part;

    if (line == NULL || len == 0)
        return make_result(SAFETERM_ERROR, "Empty command", NULL);

    if (len > MAX_INPUT)
        return make_result(SAFETERM_ERROR,
            "Command exceeds analysis limit", NULL);

    if (memchr(line, '\0', len) != NULL || memchr(line, '\n', len) != NULL ||
        memchr(line, '\r', len) != NULL)
        return make_result(SAFETERM_ERROR,
            "Invalid command input", NULL);

    memcpy(buffer, line, len);
    buffer[len] = '\0';

    /*
     * Unquote literal words in place. Keep unsupported syntax at least
     * MEDIUM, but still look for HIGH in visible command segments.
     */
    p = out = buffer;
    for (;;) {
        ch = *p++;
        if (ch == '\0' && quote != 0)
            return make_result(SAFETERM_ERROR, "Unclosed quote", NULL);

        if (ch == '\0' || (!quote && (ch == ' ' || ch == '\t' ||
            strchr(";|&()<>", ch) != NULL))) {
            if (in_word) {
                *out++ = '\0';
                in_word = 0;
            }
            if (ch == ' ' || ch == '\t')
                continue;
            if (ch != '\0')
                complex = 1;
            if (ch == '<' || ch == '>')
                continue;
            if (argc != 0) {
                if (*args[0] == '\0')
                    return make_result(SAFETERM_ERROR, "Empty command name", NULL);
                part = analyze_words(args, argc);
                if (part.risk == SAFETERM_ERROR)
                    return part;
                if (part.risk > result.risk)
                    result = part;
                argc = 0;
            }
            if (ch == '\0')
                break;
            continue;
        }

        if (!in_word) {
            if (++total > MAX_ARGS)
                return make_result(SAFETERM_ERROR, "Too many command arguments", NULL);
            args[argc++] = out;
            in_word = 1;
        }
        if (ch == quote) {
            quote = 0;
            continue;
        }
        if (!quote && (ch == '\'' || ch == '"')) {
            quote = ch;
            continue;
        }
        if (quote != '\'' && ch == '\\') {
            if (*p == '\0')
                return make_result(SAFETERM_ERROR, "Incomplete escape", NULL);
            complex = 1;
            ch = *p++;
        } else if ((!quote && strchr("*?[]{}~#", ch) != NULL) ||
            (quote != '\'' && strchr("$`!", ch) != NULL))
            complex = 1;
        *out++ = ch;
    }
    if (total == 0)
        return make_result(SAFETERM_ERROR, "Empty command", NULL);
    if (complex && result.risk != SAFETERM_HIGH)
        return make_result(SAFETERM_MEDIUM,
            "Complex shell syntax requires review",
            "Shell expansion or additional commands may affect unintended targets.");
    return result;
}
