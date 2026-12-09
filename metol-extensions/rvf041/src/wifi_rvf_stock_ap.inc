/* SPDX-License-Identifier: AGPL-3.0-only */

#include "wifi_rvf_ap_config.h"

static int rvf_stock_ap_invocation(pid_t pid)
{
    char path[64], command[384];
    snprintf(path, sizeof path, "/proc/%ld/cmdline", (long)pid);
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return 0;
    ssize_t size = read(fd, command, sizeof command);
    close(fd);
    if (size <= 0 || size == (ssize_t)sizeof command || command[size - 1]) return 0;

    char *args[7];
    char *cursor = command, *end = command + size;
    for (unsigned i = 0; i < sizeof args / sizeof *args; i++) {
        if (cursor >= end) return 0;
        args[i] = cursor;
        cursor += strlen(cursor) + 1;
    }
    return cursor == end && (!strcmp(args[0], NXL_AP_DAEMON) || !strcmp(args[0], "hostapd")) &&
        ap_stock_arguments(7, args);
}

static pid_t rvf_stock_ap_process(const struct rvf_owner *owner, uint64_t *start)
{
    DIR *processes = opendir("/proc");
    if (!processes) return 0;
    pid_t match = 0;
    struct dirent *entry;
    while ((entry = readdir(processes))) {
        const char *name = entry->d_name;
        if (!*name || strspn(name, "0123456789") != strlen(name)) continue;
        long pid = strtol(name, NULL, 10);
        if (pid <= 1 || pid > INT_MAX || !rvf_stock_ap_invocation((pid_t)pid)) continue;
        uint64_t born = proc_ticks((pid_t)pid);
        if (!born || born < owner->tick || !nxl_rvf_process((pid_t)pid, born, NXL_AP_DAEMON)) continue;
        if (match) {
            match = 0;
            break;
        }
        match = (pid_t)pid;
        *start = born;
    }
    closedir(processes);
    return match;
}

/* In RVF the stock AP can be live while the Wireless Extensions security
 * getter supplies no answer. Read its own current, open BSS configuration. */
static int rvf_stock_open_ssid(const struct rvf_owner *owner, char ssid[33])
{
    uint64_t start;
    pid_t pid = rvf_stock_ap_process(owner, &start);
    if (!pid) return 0;

    char config[8192];
    struct stat before, after;
    int fd = open(NXL_AP_STOCK_CONF, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return 0;
    int regular = !fstat(fd, &before) && S_ISREG(before.st_mode) && !before.st_uid &&
        !(before.st_mode & 022) && before.st_size > 0 && before.st_size <= (off_t)sizeof config;
    ssize_t bytes = regular ? read(fd, config, sizeof config) : -1;
    int stable = bytes > 0 && bytes == before.st_size && !fstat(fd, &after) &&
        before.st_size == after.st_size &&
        before.st_mtim.tv_sec == after.st_mtim.tv_sec && before.st_mtim.tv_nsec == after.st_mtim.tv_nsec &&
        before.st_ctim.tv_sec == after.st_ctim.tv_sec && before.st_ctim.tv_nsec == after.st_ctim.tv_nsec;
    if (close(fd) || !stable || lstat(NXL_AP_STOCK_CONF, &after) ||
        before.st_dev != after.st_dev || before.st_ino != after.st_ino) return 0;
    return ap_open_ssid(config, (size_t)bytes, ssid) &&
        nxl_rvf_process(pid, start, NXL_AP_DAEMON) && rvf_stock_ap_invocation(pid);
}
