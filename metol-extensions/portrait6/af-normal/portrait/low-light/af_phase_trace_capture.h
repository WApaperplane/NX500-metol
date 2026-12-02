/* Drain completed AF publication records without writing to the RTOS lease. */
#include <stddef.h>
#include "af_trial.h"
#include "af_phase_trace_readback.h"

struct phase_capture {
    struct phase_view view;
    uint32_t cookie, tick, next, written, lost, by_route[3];
    uint64_t host_ms;
};

static bool phase_capture_ready(const struct phase_capture *capture)
{
    uint32_t header[4];
    return af_guarded_words(capture->view.data, header, 4) && header[0] == AF_TRIAL_MARK &&
           header[1] == capture->cookie && header[2] == capture->tick && !header[3];
}

static bool phase_capture_open(struct phase_capture *capture, const char *path, int fd)
{
    unsigned code = 0, data = 0;
    FILE *file = fopen(path, "r");
    if (!file) return false;
    const int loaded = fscanf(file, "NX500_AF_LEASE2 %x %x %" SCNx32 " %" SCNu32 " %" SCNu64,
                              &code, &data, &capture->cookie, &capture->tick, &capture->host_ms);
    fclose(file);
    uint32_t link, head;
    const uint64_t now = monotonic_ms();
    if (loaded != 5 || !capture->cookie || !af_trial_code_address(code) ||
        !af_trial_data_address(data) || data == code || data == code + AF_TRIAL_BYTES ||
        now < capture->host_ms ||
#ifndef NXL_AF_NORMAL
        now - capture->host_ms > 15000u ||
#endif
        !af_phase_trace_readback(fd, code, 1) ||
        !af_read_words(fd, code + AF_TRIAL_DATA_LINK, &link, 1) || link != data ||
        !phase_view_open(fd, &capture->view, data, sizeof(struct af_trial_shared) / 4) ||
        !phase_capture_ready(capture)) return false;
#ifdef NXL_AF_NORMAL
    (void)head;
    return true;
#else
    if (
        !af_guarded_words(capture->view.data + offsetof(struct af_trial_shared, phase_trace.written), &head, 1))
        return false;
    capture->next = head + 1u;
    return capture->next != 0;
#endif
}

#ifndef NXL_AF_NORMAL
static const char phase_columns[] =
    "# phase_publication_columns=seq,frame,begin_frame,rtos_ms,host_estimate_ms,update,request_tick,"
    "before_cell,before_grade,before_target,cell,grade,target,saved_cell,saved_grade,saved_target,"
    "source,source_cell,source_grade,source_target,source_marks,selector_reason,cell_count,"
    "before_position,position,before_drive,drive,stage,faces,y_max,y_min,eye_xywh_srcwh,"
    "cell_grades,selected_raw_target,saved_raw_target,route\n";

static void phase_print(FILE *out, const struct af_phase_publication *row, uint64_t ms, unsigned route)
{
    const uint32_t columns[] = {
        row->update, row->request_tick, row->before.cell, row->before.grade, row->before.target,
        row->selected.cell, row->selected.grade, row->selected.target,
        row->saved.cell, row->saved.grade, row->saved.target,
        row->source.kind, row->source.cell, row->source.grade, row->source.target, row->source.marks,
        row->reason, row->cell_count, row->before_position, row->position, !!(row->before_flags & 0x200u),
        !!(row->flags & 0x200u), row->stage, row->faces, row->y_max, row->y_min,
    };
    const char *label = route == AF_PHASE_FROM_CELL ? "CELL_GRADE_DROP" :
        route == AF_PHASE_SELECTOR_REJECT ? "SELECTOR_NO_CANDIDATE" : "UNCLASSIFIED";
    fprintf(out, "# phase_publication\t%u\t%u\t%u\t%u\t%" PRIu64, row->sequence,
            row->frame, row->begin_frame, row->tick, ms);
    for (unsigned i = 0; i < sizeof columns / sizeof columns[0]; ++i) fprintf(out, "\t%u", columns[i]);
    fputc('\t', out);
    print_words(out, row->area, 6, 1);
    fputc('\t', out);
    for (unsigned i = 0; i < AF_PHASE_CELL_COUNT; ++i)
        fprintf(out, "%s%u", i ? "," : "", (row->cell_grades[i / 4] >> ((i % 4) * 8)) & 255u);
    fprintf(out, "\t%u\t%u\t%s\n", row->selected_raw_target, row->saved_raw_target, label);
}

static void phase_drain(struct phase_capture *capture, FILE *out)
{
    if (!phase_capture_ready(capture)) return;
    const volatile unsigned char *state = capture->view.data + offsetof(struct af_trial_shared, phase_trace);
    uint32_t head;
    if (!af_guarded_words(state + offsetof(struct af_phase_trace_state, written), &head, 1) ||
        head < capture->next) return;
    if (head - capture->next >= AF_PHASE_TRACE_SLOTS) {
        const uint32_t available = head - AF_PHASE_TRACE_SLOTS + 1u;
        capture->lost += available - capture->next;
        capture->next = available;
    }
    for (; capture->next <= head; ++capture->next) {
        union {
            struct af_phase_publication row;
            uint32_t words[sizeof(struct af_phase_publication) / 4u];
        } item;
        const unsigned slot = (capture->next - 1u) & (AF_PHASE_TRACE_SLOTS - 1u);
        const volatile unsigned char *entry = state + offsetof(struct af_phase_trace_state, ring) + slot * sizeof item.row;
        uint32_t confirm;
        if (!af_guarded_words(entry, item.words, sizeof item.words / 4u) || item.row.sequence != capture->next ||
            !af_guarded_words(entry, &confirm, 1) || confirm != item.row.sequence) break;
        const uint32_t elapsed = item.row.tick - capture->tick;
        if (elapsed >= AF_TRIAL_LIFE_MS) { ++capture->lost; continue; }
        const unsigned route = af_phase_trace_route(&item.row);
        phase_print(out, &item.row, capture->host_ms + elapsed, route);
        ++capture->written;
        ++capture->by_route[route];
    }
}

static void phase_capture_close(struct phase_capture *capture)
{
    uint32_t unmatched = UINT32_MAX;
    (void)af_guarded_words(capture->view.data + offsetof(struct af_trial_shared, phase_trace.unmatched),
                           &unmatched, 1);
    printf("# phase_publications=%u\n# phase_publications_lost=%u\n# phase_unmatched_cycles=%u\n"
           "# phase_cell_grade_drop=%u\n# phase_selector_no_candidate=%u\n# phase_unclassified=%u\n",
           capture->written, capture->lost, unmatched, capture->by_route[AF_PHASE_FROM_CELL],
           capture->by_route[AF_PHASE_SELECTOR_REJECT], capture->by_route[0]);
#ifdef NXL_AF_PHASE_HOLD
    union {
        struct af_phase_hold_counts counts;
        uint32_t words[sizeof(struct af_phase_hold_counts) / 4u];
    } hold;
    if (af_guarded_words(capture->view.data + offsetof(struct af_trial_shared, phase_hold.counts),
                         hold.words, sizeof hold.words / 4u)) {
        const struct af_phase_hold_counts *c = &hold.counts;
        printf("# phase_hold_armed_eye=%u\n# phase_hold_armed_default=%u\n"
               "# phase_hold_windows_eye=%u\n# phase_hold_windows_default=%u\n"
               "# phase_hold_callbacks_eye=%u\n# phase_hold_callbacks_default=%u\n"
               "# phase_hold_released_valid=%u\n# phase_hold_expired=%u\n# phase_hold_context_changed=%u\n",
               c->armed[0], c->armed[1], c->windows[0], c->windows[1], c->callbacks[0], c->callbacks[1],
               c->valid, c->expired, c->changed);
    } else puts("# phase_hold_counts=UNREADABLE");
#endif
    if (capture->view.map) munmap(capture->view.map, capture->view.length);
}
#endif
