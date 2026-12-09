/* SPDX-License-Identifier: AGPL-3.0-only */

static struct remote_camera remote_camera;
static struct remote_order running_order;
static pid_t remote_worker;
static int remote_web_server = -1, remote_web_lock = -1;
static int remote_loaded, remote_x = -1, remote_y = -1;
static unsigned remote_sequence;
static enum remote_result remote_result;
static enum remote_focus_note remote_focus_note;
static int remote_http;
static unsigned long long remote_refresh_at;

static void remote_harvest(void) {
    if (!remote_loaded && remote && __atomic_load_n(&remote->ready, __ATOMIC_ACQUIRE)) {
        remote_camera = remote->initial;
        remote_loaded = 1;
        remote_refresh_at = monotime() + 3500;
    }
    if (remote_worker <= 0) return;
    int status;
    pid_t ended = waitpid(remote_worker, &status, WNOHANG);
    if (ended == 0 || (ended < 0 && errno == EINTR)) return;
    remote_worker = 0;
    __atomic_store_n(&remote->shot_pending, 0, __ATOMIC_RELEASE);
    remote_refresh_at = monotime() + 3500;
    int read_only = running_order.action == REMOTE_READ;
    int issued = __atomic_load_n(&remote->shot_issued, __ATOMIC_ACQUIRE);
    if (issued) {
        __atomic_store_n(&remote->shot_until, (uint32_t)monotime() + 7000, __ATOMIC_RELEASE);
        (void)remote_mark_shutter(2500);
    }
    if (ended < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        if (!read_only) {
            remote_http = 0;
            remote_result = issued ? REMOTE_CAPTURE_UNKNOWN : REMOTE_REJECTED;
        }
        return;
    }
    if (read_only && remote->result != REMOTE_OK) return;
    if (strcmp(remote_camera.mode, remote->reply.mode) ||
        remote_camera.crop_x != remote->reply.crop_x || remote_camera.crop_y != remote->reply.crop_y) {
        remote_x = remote_y = -1;
    }
    remote_camera = remote->reply;
    if (read_only) return;
    remote_http = remote->native_http;
    remote_result = remote->result;
    remote_focus_note = remote->focus_note;
    if (running_order.action == REMOTE_TAP &&
        (remote_result == REMOTE_FOCUS_SENT || remote_result == REMOTE_FOCUSED)) {
        remote_x = running_order.x;
        remote_y = running_order.y;
    }
}

static void remote_stop(void) {
    if (!remote || remote_worker <= 0) return;
    __atomic_store_n(&remote->cancel, 1, __ATOMIC_RELEASE);
    unsigned long long until = monotime() + 7600;
    if (__atomic_load_n(&remote->shot_issued, __ATOMIC_ACQUIRE)) until += REMOTE_SHOT_MS;
    do {
        remote_harvest();
        if (!remote_worker) return;
        poll(NULL, 0, 40);
    } while (monotime() < until);
    kill(remote_worker, SIGTERM);
    until = monotime() + 1200;
    do {
        remote_harvest();
        if (!remote_worker) return;
        poll(NULL, 0, 40);
    } while (monotime() < until);
    kill(remote_worker, SIGKILL);
    while (waitpid(remote_worker, NULL, 0) < 0 && errno == EINTR) {}
    __atomic_store_n(&remote->shot_pending, 0, __ATOMIC_RELEASE);
    remote_worker = 0;
}

static int remote_coordinate(const char **cursor) {
    const char *p = *cursor;
    int coordinate = 0, digits = 0;
    while (*p >= '0' && *p <= '9' && digits < 4) {
        coordinate = 10 * coordinate + *p++ - '0';
        digits++;
    }
    *cursor = p;
    return digits ? coordinate : -1;
}

static int remote_parse_order(const char *query, struct remote_order *order) {
    *order = (struct remote_order){.x = remote_x, .y = remote_y};
    if (!query) return 0;
    if (!strcmp(query, "focus") || !strcmp(query, "shoot")) {
        order->action = *query == 's' ? REMOTE_SHOOT : REMOTE_FOCUS;
        return 1;
    }
    if (!strncmp(query, "tap=", 4)) {
        const char *p = query + 4;
        order->action = REMOTE_TAP;
        order->x = remote_coordinate(&p);
        if (order->x < 0 || *p != ',') return 0;
        p++;
        order->y = remote_coordinate(&p);
        return order->y >= 0 && !*p;
    }
    for (int i = 0; i < REMOTE_FIELD_COUNT; i++) {
        size_t n = strlen(remote_fields[i].key);
        if (strncmp(query, remote_fields[i].key, n) || query[n] != '=') continue;
        if (!strcmp(query+n+1, "1")) order->step = 1;
        else if (!strcmp(query+n+1, "-1")) order->step = -1;
        else return 0;
        order->action = REMOTE_STEP;
        order->field = i;
        return 1;
    }
    return 0;
}

static void remote_do_work(const struct remote_order *order, const struct rvf_record *current) {
    close(remote_web_server);
    close(remote_web_lock);
    if (rvf_update_read >= 0) close(rvf_update_read);
    if (web_root >= 0) close(web_root);
    for (unsigned i = 0; i < WIFI_CLIENTS; i++) {
        if (clients[i].fd >= 0) close(clients[i].fd);
        if (clients[i].file >= 0) close(clients[i].file);
    }
    unsigned char *buffer = malloc(XML_CAP + 1);
    if (!buffer) _exit(1);
    rvf = *current;
    check_peer();
    remote->reply = remote_camera;
    remote->result = outside_peer || peer_check_error ? REMOTE_REJECTED :
        remote_run(order, &remote->reply, buffer);
    free(buffer);
    _exit(0);
}

static int remote_control_current(struct rvf_record *current) {
    return remote_loaded && !remote_stream_recovering() && rvf_current(current) && current->state == RVF_STREAMING &&
        current->frames && monotime() - current->updated <= 3000;
}

static int remote_launch(const struct remote_order *order, const struct rvf_record *current) {
    running_order = *order;
    remote->native_http = 0;
    remote->focus_note = FOCUS_NOTE_NONE;
    __atomic_store_n(&remote->shot_issued, 0, __ATOMIC_RELEASE);
    remote_worker = fork();
    if (!remote_worker) remote_do_work(order, current);
    if (remote_worker > 0) return 1;
    remote_worker = 0;
    return 0;
}

static void remote_submit(struct client *c, const char *query) {
    struct remote_order order;
    if (!rvf_viewer(c)) return;
    if (!remote_parse_order(query, &order)) { text_response(c, 400, "CONTROL_INVALID"); return; }
    if (remote_stream_recovering()) { text_response(c, 503, "RVF_RECONNECTING"); return; }
    if (remote_worker > 0) { text_response(c, 429, "CONTROL_BUSY"); return; }
    struct rvf_record current;
    if (!remote_control_current(&current)) {
        text_response(c, 503, "CONTROL_UNAVAILABLE");
        return;
    }
    if (order.action == REMOTE_TAP && !remote_camera.tap) {
        text_response(c, 503, "CONTROL_UNAVAILABLE");
        return;
    }
    if (!remote_launch(&order, &current)) {
        text_response(c, 503, "CONTROL_UNAVAILABLE");
        return;
    }
    remote_result = REMOTE_NONE;
    remote_focus_note = FOCUS_NOTE_NONE;
    if (!++remote_sequence) ++remote_sequence;
    char body[64];
    int n = snprintf(body, sizeof body, "{\"sequence\":%u}", remote_sequence);
    response(c, 202, "application/json", body, (size_t)n);
}

static void remote_quote(const char *value, char *out) {
    while (*value) {
        if (*value == '"') *out++ = '\\';
        *out++ = *value++;
    }
    *out = 0;
}

static void remote_status(struct client *c) {
    if (!rvf_viewer(c)) return;
    struct rvf_record current;
    int ready = remote_control_current(&current);
    if (!remote_worker && ready && monotime() >= remote_refresh_at) {
        const struct remote_order read_only = {.action = REMOTE_READ};
        remote_refresh_at = monotime() + 3500;
        (void)remote_launch(&read_only, &current);
    }
    static const char *const results[] = {
        [REMOTE_NONE]="", [REMOTE_OK]="ok", [REMOTE_FOCUS_SENT]="focus_sent",
        [REMOTE_CAPTURED]="captured", [REMOTE_UNAVAILABLE]="unavailable",
        [REMOTE_FOCUS_FAILED]="focus_failed", [REMOTE_CHANGED]="changed",
        [REMOTE_UNCONFIRMED]="unconfirmed", [REMOTE_CAPTURE_UNKNOWN]="capture_unknown",
        [REMOTE_REJECTED]="rejected", [REMOTE_FOCUSED]="focused",
    };
    static const char *const focus_notes[] = {
        [FOCUS_NOTE_NONE]="", [FOCUS_NOTE_STATE]="state", [FOCUS_NOTE_MODE]="touch_mode",
        [FOCUS_NOTE_MANUAL]="manual", [FOCUS_NOTE_BUSY]="busy", [FOCUS_NOTE_NO_LOCK]="no_lock",
        [FOCUS_NOTE_REPLY]="reply", [FOCUS_NOTE_RESTORE]="restore",
    };
    char mode[2*REMOTE_VALUE_CAP], body[1024];
    remote_quote(remote_camera.mode, mode);
    size_t used = (size_t)snprintf(body, sizeof body,
        "{\"sequence\":%u,\"pending\":%s,\"ready\":%s,\"recovering\":%s,\"tap\":%s,"
        "\"manual_focus\":%s,\"mode\":\"%s\",\"dial_mode\":\"%s\",\"keep_awake\":%s,\"crop_x\":%d,\"crop_y\":%d,"
        "\"result\":\"%s\",\"native_http\":%d,\"focus_note\":\"%s\",\"settings\":{",
        remote_sequence, remote_worker > 0 ? "true" : "false", ready ? "true" : "false",
        remote_stream_recovering() ? "true" : "false",
        remote_camera.tap ? "true" : "false", remote_camera.manual_focus ? "true" : "false",
        mode, physical_dial ? physical_dial : "", rvf_wake_held ? "true" : "false",
        remote_camera.crop_x, remote_camera.crop_y, results[remote_result], remote_http, focus_notes[remote_focus_note]);
    for (int i = 0; i < REMOTE_FIELD_COUNT; i++) {
        const struct remote_setting *setting = &remote_camera.setting[i];
        char value[2*REMOTE_VALUE_CAP];
        remote_quote(setting->value, value);
        int n = snprintf(body + used, sizeof body - used,
            "%s\"%s\":{\"value\":\"%s\",\"minus\":%s,\"plus\":%s}", i ? "," : "", remote_fields[i].key,
            value, *setting->minus ? "true" : "false", *setting->plus ? "true" : "false");
        if (n < 0 || (size_t)n >= sizeof body - used - 2) {
            text_response(c, 503, "CONTROL_UNAVAILABLE");
            return;
        }
        used += (size_t)n;
    }
    body[used++] = '}';
    body[used++] = '}';
    response(c, 200, "application/json", body, used);
}
