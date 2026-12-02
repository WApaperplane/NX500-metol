/* Run the existing AF policies without a sampler, spool or SD card dependency. */
#include "contrast_capture.c"
#include "af_phase_eye_capture.h"
#include "dark_restart_gate.h"

static volatile sig_atomic_t finished;

static void finish(int number)
{
    (void)number;
    finished = 1;
}

static void pause_normal(volatile struct af_normal *normal, struct phase_eye_capture *eye,
                         struct dark_restart_gate *cover)
{
    normal->enabled = 0;
    normal->cover_frame = 0;
    *cover = (struct dark_restart_gate){0};
    phase_eye_clear(eye);
}

static bool camera_view_ready(void)
{
    struct stat state;
    return usb_detached() && stat("/opt/etc/.hib_capturing", &state) && errno == ENOENT &&
           stat("/run/nxl-full040-rebuild.lock", &state) && errno == ENOENT;
}

static void cover_update(volatile struct af_normal *normal, struct dark_restart_gate *gate,
                         struct phase_binding *binding, const struct capture_views *views,
                         const struct native_af *af, int shutter, uint32_t tick)
{
    const bool dark = af->stage == 2 && !af->face_valid && !af->face_count && af->position_valid &&
                      !af->phase_result && af->knee_y_max < 120 && af->knee_y_min < 20;
    struct dark_restart_sample sample = {.ms = tick, .shutter = shutter};
    if (dark) {
        struct phase_sample first, again;
        struct native_af last;
        read_phase(binding, &first);
        read_phase(binding, &again);
        sample = (struct dark_restart_sample){
            .ms = tick, .frame = af->af_frame, .y_max = af->knee_y_max, .y_min = af->knee_y_min,
            .phase_result = af->phase_result, .shutter = shutter, .driving = af->drive,
            .background = first.af_mode_01 == 1 && !first.af_mode_05 &&
                          (!first.af_mode_1c || first.af_mode_1c == 3),
            .coherent = first.bound == (PHASE_HAS_LENS | PHASE_HAS_ALGORITHM | PHASE_HAS_SETTINGS) &&
                        !memcmp(&first, &again, sizeof first) &&
                        read_native(views->gaf, views->stats, &last) && !memcmp(af, &last, sizeof last),
        };
    }

    normal->cover_frame = 0;
    if (!dark_restart_defer(gate, &sample)) return;
    __asm__ volatile("dmb sy" ::: "memory");
    normal->cover_tick = tick;
    normal->cover_position = af->position;
    normal->cover_y_max = af->knee_y_max;
    normal->cover_y_min = af->knee_y_min;
    __asm__ volatile("dmb sy" ::: "memory");
    normal->cover_frame = af->af_frame;
}

static bool open_views(int fd, struct capture_views *v)
{
    struct phase_view gaf = {0}, stats = {0};
    const bool ready = phase_view_open(fd, &gaf, GAF_PAGE, GAF_BYTES / 4) &&
        phase_view_open(fd, &stats, AF_STATS_PAGE, AF_STATS_BYTES / 4) &&
        phase_view_open(fd, &v->ring, PHASE_STATISTICS, (RING_SLOTS * SLOT_BYTES) / 4) &&
        phase_view_open(fd, &v->driver, CAF_GUARD, (CAF_SWITCHES + 16) / 4) &&
        phase_view_open(fd, &v->control, PHASE_CONTROL_GUARD, (8 + 0x34c + 16) / 4);
    if (!ready) return false;
    v->gaf = gaf.data + GAF_OFFSET;
    v->stats = stats.data;
    return true;
}

int main(int argc, char **argv)
{
    if (argc != 4 || !camera_matches()) return 2;
    char *end;
    const unsigned long pid = strtoul(argv[2], &end, 10);
    if (*end || pid <= 1 || pid > INT_MAX) return 2;
    const uint64_t birth = strtoull(argv[3], &end, 10);
    if (*end || !birth || !reader_camera_owner((unsigned)pid, birth)) return 2;
    const int fd = open("/dev/mem", O_RDONLY | O_SYNC | O_CLOEXEC);
    int shutter = shutter_device();
    if (fd < 0 || shutter < 0 || !firmware_matches(fd) || !contrast_firmware_matches(fd)) return 3;
    struct phase_capture capture = {0};
    struct capture_views views = {.fd = fd};
    if (!phase_capture_open(&capture, argv[1], fd) || !open_views(fd, &views)) return 3;
    struct phase_binding binding = {0};
    bind_phase(fd, &binding);
    struct phase_eye_capture eye = {0};
    phase_eye_open(&eye, &capture);
    if (!eye.shared) return 4;
    volatile struct af_normal *normal = &eye.shared->normal;
    const volatile unsigned char *native = capture.view.data + offsetof(struct af_trial_shared, normal);
    struct dark_restart_gate cover = {0};
    struct eye_detail_reader reader = {0};
    const bool contrast = reader_open(&reader.view, (unsigned)pid, birth);
    struct current previous = {0};
    unsigned previous_frame = 0, previous_eye_frame = 0;
    uint64_t check_at = 0, last_live = 0;
    bool preview = false;
    const struct timespec active_pause = {0, 20000000L}, idle_pause = {0, 160000000L};

    signal(SIGTERM, finish);
    signal(SIGINT, finish);
    signal(SIGHUP, finish);
    (void)nice(5);
    for (;;) {
        const uint64_t now = monotonic_ms();
        if (!now || finished) break;
        if (now >= check_at) {
            if (!reader_camera_owner((unsigned)pid, birth) || !phase_capture_ready(&capture)) break;
            preview = camera_view_ready();
            check_at = now + 180u;
        }
        const int key = preview ? shutter_state(shutter) : -1;
        if (key != 0) {
            pause_normal(normal, &eye, &cover);
            reader.last = (struct eye_detail_log){0};
            previous.detail.status = EYE_DETAIL_NONE;
            previous_eye_frame = 0;
        } else {
            uint32_t stamp[2], head[4];
            struct native_af af;
            if (af_guarded_words(native, stamp, 2) && stamp[0] && stamp[0] != previous_frame &&
                read_head(views.ring.data, head) && head[2] == stamp[0] &&
                read_native(views.gaf, views.stats, &af) && af.frame_valid && af.af_frame == stamp[0] &&
                af.stage == 2 && shutter_state(shutter) == 0 && phase_capture_ready(&capture)) {
                if (stamp[0] < previous_frame || (last_live && now - last_live > AF_NORMAL_PERMIT_MS))
                    pause_normal(normal, &eye, &cover);
                previous_frame = stamp[0];
                last_live = now;
                normal->heartbeat = stamp[1];
                __asm__ volatile("dmb sy" ::: "memory");
                normal->enabled = 1;
                cover_update(normal, &cover, &binding, &views, &af, key, stamp[1]);

                if (contrast && af.face_valid && af.face_count == 1 && !af.drive) {
                    struct current live;
                    struct native_record records[RECORDS_PER_POLL];
                    uint32_t first = previous_eye_frame && previous_eye_frame <= head[2] ? previous_eye_frame : head[2];
                    if (head[2] - first > RECORDS_PER_POLL) first = head[2] - RECORDS_PER_POLL;
                    if (collect(&views, head, first, records, &live)) {
                        live.shutter = key;
                        live.seen_ms = monotonic_ms();
                        for (uint32_t f = first; reader.last.view_seen_ns && f < head[2]; ++f)
                            if (!eye_position_near(reader.last_position, records[f - first].words[0x1c / 4]))
                                reader.last = (struct eye_detail_log){0};
                        eye.tick = stamp[1];
                        eye.host_ms = live.seen_ms;
                        detail_probe(&reader, &views, &live, &previous, head, shutter);
                        phase_eye_observe(&eye, &live, records, head[2] - first);
                        previous = live;
                        previous_eye_frame = head[2];
                    }
                } else if (previous_eye_frame) {
                    phase_eye_clear(&eye);
                    reader.last = (struct eye_detail_log){0};
                    previous.detail.status = EYE_DETAIL_NONE;
                    previous_eye_frame = 0;
                }
            }
        }
        nanosleep(preview && (!last_live || now - last_live <= 200u) ? &active_pause : &idle_pause, NULL);
    }
    if (phase_capture_ready(&capture)) pause_normal(normal, &eye, &cover);
    if (contrast) reader_close(&reader.view);
    phase_eye_close(&eye, &capture);
    close(shutter);
    close(fd);
    return 0;
}
