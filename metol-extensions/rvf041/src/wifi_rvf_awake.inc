/* SPDX-License-Identifier: AGPL-3.0-only */

static int rvf_wake_held;
static unsigned long long rvf_wake_next, rvf_wake_renewed[2];
static double rvf_wake_due[2];

/* Use the same NX500 1.12 Ecore timer layout as the passive idle probe. */
static int rvf_idle_deadlines(double due[2]) {
    if (!nxl_rvf_process(native.camera, native.camera_tick, NXL_RVF_UI_CAMERA)) return 0;
    char path[64];
    snprintf(path, sizeof path, "/proc/%ld/mem", (long)native.camera);
    int fd = open(path, O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
    if (fd < 0) return 0;
    static const uint32_t signature[] = {0xe3003f10, 0xe340304b, 0xe5d33001};
    uint32_t code[3], slot[2], after[2];
    int ok = hot_read(fd, 0x23624c, code, sizeof code) && !memcmp(code, signature, sizeof code) &&
        hot_read(fd, 0x4b0724, slot, sizeof slot);
    for (unsigned i = 0; ok && i < 2; i++) {
        due[i] = 0.0;
        if (!slot[i]) continue;
        unsigned char timer[0x38];
        uint32_t magic;
        ok = slot[i] >= 0x49d000 && slot[i] < 0xbfff0000 && !(slot[i] & 3) &&
            hot_read(fd, slot[i], timer, sizeof timer);
        if (!ok) break;
        memcpy(&magic, timer + 0xc, sizeof magic);
        if (magic != 0xf7d713f4u) { ok = 0; break; }
        if (timer[0x34] & 4) continue;
        memcpy(due + i, timer + 0x18, sizeof *due);
        if (!(due[i] > 0 && due[i] < 1.0e9)) ok = 0;
    }
    ok = ok && hot_read(fd, 0x4b0724, after, sizeof after) && !memcmp(slot, after, sizeof slot);
    close(fd);
    return ok && nxl_rvf_process_tick(native.camera) == native.camera_tick;
}

static void rvf_wake_observe(unsigned long long now, const double due[2]) {
    rvf_wake_held = due[0] > 0.0 || due[1] > 0.0;
    for (unsigned i = 0; i < 2; i++) {
        if (due[i] == 0.0) rvf_wake_renewed[i] = 0;
        else {
            if (rvf_wake_due[i] > 0.0 && due[i] - rvf_wake_due[i] > 0.5)
                rvf_wake_renewed[i] = now;
            if (!rvf_wake_renewed[i] || now - rvf_wake_renewed[i] > 18000 || due[i] <= now / 1000.0 + 3.0)
                rvf_wake_held = 0;
        }
        rvf_wake_due[i] = due[i];
    }
}

static void rvf_wake_tick(unsigned long long now) {
    if (now < rvf_wake_next) return;
    rvf_wake_next = now + 1500;
    double due[2];
    if (rvf_idle_deadlines(due)) rvf_wake_observe(now, due);
    else rvf_wake_held = 0;
}

static void rvf_wake_release(void) {
    memset(rvf_wake_due, 0, sizeof rvf_wake_due);
    memset(rvf_wake_renewed, 0, sizeof rvf_wake_renewed);
    rvf_wake_next = 0;
    rvf_wake_held = 0;
}
