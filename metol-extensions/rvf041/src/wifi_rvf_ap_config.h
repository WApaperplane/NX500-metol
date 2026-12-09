/* SPDX-License-Identifier: AGPL-3.0-only */
#ifndef NXL_RVF_AP_CONFIG_H
#define NXL_RVF_AP_CONFIG_H

static int ap_stock_arguments(int argc, char *const *argv)
{
    return argc == 7 && !strcmp(argv[1], "-e") && !strcmp(argv[2], "/opt/var/lib/misc/hostapd.bin") &&
        !strcmp(argv[3], NXL_AP_STOCK_CONF) && !strcmp(argv[4], "-f") &&
        !strcmp(argv[5], "/var/log/hostapd.log") && !strcmp(argv[6], "-d");
}

/* Read the private config passed to the original daemon by ap_relay. Treat
 * only the open, visible, single-BSS profile as authoritative for QR input. */
static int ap_open_ssid(char *config, size_t bytes, char ssid[33])
{
    if (!bytes || config[bytes - 1] != '\n' || memchr(config, '\0', bytes) ||
        memchr(config, '\r', bytes))
        return 0;

    unsigned seen = 0;
    for (char *line = config, *end = config + bytes; line < end;) {
        char *next = strchr(line, '\n');
        *next++ = '\0';
        char *key = line;
        line = next;
        if (!*key || *key == '#')
            continue;
        char *value = strchr(key, '=');
        if (!value || strcspn(key, " \t=") != (size_t)(value - key))
            return 0;
        *value++ = '\0';

        unsigned field;
        if (!strcmp(key, "interface")) {
            if (strcmp(value, "uap0")) return 0;
            field = 1;
        } else if (!strcmp(key, "ssid")) {
            if (!hot_ascii(value, 33, 1)) return 0;
            strcpy(ssid, value);
            field = 2;
        } else if (!strcmp(key, "wpa")) {
            if (strcmp(value, "0")) return 0;
            field = 4;
        } else if (!strcmp(key, "ieee8021x")) {
            if (strcmp(value, "0")) return 0;
            field = 8;
        } else if (!strcmp(key, "auth_algs")) {
            if (strcmp(value, "1") && strcmp(value, "3")) return 0;
            field = 16;
        } else if (!strcmp(key, "ignore_broadcast_ssid")) {
            if (strcmp(value, "0")) return 0;
            field = 32;
        } else if (!strcmp(key, "osen")) {
            if (strcmp(value, "0")) return 0;
            field = 64;
        } else {
            if (!strcmp(key, "bss") || !strcmp(key, "ssid2") ||
                !strncmp(key, "wep_", 4) || !strncmp(key, "owe_", 4))
                return 0;
            continue;
        }
        if (seen & field)
            return 0;
        seen |= field;
    }
    return (seen & 3) == 3;
}

#endif
