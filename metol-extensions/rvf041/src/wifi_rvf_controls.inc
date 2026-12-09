/* SPDX-License-Identifier: AGPL-3.0-only */

enum remote_field { REMOTE_APERTURE, REMOTE_TIME, REMOTE_EV, REMOTE_ISO, REMOTE_FIELD_COUNT };
enum remote_action { REMOTE_STEP, REMOTE_TAP, REMOTE_FOCUS, REMOTE_SHOOT, REMOTE_READ };
enum remote_result {
    REMOTE_NONE, REMOTE_OK, REMOTE_FOCUS_SENT, REMOTE_CAPTURED,
    REMOTE_UNAVAILABLE, REMOTE_FOCUS_FAILED, REMOTE_CHANGED, REMOTE_UNCONFIRMED,
    REMOTE_CAPTURE_UNKNOWN, REMOTE_REJECTED, REMOTE_FOCUSED
};
enum remote_focus_note {
    FOCUS_NOTE_NONE, FOCUS_NOTE_STATE, FOCUS_NOTE_MODE, FOCUS_NOTE_MANUAL,
    FOCUS_NOTE_BUSY, FOCUS_NOTE_NO_LOCK, FOCUS_NOTE_REPLY, FOCUS_NOTE_RESTORE
};

#define REMOTE_VALUE_CAP 30
#define REMOTE_SHOT_MS 37000u

static const struct { const char *key, *tag, *action; } remote_fields[] = {
    [REMOTE_APERTURE] = {"aperture", "ApertureValue", "SetAperture"},
    [REMOTE_TIME] = {"time", "ShutterSpeedValue", "SetShutterSpeed"},
    [REMOTE_EV] = {"ev", "EVValue", "SetEV"},
    [REMOTE_ISO] = {"iso", "ISOValue", "SetISO"},
};

struct remote_setting {
    char value[REMOTE_VALUE_CAP], minus[REMOTE_VALUE_CAP], plus[REMOTE_VALUE_CAP];
};
struct remote_camera {
    struct remote_setting setting[REMOTE_FIELD_COUNT], touch;
    char mode[REMOTE_VALUE_CAP];
    int tap, manual_focus, geometry, crop_x, crop_y;
};
struct remote_order { enum remote_action action; enum remote_field field; int step, x, y; };

/* The receiver publishes the checked control URL after native registration.
 * A short-lived worker executes one command. No browser I/O waits for AF,
 * a lens setting, or shutter completion. Its reply is read after waitpid. */
struct remote_shared {
    uint32_t ready, cancel, shot_until, shot_issued, shot_pending, recovering;
    struct rvf_url url;
    struct identity identity;
    struct remote_camera initial, reply;
    enum remote_result result;
    int native_http;
    enum remote_focus_note focus_note;
};
static struct remote_shared *remote;
static const char *physical_dial;

#include "wifi_rvf_shot_guard.h"

static int remote_mark_shutter(unsigned ms) {
    struct nxl_rvf_shot_guard shot = {
        .tick = native.tick, .expires = monotime() + ms, .window = native.window, .owner = native.pid,
    };
    return nxl_rvf_shot_publish(&shot);
}

/* NX500 1.12 stores the physical dial selection in UI value 0x7dd.
 * This is separate from the capture mode forced to Auto on RVF entry. */
static const char *remote_dial_mode(pid_t pid, unsigned long long tick) {
    static const char *const mode[] = {"Auto", "P", "A", "S", "M"};
    static const unsigned char getter[] = {0x10,0x03,0x9f,0xe5,0x1e,0xff,0x2f,0xe1};
    if (!nxl_rvf_process(pid, tick, NXL_RVF_UI_CAMERA)) return NULL;
    char path[64];
    snprintf(path, sizeof path, "/proc/%ld/mem", (long)pid);
    int fd = open(path, O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
    if (fd < 0) return NULL;
    unsigned char code[sizeof getter];
    uint32_t slot, first, second;
    int ok = hot_read(fd, 0x1fdd98u, code, sizeof code) && !memcmp(code, getter, sizeof getter) &&
        hot_read(fd, 0x1fe0b0u, &slot, sizeof slot) && slot == 0x4ae77cu &&
        hot_read(fd, slot, &first, sizeof first) && hot_read(fd, slot, &second, sizeof second) &&
        first == second && first < sizeof mode / sizeof *mode;
    close(fd);
    return ok && nxl_rvf_process_tick(pid) == tick ? mode[first] : NULL;
}

static int remote_get_deadline(uint32_t deadline) {
    return deadline && (int32_t)(deadline - (uint32_t)monotime()) > 0;
}

static int remote_shot_active(void) {
    return remote && remote_get_deadline(__atomic_load_n(&remote->shot_until, __ATOMIC_ACQUIRE));
}

static int remote_shutter_pending(void) {
    return remote && __atomic_load_n(&remote->shot_pending, __ATOMIC_ACQUIRE);
}

static int remote_stream_recovering(void) {
    return remote && __atomic_load_n(&remote->recovering, __ATOMIC_ACQUIRE);
}

static int remote_inside(const char *xml, const char *tag, const char *bound,
        const char **begin, const char **end) {
    char open[72], close[72];
    snprintf(open, sizeof open, "<%s>", tag);
    snprintf(close, sizeof close, "</%s>", tag);
    const char *start = strstr(xml, open);
    if (!start || start >= bound) return 0;
    start += strlen(open);
    const char *stop = strstr(start, close);
    if (!stop || stop >= bound) return 0;
    *begin = start;
    *end = stop;
    return 1;
}

static int remote_value(const char *begin, const char *end, char value[REMOTE_VALUE_CAP]) {
    while (begin < end && strchr(" \r\n\t", *begin)) begin++;
    while (end > begin && strchr(" \r\n\t", end[-1])) end--;
    size_t length = (size_t)(end - begin);
    if (!length || length >= REMOTE_VALUE_CAP) return 0;
    char text[REMOTE_VALUE_CAP];
    memcpy(text, begin, length);
    text[length] = 0;
    char *decoded = text;
    if (strchr(text, '&') && !rvf_xml_unescape(text)) return 0;
    for (; *decoded; decoded++) {
        unsigned char c = *decoded;
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
            (c >= 'a' && c <= 'z') || strchr(" +-/._'\"()", c))) return 0;
    }
    if (!*text || !strcasecmp(text, "NA") || !strcasecmp(text, "N/A")) return 0;
    strcpy(value, text);
    return 1;
}

static int remote_read_value(const char *xml, const char *tag, const char *limit,
        char value[REMOTE_VALUE_CAP]) {
    const char *begin, *end;
    return remote_inside(xml, tag, limit, &begin, &end) && remote_value(begin, end, value);
}

static int remote_supports_mode(const char *xml, const char *mode) {
    const char *limit = xml + strlen(xml), *info, *info_end, *modes, *modes_end, *list, *end;
    if (!remote_inside(xml, "GETINFORMATIONRESULT", limit, &info, &info_end) ||
        !remote_inside(info, "DialModeValue", info_end, &modes, &modes_end) ||
        !remote_inside(modes, "Supports", modes_end, &list, &end)) return 0;
    const char *item, *item_end;
    while (remote_inside(list, "S", end, &item, &item_end)) {
        char value[REMOTE_VALUE_CAP];
        if (remote_value(item, item_end, value) && !strcmp(value, mode)) return 1;
        list = item_end + 4;
    }
    return 0;
}

static int remote_rank(const char *value, enum remote_field field, double *rank) {
    const char *p = value;
    if (field == REMOTE_APERTURE && (*p == 'F' || *p == 'f')) {
        p++;
        if (*p == '/') p++;
    }
    char *end;
    double numeric = strtod(p, &end);
    if (end == p) return 0;
    if (field == REMOTE_TIME && *end == '/') {
        const char *denom = end + 1;
        double denominator = strtod(denom, &end);
        if (end == denom || denominator <= 0) return 0;
        numeric /= denominator;
    }
    if (*end && strcmp(end, "\"") && strcmp(end, "s")) return 0;
    *rank = numeric;
    return 1;
}

static int remote_is_bulb(const char *value) {
    return !strcasecmp(value, "bulb") || !strcasecmp(value, "b");
}

static int remote_setting_allowed(const struct remote_camera *camera, enum remote_field field) {
    if (camera->mode[0] && camera->mode[1] == 0) {
        switch (camera->mode[0]) {
        case 'P': return field == REMOTE_EV || field == REMOTE_ISO;
        case 'A': return field != REMOTE_TIME;
        case 'S': return field != REMOTE_APERTURE;
        case 'M': return 1;
        }
    }
    return 0;
}

static void remote_parse_setting(const char *xml, const char *tag, const char *limit,
        enum remote_field field, struct remote_setting *setting, int *tap) {
    const char *start, *stop, *options, *options_end;
    if (!remote_inside(xml, tag, limit, &start, &stop)) return;
    remote_read_value(start, "Default", stop, setting->value);
    if (tap && !strcmp(setting->value, "Touch AF")) *tap = 1;
    if (!remote_inside(start, "Supports", stop, &options, &options_end)) return;
    char previous[REMOTE_VALUE_CAP] = "";
    double first = 0, last = 0;
    int matched = 0, ranked = 0;
    const char *item, *item_end;
    while (remote_inside(options, "S", options_end, &item, &item_end)) {
        options = item_end + 4;
        char value[REMOTE_VALUE_CAP];
        if (!remote_value(item, item_end, value)) continue;
        if (tap && *setting->value && !strcmp(value, "Touch AF")) *tap = 1;
        if (field == REMOTE_TIME && remote_is_bulb(value)) continue;
        double numeric;
        if (remote_rank(value, field, &numeric)) {
            if (!ranked++) first = numeric;
            last = numeric;
        }
        if (!strcmp(value, setting->value)) {
            if (matched++) {
                setting->minus[0] = setting->plus[0] = 0;
                return;
            }
            strcpy(setting->minus, previous);
        } else if (matched && !*setting->plus) {
            strcpy(setting->plus, value);
        }
        strcpy(previous, value);
    }
    if (ranked > 1 && first > last) {
        strcpy(previous, setting->minus);
        strcpy(setting->minus, setting->plus);
        strcpy(setting->plus, previous);
    }
}

static void remote_parse_camera(const char *xml, struct remote_camera *camera) {
    memset(camera, 0, sizeof *camera);
    const char *limit = xml + strlen(xml), *info, *end;
    if (!remote_inside(xml, "GETINFORMATIONRESULT", limit, &info, &end)) return;
    struct remote_setting mode = {0};
    remote_parse_setting(info, "DialModeValue", end, REMOTE_FIELD_COUNT, &mode, NULL);
    strcpy(camera->mode, mode.value);
    for (int i = 0; i < REMOTE_FIELD_COUNT; i++) {
        remote_parse_setting(info, remote_fields[i].tag, end, i, &camera->setting[i], NULL);
        if (!remote_setting_allowed(camera, i)) {
            camera->setting[i].minus[0] = 0;
            camera->setting[i].plus[0] = 0;
        }
    }
    remote_parse_setting(info, "TouchAF", end, REMOTE_FIELD_COUNT, &camera->touch, &camera->tap);
    char focus[REMOTE_VALUE_CAP] = "";
    remote_read_value(info, "DefaultFocusState", end, focus);
    camera->manual_focus = !strcasecmp(focus, "mf");
    const char *ratio, *ratio_end, *def, *def_end;
    if (remote_inside(info, "RatioOffset", end, &ratio, &ratio_end) &&
        remote_inside(ratio, "Default", ratio_end, &def, &def_end)) {
        char width[REMOTE_VALUE_CAP], height[REMOTE_VALUE_CAP];
        if (remote_read_value(def, "Width", def_end, width) &&
            remote_read_value(def, "Height", def_end, height) &&
            strspn(width, "0123456789") == strlen(width) && strlen(width) <= 3 &&
            strspn(height, "0123456789") == strlen(height) && strlen(height) <= 3) {
            int x = atoi(width), y = atoi(height);
            if (x < 360 && y < 240) {
                camera->geometry = 1;
                camera->crop_x = x;
                camera->crop_y = y;
            }
        }
    }
    if (camera->manual_focus || !camera->geometry) camera->tap = 0;
}

static int remote_native_call(const struct rvf_url *url, const struct identity *id,
        const char *action, const char *args, unsigned char *buffer, unsigned ms) {
    static const char service[] = "urn:schemas-upnp-org:service:ContentDirectory:1";
    char body[520], request[1400];
    int size = snprintf(body, sizeof body,
        "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\"><s:Body>"
        "<u:%s xmlns:u=\"%s\">%s</u:%s></s:Body></s:Envelope>", action, service, args, action);
    if (size < 0 || (size_t)size >= sizeof body) return 0;
    int count = snprintf(request, sizeof request,
        "POST %s HTTP/1.1\r\nHost: %s:%u\r\nUser-Agent: SEC_RVF_ML_%s\r\n"
        "Access-Method: manual\r\nSOAPACTION: \"%s#%s\"\r\n"
        "Content-Type: text/xml; charset=utf-8\r\nContent-Length: %d\r\n"
        "Connection: close\r\n\r\n%s",
        url->path, url->ip, url->port, id->mac, service, action, size, body);
    if (count < 0 || (size_t)count >= sizeof request) return 0;
    int status = get_xml_until(url, request, buffer, monotime() + ms);
    if (remote && action[0]) remote->native_http = status;
    if (status != 200) return 0;
    char tag[72];
    snprintf(tag, sizeof tag, "%sResponse", action);
    const char *xml = (const char *)buffer;
    const char *found = strcasestr(xml, tag);
    return found && found > xml && (found[-1] == ':' || found[-1] == '<') &&
        strchr("> /", found[strlen(tag)]) && found[strlen(tag)] &&
        !strstr(xml, "UPnPError") && !strstr(xml, ":Fault");
}

static int remote_refresh(struct remote_camera *camera, unsigned char *buffer) {
    if (!remote_native_call(&remote->url, &remote->identity, "GetInfomation",
            "<GPSINFO>UNKNOWN</GPSINFO>", buffer, 4000)) return 0;
    char *xml = (char *)buffer;
    if (!rvf_xml_unescape(xml) || !strstr(xml, "<GETINFORMATIONRESULT>")) return 0;
    remote_parse_camera(xml, camera);
    return 1;
}

static int remote_cancelled(void) {
    return stopping || physical_usb() != 0 || __atomic_load_n(&remote->cancel, __ATOMIC_ACQUIRE);
}

/* Set the stock session's dial before opening the JPEG connection. Its
 * mode setter can restart live view. Read the new actual settings once. */
static int remote_sync_mode(struct remote_camera *camera, unsigned char *buffer, const char *target) {
    if (!target || !strcmp(camera->mode, target) || !remote_supports_mode((char *)buffer, target)) return 0;
    char args[80];
    snprintf(args, sizeof args, "<DialModeValue>%s</DialModeValue>", target);
    (void)remote_native_call(&remote->url, &remote->identity, "SetDialMode", args, buffer, 4500);
    return !remote_cancelled() && remote_refresh(camera, buffer);
}

static enum remote_result remote_step(const struct remote_order *order, struct remote_camera *camera,
        unsigned char *buffer) {
    enum remote_field field = order->field;
    struct remote_setting old = camera->setting[field];
    char mode[REMOTE_VALUE_CAP];
    strcpy(mode, camera->mode);
    if (!remote_refresh(camera, buffer)) return REMOTE_UNCONFIRMED;
    struct remote_setting *setting = &camera->setting[field];
    if (strcmp(mode, camera->mode) || strcmp(old.value, setting->value)) return REMOTE_CHANGED;
    char desired[REMOTE_VALUE_CAP];
    strcpy(desired, order->step > 0 ? setting->plus : setting->minus);
    if (!*desired || remote_cancelled()) return REMOTE_UNAVAILABLE;
    char args[128];
    const char *tag = remote_fields[field].tag;
    snprintf(args, sizeof args, "<%s>%s</%s>", tag, desired, tag);
    int accepted = remote_native_call(&remote->url, &remote->identity,
        remote_fields[field].action, args, buffer, 3500);
    int control_http = remote->native_http;
    if (!remote_refresh(camera, buffer)) {
        memset(camera->setting, 0, sizeof camera->setting);
        if (!accepted) remote->native_http = control_http;
        return REMOTE_UNCONFIRMED;
    }
    if (!accepted) remote->native_http = control_http;
    return !strcmp(camera->setting[field].value, desired) ? REMOTE_OK :
        accepted ? REMOTE_UNCONFIRMED : REMOTE_REJECTED;
}

static int remote_touch_mode(const char *mode, unsigned char *buffer) {
    char args[115];
    snprintf(args, sizeof args, "<TOUCH_AF_OPTION>%s</TOUCH_AF_OPTION>", mode);
    return remote_native_call(&remote->url, &remote->identity, "setTouchAFOption", args, buffer, 2300);
}

static enum remote_result remote_focus(const struct remote_order *order, struct remote_camera *camera,
        unsigned char *buffer) {
    const int touch = order->x >= 0 && camera->tap;
    if (order->action == REMOTE_TAP && !touch) return REMOTE_UNAVAILABLE;
    if (camera->manual_focus || remote_cancelled()) return REMOTE_UNAVAILABLE;
    char args[96] = "";
    const char *action = touch ? "touchAF" : "MULTIAF";
    const char *result_tag = touch ? "TOUCHAF_RESULT" : "AFSTATUS";
    if (touch) {
        /* NX500 1.12 checks 1..100 at rvf_req_touch_af (0x182ca4).
         * The camera applies its own 720x480 margins after that check. */
        snprintf(args, sizeof args, "<AFPOSITION>%dx%d</AFPOSITION>",
            order->x / 100 + 1, order->y / 100 + 1);
    }
    char result[156];
    int accepted = remote_native_call(&remote->url, &remote->identity, action, args, buffer, 6000);
    if (!accepted || !rvf_xml_value((const char *)buffer, result_tag, result, sizeof result) || !*result) {
        remote->focus_note = FOCUS_NOTE_REPLY;
        return REMOTE_UNCONFIRMED;
    }
    if (!strcmp(result, "STOP_NEXT_PROCESS")) {
        remote->focus_note = FOCUS_NOTE_BUSY;
        return REMOTE_UNCONFIRMED;
    }
    if (!strcmp(result, "AF_MF")) {
        remote->focus_note = FOCUS_NOTE_MANUAL;
        return REMOTE_UNAVAILABLE;
    }
    if (!strcmp(result, "AFFAIL") || !strcmp(result, "AFEXTEND_FAIL")) {
        remote->focus_note = FOCUS_NOTE_NO_LOCK;
        return REMOTE_FOCUS_FAILED;
    }
    if (!strcmp(result, "AFOK") || !strcmp(result, "AFEXTEND_OK") ||
        (!touch && strspn(result, "0123456789x,-") == strlen(result) &&
         result[0] >= '0' && result[0] <= '9' && strchr(result, 'x')))
        return REMOTE_FOCUSED;
    return REMOTE_FOCUS_SENT;
}

static enum remote_result remote_run(const struct remote_order *order, struct remote_camera *camera,
        unsigned char *buffer) {
    if (remote_cancelled()) return REMOTE_REJECTED;
    if (order->action == REMOTE_READ) return remote_refresh(camera, buffer) ? REMOTE_OK : REMOTE_UNCONFIRMED;
    if (order->action == REMOTE_STEP) return remote_step(order, camera, buffer);
    if (order->action == REMOTE_SHOOT) {
        if (remote_is_bulb(camera->setting[REMOTE_TIME].value)) return REMOTE_UNAVAILABLE;
        if (!remote_mark_shutter(NXL_RVF_SHOT_GUARD_MS)) return REMOTE_REJECTED;
        /* The stock shot callback executes the camera's AF and capture path.
         * An ambiguous reply to a separate tap must not consume the shutter. */
        __atomic_store_n(&remote->shot_issued, 1, __ATOMIC_RELEASE);
        __atomic_store_n(&remote->shot_until, (uint32_t)monotime() + REMOTE_SHOT_MS + 7000,
            __ATOMIC_RELEASE);
        __atomic_store_n(&remote->shot_pending, 1, __ATOMIC_RELEASE);
        int accepted = remote_native_call(&remote->url, &remote->identity, "ShotWithGPS",
            "<GPSINFO>UNKNOWN</GPSINFO>", buffer, REMOTE_SHOT_MS);
        __atomic_store_n(&remote->shot_pending, 0, __ATOMIC_RELEASE);
        char photo[240];
        int confirmed = accepted && rvf_xml_value((const char *)buffer, "AFSHOTRESULT", photo, sizeof photo) &&
            (!strncmp(photo, "http://", 7) || !strncmp(photo, "https://", 8));
        return confirmed ? REMOTE_CAPTURED : REMOTE_CAPTURE_UNKNOWN;
    }
    if (!remote_refresh(camera, buffer)) {
        remote->focus_note = FOCUS_NOTE_STATE;
        return REMOTE_UNCONFIRMED;
    }
    if (camera->manual_focus) {
        remote->focus_note = FOCUS_NOTE_MANUAL;
        return REMOTE_UNAVAILABLE;
    }
    struct remote_order target = *order;
    if (target.action == REMOTE_FOCUS && target.x < 0 && camera->tap)
        target.x = target.y = 4950;  /* Original 50x50 center. */
    char touch_mode[REMOTE_VALUE_CAP];
    strcpy(touch_mode, camera->touch.value);
    const int override = camera->tap && target.x >= 0 && strcmp(touch_mode, "Touch AF");
    /* The Samsung action can acknowledge an async mode change before the
     * camera UI applies it. A tap is safe only after a native readback. */
    if (override && (remote_cancelled() || !remote_touch_mode("Touch AF", buffer) ||
          !remote_refresh(camera, buffer) || strcmp(camera->touch.value, "Touch AF"))) {
        int setting_http = remote->native_http;
        if (!remote_cancelled() && original_active()) (void)remote_touch_mode(touch_mode, buffer);
        remote->native_http = setting_http;
        remote->focus_note = FOCUS_NOTE_MODE;
        return REMOTE_UNCONFIRMED;
    }
    enum remote_result result = remote_focus(&target, camera, buffer);
    int command_http = remote->native_http;
    if (override && original_active()) {
        if (remote_touch_mode(touch_mode, buffer)) strcpy(camera->touch.value, touch_mode);
        else {
            if (!remote_refresh(camera, buffer)) camera->tap = 0;
            if (result == REMOTE_FOCUS_SENT || result == REMOTE_FOCUSED)
                remote->focus_note = FOCUS_NOTE_RESTORE;
        }
    }
    remote->native_http = command_http;
    return result;
}

static int remote_offer(const struct rvf_url *url, const struct identity *id, unsigned char *info) {
    if (!remote) return 0;
    remote->url = *url;
    remote->identity = *id;
    remote_parse_camera((const char *)info, &remote->initial);
    int refreshed = remote_sync_mode(&remote->initial, info, physical_dial);
    __atomic_store_n(&remote->ready, 1, __ATOMIC_RELEASE);
    return refreshed;
}
