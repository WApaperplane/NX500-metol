/* Compare guarded luma patches and publish evidence in the trial lease only. */
struct phase_eye_capture {
    struct af_eye_contrast_history history;
    volatile struct af_trial_shared *shared;
    void *mapping;
    uint32_t cookie, lease_tick, tick, generation, published, matched[3];
    uint64_t host_ms;
};

static void phase_eye_open(struct phase_eye_capture *eye, const struct phase_capture *capture)
{
    const uint32_t data = capture->view.address;
    if (!af_trial_data_address(data) || !phase_capture_ready(capture)) return;
    int fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC);
    if (fd < 0) return;
    void *mapping = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)(data & ~4095u));
    close(fd);
    if (mapping == MAP_FAILED) return;
    eye->mapping = mapping;
    eye->shared = (volatile struct af_trial_shared *)((unsigned char *)mapping + (data & 4095u));
    eye->cookie = capture->cookie;
    eye->lease_tick = capture->tick;
    eye->tick = capture->tick;
    eye->host_ms = capture->host_ms;
}

static void phase_eye_publish(struct phase_eye_capture *eye, const struct af_eye_contrast_advice *hint)
{
    volatile struct af_trial_shared *lease = eye->shared;
    if (!lease || lease->marker != AF_TRIAL_MARK || lease->cookie != eye->cookie ||
        lease->started_ms != eye->lease_tick || lease->retired) return;
    if (!hint->result && !eye->published) return;
    volatile uint32_t *dst = (volatile uint32_t *)&lease->phase_eye_contrast.advice;
    const uint32_t *src = (const uint32_t *)hint;
    eye->generation += 2u;
    dst[0] = eye->generation - 1u;
    __asm__ volatile("dmb sy" ::: "memory");
    for (unsigned i = 1; i < sizeof *hint / 4u; ++i) dst[i] = src[i];
    __asm__ volatile("dmb sy" ::: "memory");
    dst[0] = eye->generation;
    eye->published = hint->result;
}

static void phase_eye_clear(struct phase_eye_capture *eye)
{
    const struct af_eye_contrast_advice none = {0};
    eye->history = (struct af_eye_contrast_history){0};
    phase_eye_publish(eye, &none);
}

static void phase_eye_observe(struct phase_eye_capture *eye, const struct current *live,
                              const struct native_record *records, unsigned count)
{
    if (!eye->shared) return;
    struct view area, outer;
    if (live->shutter != 0 || live->af.stage != 2 || live->af.phase_result > 2 || !eye_window(live, &area, &outer)) {
        phase_eye_clear(eye);
        return;
    }
    for (unsigned i = 0; i < count; ++i) {
        if (!eye_position_near(records[i].words[0x1c / 4], live->af.position)) {
            phase_eye_clear(eye);
            break;
        }
    }
    const struct eye_detail_log *d = &live->detail;
    if (d->status != EYE_DETAIL_OK || d->sequence == eye->history.previous.view) return;
    const uint64_t sampled = d->view_seen_ns / 1000000;
    if (sampled < eye->host_ms || sampled - eye->host_ms >= AF_TRIAL_LIFE_MS ||
        !d->tight.usable || d->tight.mean_q8 < 12u * 256u || d->tight.ratio_q10 > 4096u) {
        phase_eye_clear(eye);
        return;
    }
    struct af_eye_contrast_sample point = {
        .frame = live->af.af_frame, .view = d->sequence, .tick = eye->tick + (uint32_t)(sampled - eye->host_ms),
        .phase = live->af.phase_result, .position = live->af.position,
        .mean = d->tight.mean_q8, .ratio = d->tight.ratio_q10,
        .fine = d->tight.near_energy > d->tight.floor_energy ? d->tight.near_energy - d->tight.floor_energy : 0,
        .repeat = d->quiet_views >= 2 ? d->tight_repeat_q10 : 0,
        .y_max = live->af.knee_y_max, .y_min = live->af.knee_y_min,
    };
    memcpy(point.area, live->af.area, sizeof point.area);
    const struct af_eye_contrast_advice hint = eye_contrast_observe(&eye->history, &point);
#ifndef NXL_AF_NORMAL
    ++eye->matched[hint.result];
#endif
    phase_eye_publish(eye, &hint);
}

static void phase_eye_close(struct phase_eye_capture *eye, const struct phase_capture *capture)
{
#ifdef NXL_AF_NORMAL
    (void)capture;
#else
    uint32_t counts[2];
    printf("# eye_contrast_input=%s\n# eye_contrast_samples=%u\n# eye_contrast_stable_evidence=%u\n"
           "# eye_contrast_drop_evidence=%u\n", eye->shared ? "BOUND" : "UNAVAILABLE",
           eye->matched[0] + eye->matched[1] + eye->matched[2], eye->matched[1], eye->matched[2]);
    if (af_guarded_words(capture->view.data + offsetof(struct af_trial_shared, phase_eye_contrast.extended),
                         counts, 2))
        printf("# phase_hold_extended=%u\n# phase_hold_contrast_released=%u\n", counts[0], counts[1]);
    else puts("# phase_hold_contrast_counts=UNREADABLE");
#endif
    if (eye->mapping) {
        phase_eye_clear(eye);
        munmap(eye->mapping, 4096);
    }
}
