/* Passive readout of the NX500 1.12 contrast AF history and RAM window settings. */
#define NXL_AF_STATIONARY_TRACE 1
#define main observe_main
#include "observe.c"
#undef main
#include <errno.h>
#include <limits.h>
#include "af_log_publish.h"

#ifdef NXL_CONTRAST_EYE_DETAIL
#include <stdlib.h>
#include "../camera/frames.h"
#include "eye_detail.h"
#endif

#ifdef NXL_AF_PHASE_HOLD_CONTRAST
#define CONTRAST_FORMAT "NXL_AF_PHASE_HOLD_03"
#elif defined(NXL_AF_PHASE_HOLD)
#define CONTRAST_FORMAT "NXL_AF_PHASE_HOLD_02"
#elif defined(NXL_AF_PHASE_TRACE)
#define CONTRAST_FORMAT "NXL_AF_PHASE_TRACE_01"
#elif defined(NXL_CONTRAST_EYE_DETAIL)
#ifdef NXL_AF_LOCAL_STEP
#define CONTRAST_FORMAT "NXL_AF_LOCAL_STEP_01"
#else
#define CONTRAST_FORMAT "NXL_AF_CONTRAST_03"
#endif
#elif defined(NXL_CONTRAST_SEGMENTED)
#define CONTRAST_FORMAT "NXL_AF_CONTRAST_02"
#else
#define CONTRAST_FORMAT "NXL_AF_CONTRAST_01"
#endif

enum {
    CAF_GUARD = 0x81561198u, CAF_TYPE = 0x805db778u,
    CAF_GEOMETRY = 4 + 0x6d4, CAF_SWITCHES = 4 + 0x82c,
    CAF_GEOMETRY_WORDS = 42, AREA_TYPE = 0x80624950u,
    RING_SLOTS = 300, SLOT_BYTES = 0x9f0, RECORD_WORDS = 0x400 / 4,
    RECORDS_PER_POLL = 4, AREAS = 35, POLL_MS = 20, CAPTURE_LIMIT_MS = 65000,
    FIRST_SEGMENT_MS = 2000, SEGMENT_MS = 5000, MAX_SEGMENT_ROWS = 240,
};

struct geometry {
    uint32_t af_area[4]; /* Signed x,y and unsigned w,h, then columns and rows. */
    uint32_t frame_crop[4]; /* From CAFDataArea slot 3: y,h,x,w. */
    uint32_t window[CAF_GEOMETRY_WORDS];
    uint32_t switches[4];
    unsigned valid, crop_valid;
};

#ifdef NXL_CONTRAST_EYE_DETAIL
enum eye_detail_status {
    EYE_DETAIL_NONE, EYE_DETAIL_OK, EYE_DETAIL_NO_EYE_OR_MOTION, EYE_DETAIL_VIEW_UNAVAILABLE, EYE_DETAIL_AF_CHANGED,
};

struct eye_detail_log {
    unsigned status, view_status, sequence, completed, quiet_views;
    unsigned tight_repeat_q10, wide_repeat_q10;
    uint64_t view_seen_ns, copy_ns, quiet_ns;
#ifdef NXL_AF_LOCAL_STEP
    uint64_t preceding_view_ns;
#endif
    struct view roi;
    struct eye_detail tight, wide;
};
#endif

struct current {
    struct native_af af;
    struct geometry geometry;
    uint32_t area_count, selected_count;
    uint64_t seen_ms;
    int shutter;
#ifdef NXL_CONTRAST_EYE_DETAIL
    struct eye_detail_log detail;
#endif
};

struct capture_views {
    struct phase_view driver, control, ring, area_object, area_table;
    const volatile unsigned char *gaf, *stats;
    int fd;
};

struct native_record {
    uint32_t frame, words[RECORD_WORDS];
};

static int contrast_firmware_matches(int fd)
{
    static const uint32_t pins[][3] = {
        {0x80352ae0u, 0xe5803004u, 0xe5801008u}, /* HS ring publication order. */
        {0x80352b60u, 0xe594300cu, 0xe28610e0u},
        {0x8035565cu, 0xe5843004u, 0xe5841008u}, /* Ordinary AF ring publication order. */
        {0x803556d8u, 0xe594300cu, 0xe59f114cu},
        {0x80354618u, 0xe593102cu, 0xe59dc024u}, /* Native history printer's IIR1 offset. */
        {0x80376884u, 0xe5870004u, 0xe59d0054u}, /* Single-area evaluation producer. */
        {0x802b9ac0u, 0xe59f1070u, 0xe3a02000u}, /* CAF driver RAM object initialization. */
        {0x802bc0b8u, 0xe2843e6du, 0xe2833004u}, /* Passes +0x6d4 to pp_caf_roi_control. */
        {0x802bbeb8u, 0xe58036f0u, 0xe58016ecu}, /* Single-area grid coordinates. */
        {0x803343fcu, 0xe284cfd3u, 0xe2843020u}, /* AF rectangle saved at +0x34c. */
        {0x80336d28u, 0xebffeda6u, 0xe584503cu}, /* Binds CAFDataArea to the AF control. */
        {0x802b7eb0u, 0xe2802e7du, 0xe58037d8u},
    };
    for (unsigned i = 0; i < sizeof pins / sizeof pins[0]; ++i) {
        uint32_t words[2];
        if (!af_read_words(fd, pins[i][0], words, 2) || memcmp(words, pins[i] + 1, sizeof words))
            return 0;
    }
    return 1;
}

static int read_head(const volatile unsigned char *ring, uint32_t head[4])
{
    return af_guarded_words(ring, head, 4) && head[0] == RING_TYPE && head[2] &&
        head[1] == head[3] && head[1] == head[2] % RING_SLOTS;
}

static void read_geometry(struct capture_views *v, struct geometry *g)
{
    const volatile unsigned char *driver = v->driver.data, *control = v->control.data;
    uint32_t driver_id[2], control_header[18], area_table[3];
    memset(g, 0, sizeof *g);
    if (!af_guarded_words(driver, driver_id, 2) || !(driver_id[0] & 1) || driver_id[1] != CAF_TYPE ||
        !af_guarded_words(control, control_header, 18) || !(control_header[0] & 1) ||
        control_header[2] != PHASE_CONTROL_TYPE ||
        !af_guarded_words(driver + CAF_GEOMETRY, g->window, CAF_GEOMETRY_WORDS) ||
        !af_guarded_words(driver + CAF_SWITCHES, g->switches, 4) ||
        !af_guarded_words(control + 8 + 0x34c, g->af_area, 4))
        return;
    g->valid = g->window[0] >= 1 && g->window[0] <= 11 && g->window[1] >= 1 && g->window[1] <= 7;
    if (phase_view_open(v->fd, &v->area_object, control_header[(8 + 0x3c) / 4], 3) &&
        af_guarded_words(v->area_object.data, area_table, 3) &&
        area_table[0] == AREA_TYPE && area_table[2] == 4 &&
        area_table[1] >= 0x81000000u && area_table[1] <= 0x93ffff70u &&
        phase_view_open(v->fd, &v->area_table, area_table[1] + 3 * 0x24, 4) &&
        af_guarded_words(v->area_table.data, g->frame_crop, 4))
        g->crop_valid = g->frame_crop[1] > 0 && g->frame_crop[1] <= 0x2000 &&
                        g->frame_crop[3] > 0 && g->frame_crop[3] <= 0x2000;
}

/* Both stock writers advance the header before copying the new slot. The slot
 * at the head is never eligible. Recheck the complete header after all reads. */
static int collect(struct capture_views *v, const uint32_t head[4], uint32_t first,
                   struct native_record records[RECORDS_PER_POLL], struct current *live)
{
    struct geometry confirm;
    uint32_t after[4], counts[2];
    if (!first || first > head[2] || head[2] - first > RECORDS_PER_POLL) return 0;
    memset(live, 0, sizeof *live);
    if (!read_native(v->gaf, v->stats, &live->af) || !live->af.frame_valid ||
        live->af.af_frame != head[2] || live->af.af_ring_slot != head[1] ||
        !af_guarded_words(v->gaf + 0xc94, counts, 2))
        return 0;
    live->selected_count = counts[0];
    live->area_count = counts[1];
    read_geometry(v, &live->geometry);
    for (uint32_t seq = first; seq < head[2]; ++seq) {
        struct native_record *record = &records[seq - first];
        unsigned index = seq % RING_SLOTS;
        record->frame = seq;
        if (!af_guarded_words(v->ring.data + index * SLOT_BYTES, record->words, RECORD_WORDS)) return 0;
    }
    read_geometry(v, &confirm);
    if (memcmp(&live->geometry, &confirm, sizeof confirm)) memset(&live->geometry, 0, sizeof live->geometry);
    return read_head(v->ring.data, after) && !memcmp(head, after, sizeof after);
}

#ifdef NXL_CONTRAST_EYE_DETAIL
#include "eye_detail_probe.h"

static bool detail_position_agrees(const struct native_record *record, const struct current *prior,
                                   const struct current *live)
{
    const uint64_t sample_ms = prior->detail.view_seen_ns / 1000000;
    return prior->detail.status == EYE_DETAIL_OK && prior->af.af_frame == record->frame &&
           sample_ms <= live->seen_ms && live->seen_ms - sample_ms <= 50 &&
           prior->geometry.valid && live->geometry.valid &&
           !memcmp(&prior->geometry, &live->geometry, sizeof prior->geometry) &&
           eye_position_near(prior->af.position, record->words[0x1c / 4]);
}

static void print_eye_detail(FILE *out, const struct eye_detail *m)
{
    fprintf(out, "%u,%u,%u,%u,%u,%u,%u,%u,%u", m->mean_q8, m->p10, m->p90, m->diagonal_mad,
            m->floor_energy, m->near_energy, m->far_energy, m->ratio_q10, m->usable);
}

static void print_detail_sample(FILE *out, const struct native_record *record, const struct current *prior,
                                const struct current *live, bool paired)
{
    if (!paired) { fputs("\t0\t\t\t\t\t\t\t\t\t\t\t\t\t", out); return; }
    const struct eye_detail_log *d = &prior->detail;
    fprintf(out, "\t%u\t%u\t%u\t%u\t%" PRIu64 "\t%" PRIu64 "\t%u\t%" PRIu64 "\t%u\t",
            d->status, d->view_status, d->sequence, d->completed, d->view_seen_ns, d->copy_ns,
            d->quiet_views, d->quiet_ns, (unsigned)detail_position_agrees(record, prior, live));
    if (d->status != EYE_DETAIL_OK) { fputs("\t\t\t\t", out); return; }
    fprintf(out, "%d,%d,%d,%d\t", d->roi.x, d->roi.y, d->roi.w, d->roi.h);
    print_eye_detail(out, &d->tight);
    fputc('\t', out);
    print_eye_detail(out, &d->wide);
    fprintf(out, "\t%u\t%u", d->tight_repeat_q10, d->wide_repeat_q10);
}
#endif

static void print_words(FILE *out, const uint32_t *words, unsigned count, unsigned stride)
{
    for (unsigned i = 0; i < count; ++i) fprintf(out, "%s%" PRIu32, i ? "," : "", words[i * stride]);
}

static void print_header(FILE *out)
{
    fputs("epoch\tframe\tcommit_seen_ms\trecord_position\trecord_state\trecord_arg\trecord_flags\trecord_mode\tpaired"
          "\tmeta_seen_ms\thalf_shutter\tstage\tphase\ttarget\tposition_valid\tlive_position\tdrive"
          "\trestart_tick\tface_valid\tfaces\tselected_areas\teye_xywh_srcwh\tarea_count\troi_stable\tdriver_valid"
          "\tframe_crop_valid\taf_area_regs\tframe_crop_yhxw\tcaf_roi_words\tcaf_enable_words\tiir1\tiir2\tfir3\tluma_packed"
#ifdef NXL_CONTRAST_EYE_DETAIL
          "\teye_detail_status\tview_status\tview_seq\tview_completed\tview_seen_ns\tview_read_ns\tview_quiet_count"
          "\tview_quiet_ns\teye_detail_pos_agrees\teye_detail_rect\teye_detail_inner\teye_detail_outer"
          "\teye_detail_inner_repeat_q10\teye_detail_outer_repeat_q10"
#endif
          "\n",
          out);
}

static void print_record(FILE *out, const struct native_record *r, const struct current *prior,
                         const struct current *live, uint32_t epoch)
{
    const uint32_t *data = r->words;
    const struct geometry *g = &prior->geometry;
    unsigned paired = prior->af.frame_valid && prior->af.af_frame == r->frame;
    unsigned roi_stable = paired && g->valid && live->geometry.valid && !memcmp(g, &live->geometry, sizeof *g);
    fprintf(out, "%u\t%u\t%" PRIu64 "\t%u\t%u\t%u\t%u\t%u\t%u", epoch, r->frame, live->seen_ms,
            data[0x1c / 4], data[0x18 / 4], data[0x20 / 4], data[0x14 / 4], data[0x24 / 4], paired);
    if (paired) {
        const struct native_af *af = &prior->af;
        fprintf(out, "\t%" PRIu64 "\t%d\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t",
                prior->seen_ms, prior->shutter, af->stage, af->phase_result, af->phase_value,
                af->position_valid, af->position, af->drive, af->restart_rtos_ms, af->face_valid, af->face_count,
                prior->selected_count);
        print_words(out, af->area, 6, 1);
        fprintf(out, "\t%u\t%u\t%u\t%u\t", prior->area_count, roi_stable, g->valid, g->crop_valid);
        print_words(out, g->af_area, 4, 1);
        fputc('\t', out); print_words(out, g->frame_crop, 4, 1);
        fputc('\t', out); print_words(out, g->window, CAF_GEOMETRY_WORDS, 1);
        fputc('\t', out); print_words(out, g->switches, 4, 1);
    } else {
        for (unsigned i = 0; i < 21; ++i) fputc('\t', out);
    }
    fputc('\t', out); print_words(out, data + 0x2c / 4, AREAS, 6); /* IIR1. */
    fputc('\t', out); print_words(out, data + 0x30 / 4, AREAS, 6); /* IIR2. */
    fputc('\t', out); print_words(out, data + 0x3c / 4, AREAS, 6); /* FIR3. */
    fputc('\t', out); print_words(out, data + 0x374 / 4, AREAS, 1); /* Per-area packed luminance. */
#ifdef NXL_CONTRAST_EYE_DETAIL
    print_detail_sample(out, r, prior, live, paired);
#endif
    fputc('\n', out);
}

#ifdef NXL_AF_PHASE_TRACE
#include "af_phase_trace_capture.h"
#endif

#ifndef NXL_AF_NORMAL
struct contrast_spool {
    const char *directory;
    FILE *file;
    char pending[PATH_MAX];
    uint64_t opened_ms;
    unsigned segments, rows;
};

static int open_contrast_segment(struct contrast_spool *spool, uint64_t start, uint64_t now)
{
    spool->opened_ms = now;
    spool->rows = 0;
    if (spool->directory) {
        int n = snprintf(spool->pending, sizeof spool->pending, "%s/.contrast-current", spool->directory);
        if (n < 0 || (size_t)n >= sizeof spool->pending) return 0;
        spool->file = fopen(spool->pending, "wx");
        if (!spool->file) return 0;
        fprintf(spool->file, "# format=%s\n# start_monotonic_ms=%" PRIu64 "\n# segment=%u\n",
                CONTRAST_FORMAT, start, spool->segments + 1);
#ifdef NXL_CONTRAST_EYE_DETAIL
        fputs("# eye_detail_order=mean_q8,p10,p90,diagonal_mad,floor_energy,near_energy,far_energy,ratio_q10,usable\n"
              "# eye_detail_pair=monotonic_clock_and_lens_position_not_frame_identity\n", spool->file);
#endif
#ifdef NXL_AF_PHASE_TRACE
        fputs(phase_columns, spool->file);
#endif
    } else spool->file = stdout;
    print_header(spool->file);
    return 1;
}

static int close_contrast_segment(struct contrast_spool *spool, uint64_t elapsed, unsigned frames)
{
    if (!spool->file || !spool->directory) return 1;
    const unsigned next = spool->segments + 1;
    FILE *out = spool->file;
    spool->file = NULL;
    fprintf(out, "# frames_through=%u\n# sampled_through_ms=%" PRIu64 "\n# segment_end=%u\n",
            frames, elapsed, next);
    int written = !ferror(out);
    if (fclose(out)) written = 0;
    char file[PATH_MAX];
    int n = snprintf(file, sizeof file, "%s/contrast-%04u.tsv", spool->directory, next);
    if (!written || n < 0 || (size_t)n >= sizeof file || rename(spool->pending, file)) return 0;
    spool->segments = next;
    return 1;
}

static sig_atomic_t volatile stop_capture;
static void capture_signal(int ignored) { (void)ignored; stop_capture = 1; }

#ifndef NXL_CONTRAST_REPLAY
#ifdef NXL_AF_LOCAL_STEP
#include "af_local_capture.h"
#endif
#ifdef NXL_AF_PHASE_HOLD_CONTRAST
#include "af_phase_eye_capture.h"
#endif
static int capture(const char *directory
#ifdef NXL_CONTRAST_EYE_DETAIL
                   , unsigned camera_pid, uint64_t birth
#endif
#if defined(NXL_AF_LOCAL_STEP) || defined(NXL_AF_PHASE_TRACE)
                   , const char *lease
#endif
)
{
    if (!camera_matches()) { puts("# end_reason=VERSION_MISMATCH"); return 2; }
    int fd = open("/dev/mem", O_RDONLY | O_SYNC | O_CLOEXEC);
    if (fd < 0 || !firmware_matches(fd) || !contrast_firmware_matches(fd)) {
        puts("# end_reason=STOCK_READBACK_UNAVAILABLE");
        return 3;
    }
    struct capture_views v = {.fd = fd};
    struct phase_view gaf = {0}, stats = {0};
    if (!phase_view_open(fd, &gaf, GAF_PAGE, GAF_BYTES / 4) ||
        !phase_view_open(fd, &stats, AF_STATS_PAGE, AF_STATS_BYTES / 4) ||
        !phase_view_open(fd, &v.ring, PHASE_STATISTICS, (RING_SLOTS * SLOT_BYTES) / 4) ||
        !phase_view_open(fd, &v.driver, CAF_GUARD, (CAF_SWITCHES + 16) / 4) ||
        !phase_view_open(fd, &v.control, PHASE_CONTROL_GUARD, (8 + 0x34c + 16) / 4)) {
        puts("# end_reason=RAM_MAP_FAILED");
        return 4;
    }
    v.gaf = gaf.data + GAF_OFFSET;
    v.stats = stats.data;
#ifdef NXL_CONTRAST_EYE_DETAIL
    struct eye_detail_reader eye_reader = {0};
    unsigned detail_paired = 0;
    const bool eye_ready = reader_open(&eye_reader.view, camera_pid, birth);
#ifndef NXL_AF_PHASE_HOLD_CONTRAST
    if (!eye_ready) {
        puts("# end_reason=EYE_DETAIL_VIEW_IDENTITY_UNAVAILABLE");
        return 4;
    }
#endif
#endif
    signal(SIGTERM, capture_signal);
    signal(SIGINT, capture_signal);
    signal(SIGHUP, capture_signal);
    errno = 0;
    int priority = nice(5);
    printf("# nice=%d\n# nice_error=%d\n", priority, errno);
    int shutter = shutter_device();
    const uint64_t start = monotonic_ms();
    if (!start) { puts("# end_reason=MONOTONIC_CLOCK_UNAVAILABLE"); return 4; }
#ifdef NXL_AF_LOCAL_STEP
    struct local_writer writer = {0};
    if (!local_writer_open(&writer, lease, fd)) { puts("# end_reason=LOCAL_LEASE_UNAVAILABLE"); return 4; }
#endif
#ifdef NXL_AF_PHASE_TRACE
    struct phase_capture phases = {0};
    if (!phase_capture_open(&phases, lease, fd)) { puts("# end_reason=PHASE_LEASE_UNAVAILABLE"); return 4; }
#ifdef NXL_AF_PHASE_HOLD_CONTRAST
    struct phase_eye_capture eye_contrast = {0};
    if (eye_ready) phase_eye_open(&eye_contrast, &phases);
#endif
#endif
    printf("# start_monotonic_ms=%" PRIu64 "\n", start);
    struct contrast_spool spool = {.directory = directory};
    if (!open_contrast_segment(&spool, start, start)) { puts("# end_reason=SPOOL_OPEN_FAILED"); return 4; }
    struct current previous = {0};
    uint32_t next = 0, epoch = 0, lost = 0, discarded = 0, count = 0, paired = 0;
    const struct timespec pause = {0, POLL_MS * 1000000L};
    const char *reason = "WINDOW_COMPLETE";
    struct timespec cpu = {0};
    for (;;) {
        const uint64_t now = monotonic_ms();
        if (!now || now < start) { reason = "MONOTONIC_CLOCK_UNAVAILABLE"; break; }
        if (now - start >= CAPTURE_LIMIT_MS) break;
        if (stop_capture) { reason = directory ? "OBSERVER_STOPPED" : "FOLLOW_ENDED_EARLY"; break; }
        if (!usb_detached()) { reason = "USB_ATTACHED_OR_UNREADABLE"; break; }
        if (!spool.file && !open_contrast_segment(&spool, start, now)) { reason = "SPOOL_OPEN_FAILED"; break; }
#ifdef NXL_AF_PHASE_TRACE
        phase_drain(&phases, spool.file);
#endif
        uint32_t head[4];
        struct current live;
        struct native_record records[RECORDS_PER_POLL];
        if (read_head(v.ring.data, head)) {
            if (!next || head[2] < next) {
                if (next) ++epoch;
                next = head[2];
                memset(&previous, 0, sizeof previous);
#ifdef NXL_CONTRAST_EYE_DETAIL
                eye_reader.last = (struct eye_detail_log){0};
#endif
#ifdef NXL_AF_LOCAL_STEP
                local_clear(&writer, 0);
#endif
#ifdef NXL_AF_PHASE_HOLD_CONTRAST
                phase_eye_clear(&eye_contrast);
#endif
            }
            uint32_t gap = head[2] - next;
            uint32_t first = gap > RECORDS_PER_POLL ? head[2] - RECORDS_PER_POLL : next;
            if (collect(&v, head, first, records, &live)) {
                live.seen_ms = monotonic_ms();
                live.shutter = shutter_state(shutter);
#ifdef NXL_CONTRAST_EYE_DETAIL
                for (uint32_t i = first; eye_reader.last.view_seen_ns && i < head[2]; ++i) {
                    if (!eye_position_near(eye_reader.last_position, records[i - first].words[0x1c / 4]))
                        eye_reader.last = (struct eye_detail_log){0};
                }
                if (eye_ready) detail_probe(&eye_reader, &v, &live, &previous, head, shutter);
#endif
#ifdef NXL_AF_PHASE_HOLD_CONTRAST
                phase_eye_observe(&eye_contrast, &live, records, head[2] - first);
#endif
#ifdef NXL_AF_LOCAL_STEP
                local_observe(&writer, &live, records, gap < RECORDS_PER_POLL ? gap : RECORDS_PER_POLL);
                local_note(&writer, spool.file, live.seen_ms);
#endif
                lost += first - next;
                for (uint32_t i = first; i < head[2]; ++i) {
                    print_record(spool.file, &records[i - first], &previous, &live, epoch);
#ifdef NXL_CONTRAST_EYE_DETAIL
                    if (detail_position_agrees(&records[i - first], &previous, &live)) ++detail_paired;
#endif
                    ++spool.rows;
                    ++count;
                    paired += previous.af.frame_valid && previous.af.af_frame == i;
                }
                next = head[2];
                previous = live;
            } else ++discarded;
        } else ++discarded;
        if (ferror(spool.file)) { reason = "SPOOL_WRITE_FAILED"; break; }
        const unsigned segment_ms = spool.segments ? SEGMENT_MS : FIRST_SEGMENT_MS;
        if (directory && (spool.rows >= MAX_SEGMENT_ROWS || now - spool.opened_ms >= segment_ms) &&
            !close_contrast_segment(&spool, now - start, count)) { reason = "SPOOL_WRITE_FAILED"; break; }
        nanosleep(&pause, NULL);
    }
    const uint64_t ended = monotonic_ms();
    const uint64_t elapsed = ended >= start ? ended - start : 0;
    if (!close_contrast_segment(&spool, elapsed, count)) reason = "SPOOL_WRITE_FAILED";
#ifdef NXL_AF_LOCAL_STEP
    local_writer_close(&writer);
#endif
    if (directory && !count && !strcmp(reason, "WINDOW_COMPLETE")) reason = "NO_COMPLETED_AF_RECORDS";
#ifdef NXL_AF_PHASE_TRACE
    if (!phases.written && !strcmp(reason, "WINDOW_COMPLETE")) reason = "NO_PHASE_PUBLICATIONS";
#ifdef NXL_AF_PHASE_HOLD_CONTRAST
    phase_eye_close(&eye_contrast, &phases);
#endif
    phase_capture_close(&phases);
#endif
#ifdef NXL_CONTRAST_EYE_DETAIL
#ifndef NXL_AF_PHASE_HOLD_CONTRAST
    if (!detail_paired && !strcmp(reason, "WINDOW_COMPLETE")) reason = "NO_PAIRED_EYE_DETAIL_SAMPLES";
#endif
    printf("# eye_detail_view_samples=%u\n# eye_detail_paired=%u\n# eye_detail_rejected=%u\n",
           eye_reader.samples, detail_paired, eye_reader.rejected);
    if (eye_ready) reader_close(&eye_reader.view);
#endif
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &cpu);
    printf("# end_reason=%s\n# elapsed_ms=%" PRIu64 "\n# frames=%u\n# paired_frames=%u\n"
           "# skipped_frames=%u\n# discarded_polls=%u\n# frame_resets=%u\n# cpu_ms=%" PRIu64 "\n",
           reason, elapsed, count, paired, lost, discarded, epoch,
           (uint64_t)cpu.tv_sec * 1000 + (uint64_t)cpu.tv_nsec / 1000000);
    if (directory) printf("# segments=%u\n", spool.segments);
    if (shutter >= 0) close(shutter);
    close(fd);
    return count && !strcmp(reason, "WINDOW_COMPLETE") ? 0 : 5;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--version")) {
        puts(CONTRAST_FORMAT);
        return 0;
    }
#ifdef NXL_CONTRAST_SEGMENTED
    if (argc == 5 && !strcmp(argv[1], "--publish")) return publish_follow_file(argv[2], argv[3], argv[4]);
#ifdef NXL_CONTRAST_EYE_DETAIL
#if defined(NXL_AF_LOCAL_STEP) || defined(NXL_AF_PHASE_TRACE)
    if (argc != 5) return 1;
#else
    if (argc != 4) return 1;
#endif
    char *end;
    errno = 0;
    unsigned long pid = strtoul(argv[2], &end, 10);
    if (errno || end == argv[2] || *end || !pid || pid > INT_MAX) return 1;
    unsigned long long birth = strtoull(argv[3], &end, 10);
    if (errno || end == argv[3] || *end || !birth) return 1;
#elif defined(NXL_AF_PHASE_TRACE)
    if (argc != 3) return 1;
#else
    if (argc != 2) return 1;
#endif
    const char *directory = argv[1];
#else
    if (argc != 1) return 1;
    const char *directory = NULL;
#endif
    puts("# format=" CONTRAST_FORMAT);
    int rc = capture(directory
#ifdef NXL_CONTRAST_EYE_DETAIL
                     , (unsigned)pid, birth
#endif
#if defined(NXL_CONTRAST_EYE_DETAIL) && (defined(NXL_AF_LOCAL_STEP) || defined(NXL_AF_PHASE_TRACE))
                     , argv[4]
#elif defined(NXL_AF_PHASE_TRACE)
                     , argv[2]
#endif
    );
    printf("# result=%s\n", rc == 0 ? "CAPTURED" : rc == 5 ? "PARTIAL" : "UNAVAILABLE");
    return fflush(stdout) ? 6 : rc;
}
#else
#include "contrast_capture_fixture.inc"
#endif
#endif
