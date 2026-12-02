/* Included after the original contrast reader's RAM and record definitions. */

enum { EYE_DETAIL_COPY_NS = 8000000, EYE_DETAIL_CACHE_NS = 40000000, EYE_DETAIL_MAX_GAP_NS = 110000000 };

struct eye_detail_copy {
    struct view window;
    uint8_t pixels[EYE_DETAIL_EDGE * EYE_DETAIL_EDGE];
};

struct eye_detail_reader {
    struct frame_reader view;
    struct eye_detail_log last;
    uint32_t last_area[6], last_position, last_stage;
    uint32_t last_mode[2];
    uint8_t last_pixels[EYE_DETAIL_EDGE * EYE_DETAIL_EDGE];
    unsigned samples, rejected;
};

static uint64_t detail_monotonic_ns(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now)) return 0;
    return (uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec;
}

static bool eye_position_near(unsigned left, unsigned right)
{
    return (left > right ? left - right : right - left) <= 2;
}

static bool eye_window(const struct current *live, struct view *eye, struct view *outer)
{
    static const uint32_t verified_crop[] = {20, 1444, 32, 2160};
    const struct native_af *af = &live->af;
    const uint32_t *a = af->area;
    if (!af->face_valid || af->face_count != 1 || !live->geometry.valid || !live->geometry.crop_valid ||
        live->selected_count != 1 || live->area_count != 1 || af->drive || !af->position_valid ||
        ((live->shutter != 0 || af->stage != 2) && (live->shutter != 1 || af->stage != 3)) ||
        memcmp(live->geometry.frame_crop, verified_crop, sizeof verified_crop) ||
        live->geometry.window[0] != 5 || live->geometry.window[1] != 3 ||
        a[4] != VIEW_W || a[5] != VIEW_H || a[2] < 18 || a[3] < 18 || a[2] > 32 || a[3] > 32 ||
        a[0] > VIEW_W - a[2] || a[1] > VIEW_H - a[3])
        return false;

    *eye = (struct view){(int)a[0], (int)a[1], (int)a[2], (int)a[3]};
    const int pad_x = eye->w / 4, pad_y = eye->h / 4;
    const int right = eye->x + eye->w + pad_x, bottom = eye->y + eye->h + pad_y;
    outer->x = eye->x >= pad_x ? eye->x - pad_x : 0;
    outer->y = eye->y >= pad_y ? eye->y - pad_y : 0;
    outer->w = (right <= VIEW_W ? right : VIEW_W) - outer->x;
    outer->h = (bottom <= VIEW_H ? bottom : VIEW_H) - outer->y;
    return true;
}

static void copy_eye_window(void *context, const uint8_t *source, const struct frame_mark *mark)
{
    (void)mark;
    struct eye_detail_copy *copy = context;
    const struct view box = copy->window;
    for (int row = 0; row < box.h; ++row)
        memcpy(copy->pixels + row * box.w, source + (box.y + row) * VIEW_W + box.x, (size_t)box.w);
}

static bool same_eye_context(const struct native_af *first, const struct native_af *last)
{
    return last->frame_valid && first->af_frame == last->af_frame && first->af_ring_slot == last->af_ring_slot &&
           first->stage == last->stage && !last->drive && last->position_valid &&
           first->position == last->position && first->face_valid == last->face_valid &&
           first->face_count == last->face_count && first->phase_result == last->phase_result &&
           first->restart_rtos_ms == last->restart_rtos_ms && !memcmp(first->area, last->area, sizeof first->area);
}

static void detail_finalize(struct eye_detail_reader *trace, const struct current *live,
                            struct eye_detail_log *log, const struct eye_detail_copy *copy,
                            struct view eye, const struct frame_mark *mark, uint64_t start, uint64_t finish)
{
    const uint64_t prior = trace->last.view_seen_ns;
    const unsigned advance = mark->sequence - trace->last.sequence;
    bool continuous = prior && finish >= prior && finish - prior <= EYE_DETAIL_MAX_GAP_NS &&
                      advance && advance <= 3 && live->af.stage == trace->last_stage &&
                      live->af.position == trace->last_position &&
                      !memcmp(trace->last_mode, mark->mode, sizeof trace->last_mode) &&
                      !memcmp(trace->last_area, live->af.area, sizeof trace->last_area);
    const struct view out = copy->window;
    const int offset = (eye.y - out.y) * out.w + eye.x - out.x;
    const uint8_t *inner = copy->pixels + offset;
    log->status = EYE_DETAIL_OK;
    log->sequence = mark->sequence;
    log->completed = mark->completed;
    log->view_seen_ns = finish;
    log->copy_ns = finish - start;
    log->quiet_views = continuous ? trace->last.quiet_views + 1 : 1;
    log->quiet_ns = continuous ? trace->last.quiet_ns + (finish - prior) : 0;
#ifdef NXL_AF_LOCAL_STEP
    log->preceding_view_ns = continuous ? prior : 0;
#endif
    log->roi = out;
    log->tight = measure_eye_detail(inner, (unsigned)out.w, (unsigned)eye.w, (unsigned)eye.h);
    log->wide = measure_eye_detail(copy->pixels, (unsigned)out.w, (unsigned)out.w, (unsigned)out.h);
    if (continuous) {
        log->tight_repeat_q10 = eye_detail_repeatability(trace->last_pixels + offset, inner, (unsigned)out.w,
                                                       (unsigned)eye.w, (unsigned)eye.h);
        log->wide_repeat_q10 = eye_detail_repeatability(trace->last_pixels, copy->pixels, (unsigned)out.w,
                                                      (unsigned)out.w, (unsigned)out.h);
    }
    memcpy(trace->last_pixels, copy->pixels, (size_t)out.w * out.h);
    trace->last = *log;
    trace->last_position = live->af.position;
    trace->last_stage = live->af.stage;
    memcpy(trace->last_mode, mark->mode, sizeof trace->last_mode);
    memcpy(trace->last_area, live->af.area, sizeof trace->last_area);
    ++trace->samples;
}

static void detail_probe(struct eye_detail_reader *trace, const struct capture_views *views, struct current *live,
                         const struct current *previous, const uint32_t head[4], int shutter)
{
    struct eye_detail_copy copy;
    struct view eye;
    struct eye_detail_log *log = &live->detail;
    if (!eye_window(live, &eye, &copy.window)) {
        log->status = EYE_DETAIL_NO_EYE_OR_MOTION;
        trace->last = (struct eye_detail_log){0};
        return;
    }
    struct frame_mark mark;
    const uint64_t start = detail_monotonic_ns();
    enum frame_result status = reader_take(&trace->view, start, copy_eye_window, &copy, &mark, NULL);
    const uint64_t finish = detail_monotonic_ns();
    if (status == FRAME_SAME && previous->detail.status == EYE_DETAIL_OK &&
        finish >= previous->detail.view_seen_ns && finish - previous->detail.view_seen_ns <= EYE_DETAIL_CACHE_NS &&
        live->shutter == previous->shutter && same_eye_context(&previous->af, &live->af)) {
        *log = previous->detail;
        return;
    }
    log->view_status = (unsigned)status;
    log->copy_ns = finish >= start ? finish - start : 0;
    if (status != FRAME_OK) {
        log->status = EYE_DETAIL_VIEW_UNAVAILABLE;
        if (status != FRAME_SAME) trace->last = (struct eye_detail_log){0};
        ++trace->rejected;
        return;
    }
    uint32_t after[4];
    struct native_af confirm;
    if (!start || finish < start || finish - start > EYE_DETAIL_COPY_NS ||
        !read_native(views->gaf, views->stats, &confirm) || !same_eye_context(&live->af, &confirm) ||
        shutter_state(shutter) != live->shutter || !read_head(views->ring.data, after) || memcmp(head, after, sizeof after)) {
        log->status = EYE_DETAIL_AF_CHANGED;
        trace->last = (struct eye_detail_log){0};
        ++trace->rejected;
        return;
    }
    detail_finalize(trace, live, log, &copy, eye, &mark, start, finish);
}
