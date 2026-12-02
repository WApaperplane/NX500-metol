/* NX500 1.12, short passive AF capture. All sampled addresses are stock RAM. */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include <fcntl.h>
#include <inttypes.h>
#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include "allocator_fresh_read.h"
#include "af_phase_inputs.h"

enum { GAF_PAGE = 0x81550000u, GAF_OFFSET = 0x408, GAF_BYTES = 0x3000,
       AF_STATS_PAGE = 0x816d4000u, AF_STATS_BYTES = 0x1000,
       LENS_GUARD = 0x1ec, LENS_TYPE = 0x80624ed0u, RING_HEAD = 0x410,
       RING_TYPE = 0x80625da8u, HALF_SHUTTER = 125,
#ifdef NXL_AF_DARK_COMPARE
       WAIT_MS = 90000, HOLD_MS = 1700, CAPTURE_MS = 10000, PRE_ROLL_MS = 6000, PERIOD_MS = 40,
       REFERENCE_MS = 2500, TRIALS = 9, MAX_MS = 230000, MAX_ROWS = MAX_MS / PERIOD_MS + 2 };
#elif defined(NXL_AF_STATIONARY_TRACE)
       PERIOD_MS = 40, ARM_MS = 90000, CAPTURE_MS = 28000, PRE_ROLL_MS = 18000,
       REFERENCE_MS = 2500, MAX_MS = ARM_MS + CAPTURE_MS, MAX_ROWS = MAX_MS / PERIOD_MS + 2 };
#else
       WAIT_MS = 45000, HOLD_MS = 6000, CAPTURE_MS = 30000, PRE_ROLL_MS = 6000, PERIOD_MS = 40,
       REFERENCE_MS = 2500,
       MAX_MS = WAIT_MS + HOLD_MS + CAPTURE_MS, MAX_ROWS = MAX_MS / PERIOD_MS + 2 };
#endif

struct native_af {
    uint32_t face_valid, drive, stage, restart, restart_rtos_ms, face_count, face_state;
    uint32_t phase_grid, phase_result, phase_value, phase_invalid_since, defocus_count;
    uint32_t area[6];
    uint32_t position_valid, position, frame_valid, af_frame;
    uint32_t flags0, flags12, phase_use_state, program, af_ring_slot, mode60, mode64;
#ifdef NXL_AF_DARK_COMPARE
    uint32_t complete_rtos_ms, af_result_mask[2];
#endif
#ifdef NXL_AF_STATIONARY_TRACE
    uint32_t knee_y_max, knee_y_min;
#endif
};

struct row {
    uint32_t ms;
    int shutter;
    unsigned coherent;
    struct native_af af;
    unsigned phase_coherent;
    struct phase_sample phase;
};

static struct row rows[MAX_ROWS];

/* NX500 1.12 CAFLogger and its reserved AF TRACER RAM from the camera boot log. */
enum { TRACE_OBJECT = 0x29c, TRACE_VTABLE = 0x80625940u, TRACE_MAGIC = 0xa3a3a3a3u,
       TRACE_PAGE = 0xbe6f9000u, TRACE_OFFSET = 0xe40, TRACE_BYTES = 0x400000,
       TRACE_MAP_BYTES = TRACE_BYTES + 4096, TRACE_HEADER_BYTES = 16, TRACE_TEXT_TYPE = 9,
#ifdef NXL_AF_FOLLOW_MOTION
       TRACE_WINDOW_BYTES = 32768, TRACE_WINDOW_LIMIT = 448, TRACE_RECORD_LIMIT = 256 };
#else
       TRACE_WINDOW_BYTES = 16384,
#ifdef NXL_AF_FOLLOW_DRIVE
       TRACE_WINDOW_LIMIT = 256, TRACE_RECORD_LIMIT = 192 };
#elif defined(NXL_AF_FOLLOW_FIX)
       TRACE_WINDOW_LIMIT = 180, TRACE_RECORD_LIMIT = 192 };
#else
       TRACE_WINDOW_LIMIT = 96, TRACE_RECORD_LIMIT = 128 };
#endif
#endif

#include "af_phase_trace.h"
#ifdef NXL_AF_FOLLOW_DRIVE
#include "af_drive_trace.h"
#endif

static const char *const restart_sources[] = {
    "proIDSPafInitialMainJudgeOnly",
    "proIDSPafInitialMainCalculation",
    "findSmallTrackingSubject",
};

struct restart_record {
    uint32_t tick, offset, seen_ms;
    unsigned source;
};

static struct {
    const volatile unsigned char *mapping;
    unsigned descriptor_at_start, attempts, windows, bad_descriptor, map_failures;
    unsigned empty, unreadable, cursor_changed_during_read, trimmed, limited, dropped;
    unsigned count;
    struct restart_record records[TRACE_RECORD_LIMIT];
} trace;

static uint32_t trace_words[TRACE_WINDOW_BYTES / sizeof(uint32_t)];

static int trace_cursor(const volatile unsigned char *stats, uint32_t *cursor)
{
    const volatile unsigned char *object = stats + TRACE_OBJECT;
    uint32_t descriptor[4], header[5];
    if (!af_guarded_words(object, descriptor, 4) || descriptor[0] != TRACE_VTABLE ||
        descriptor[1] != TRACE_PAGE + TRACE_OFFSET || descriptor[2] != TRACE_BYTES ||
        descriptor[3] >= TRACE_BYTES || (descriptor[3] & 3) ||
        !af_guarded_words(object + 0x134, header, 5) || header[0] != TRACE_MAGIC ||
        header[4] != TRACE_HEADER_BYTES)
        return 0;
    *cursor = descriptor[3];
    return 1;
}

/* The producer pads to four bytes. A record aligned exactly to a word has no NUL. */
__attribute__((noinline)) static void collect_restarts(const uint32_t *words, unsigned bytes,
                                                       uint32_t offset, uint32_t ms, uint32_t floor)
{
    static const char prefix[] = "++++++ POST AF RESTART FROM (";
    for (unsigned at = 0; at + TRACE_HEADER_BYTES <= bytes; at += 4) {
        const uint32_t *record = words + at / 4;
        unsigned length = record[1] >> 16;
        uint32_t tick = record[2];
        if (record[0] != TRACE_MAGIC || (record[1] & 0xffff) != TRACE_TEXT_TYPE ||
            tick < 1000 || tick < floor || length > bytes - at - TRACE_HEADER_BYTES ||
            length < sizeof prefix || (length & 3))
            continue;
        const char *message = (const char *)(record + TRACE_HEADER_BYTES / 4);
        if (memcmp(message, prefix, sizeof prefix - 1)) continue;
        for (unsigned source = 0; source < sizeof restart_sources / sizeof restart_sources[0]; ++source) {
            const char *name = restart_sources[source];
            unsigned end = sizeof prefix - 1 + strlen(name);
            if (length != ((end + 4) & ~3u) || message[end] != ')' ||
                memcmp(message + sizeof prefix - 1, name, end - (sizeof prefix - 1)))
                continue;
            int valid = 1;
            for (unsigned pad = end + 1; pad < length; ++pad) valid &= message[pad] == '\0';
            if (!valid) break;
            unsigned previous = 0;
            for (; previous < trace.count; ++previous) {
                const struct restart_record *old = &trace.records[previous];
                if (old->offset == offset + at && old->tick == tick && old->source == source) break;
            }
            if (previous != trace.count) break;
            if (trace.count == TRACE_RECORD_LIMIT) ++trace.dropped;
            else trace.records[trace.count++] = (struct restart_record){tick, offset + at, ms, source};
            break;
        }
    }
}

__attribute__((noinline)) static void sample_trace(int fd, const volatile unsigned char *stats,
                                                   uint32_t ms, uint32_t floor)
{
    if (trace.attempts == TRACE_WINDOW_LIMIT) { ++trace.limited; return; }
    ++trace.attempts;
    uint32_t cursor, after;
    if (!trace_cursor(stats, &cursor)) { ++trace.bad_descriptor; return; }
    if (!cursor) { ++trace.empty; return; }
    if (!trace.mapping) {
        void *mapping = mmap(NULL, TRACE_MAP_BYTES, PROT_READ, MAP_SHARED, fd, (off_t)(uint64_t)TRACE_PAGE);
        if (mapping == MAP_FAILED) { ++trace.map_failures; return; }
        trace.mapping = mapping;
    }
    uint32_t start = cursor > TRACE_WINDOW_BYTES ? cursor - TRACE_WINDOW_BYTES : 0;
    const volatile unsigned char *buffer = trace.mapping + TRACE_OFFSET;
    for (uint32_t at = start; at < cursor;) {
        unsigned bytes = 4096 - ((TRACE_OFFSET + at) & 4095);
        if (bytes > cursor - at) bytes = cursor - at;
        if (!af_guarded_words(buffer + at, trace_words + (at - start) / 4, bytes / 4)) {
            ++trace.unreadable;
            return;
        }
        at += bytes;
    }
    if (!trace_cursor(stats, &after)) { ++trace.bad_descriptor; return; }
    /* The writer can append past the copied extent. A rewind makes that copy ambiguous. */
    if (after < cursor || after - cursor > TRACE_WINDOW_BYTES) {
        ++trace.cursor_changed_during_read;
        return;
    }
    ++trace.windows;
    if (start) ++trace.trimmed;
    collect_restarts(trace_words, cursor - start, start, ms, floor);
#ifndef NXL_AF_FOLLOW_MOTION
    collect_phase_records(trace_words, cursor - start, start, ms, floor);
#endif
#ifdef NXL_AF_FOLLOW_DRIVE
    collect_drive_messages(trace_words, cursor - start, start, ms);
#endif
}

static void print_trace(uint32_t first_ms)
{
    printf("# trace_descriptor_at_start=%u\n# trace_attempts=%u\n# trace_windows=%u\n"
           "# trace_bad_descriptor=%u\n# trace_map_failures=%u\n# trace_empty=%u\n# trace_unreadable=%u\n"
           "# trace_cursor_changed_during_read=%u\n# trace_trimmed=%u\n# trace_limited=%u\n# trace_dropped=%u\n",
           trace.descriptor_at_start, trace.attempts, trace.windows, trace.bad_descriptor, trace.map_failures,
           trace.empty, trace.unreadable, trace.cursor_changed_during_read, trace.trimmed, trace.limited, trace.dropped);
    puts("# restart_source_columns=observed_ms\trtos_ms\ttrace_offset\tsource");
    for (unsigned i = 0; i < trace.count; ++i) {
        const struct restart_record *r = &trace.records[i];
        if (r->seen_ms >= first_ms)
            printf("# restart_source\t%u\t%u\t%u\t%s\n", r->seen_ms, r->tick, r->offset, restart_sources[r->source]);
    }
}

static int camera_matches(void)
{
    FILE *file = fopen("/etc/version.info", "r");
    if (!file) return 0;
    char version[16], model[16];
    int match = fgets(version, sizeof version, file) && fgets(model, sizeof model, file) &&
        !strcmp(version, "1.12\n") && !strcmp(model, "NX500\n");
    fclose(file);
    return match;
}

static int firmware_matches(int fd)
{
    static const uint32_t signatures[][3] = {
        {0x802f6ae0u, 0xe92d4ff0u, 0xe59f914cu}, /* Publishes the accepted AF rectangle. */
        {0x803222f4u, 0xe92d4070u, 0xe59fc0a0u}, /* Copies the selected PAF measurements. */
        {0x8033e614u, 0xe92d4ff0u, 0xe59f48f4u}, /* Native defocus and phase-invalid checks. */
        {0x803b7e20u, 0xe92d4008u, 0xe59f3070u}, /* Reads the native restart/drive state. */
        {0x80352b08u, 0xebff9ffdu, 0xe5903008u}, /* Reads the position used in the OEM AF log. */
        {0x80353f88u, 0xe5941018u, 0xe08c3008u},
        {0x802ade30u, 0xeb08bc8bu, 0xe58400ccu}, /* Publishes the native restart timestamp. */
        {0x8034ca84u, 0xe3a01009u, 0xe1a02006u}, /* Original logger's type-9 source message. */
        {0x8034c924u, 0xe0836006u, 0xe584600cu}, /* Publishes the trace cursor after copying. */
        {0x8034cdfcu, 0xe5c41110u, 0xe5842144u}, /* CAFLogger initialization. */
        {0x802f1cf0u, 0xeb012abdu, 0xe5849098u}, /* Stores the IDS algorithm in the lens singleton. */
        {0x802f5710u, 0xe1d03cb2u, 0xe92d4010u}, /* The AF decision reads the cached lens position. */
        {0x80348918u, 0xe5942124u, 0xe5943128u}, /* Loads the position and area for phase calculation. */
        {0x8033b7e0u, 0xeb005c98u, 0xe5840004u}, /* Binds the algorithm's statistics object. */
        {0x80336cecu, 0xeb000d1du, 0xe5845014u}, /* Binds the original 0x40000 property group. */
        {0x803b5494u, 0xe5943014u, 0xe7930105u}, /* Reads the original property table. */
        {0x8034b9bcu, 0xe5931aacu, 0xe0865002u}, /* Phase trace payload. */
        {0x8034c7e8u, 0xe3a0200au, 0xe3a03f4eu}, /* AF trace frame marker. */
        {0x8034c764u, 0xe1c602f0u, 0xe0839009u}, /* Stores the pulse conversion in type 0x13. */
#ifdef NXL_AF_DARK_COMPARE
        {0x802ad644u, 0xe5c43004u, 0xe5c4200cu}, /* Publishes the AF completion latch. */
        {0x802ad654u, 0xe58400d0u, 0xe59f0078u}, /* Writes its native tick. */
        {0x80321d08u, 0xe5875070u, 0xe5874074u}, /* Saves the AF region result masks. */
#endif
#ifdef NXL_AF_STATIONARY_TRACE
        {0x80334d4cu, 0xe3023a08u, 0xe24dd014u}, /* Specifies GAF knee luminance offsets. */
        {0x80334d54u, 0xe7864003u, 0xe065a004u}, /* Stores Ymax. */
        {0x80334d5cu, 0xe2833004u, 0xe7865003u}, /* Stores Ymin. */
#endif
    };
    for (unsigned i = 0; i < sizeof signatures / sizeof signatures[0]; ++i) {
        uint32_t got[2];
        if (!af_read_words(fd, signatures[i][0], got, 2) ||
            memcmp(got, signatures[i] + 1, sizeof got))
            return 0;
    }
    return 1;
}

__attribute__((noinline)) static int read_native(const volatile unsigned char *gaf,
                                                const volatile unsigned char *stats,
                                                struct native_af *out)
{
    uint32_t flags[4], stage[3], restart_fields[3], phase_inputs[9], lens[4], ring[4];
    uint32_t use_state[2], program[2];
    memset(out, 0, sizeof *out);
    if (!af_guarded_words(gaf, flags, 4) ||
        !af_guarded_words(gaf + 0x5c, stage, 3) ||
        !af_guarded_words(gaf + 0xcc, restart_fields, 3) ||
        !af_guarded_words(gaf + 0xaa8, phase_inputs, 9) ||
        !af_guarded_words(gaf + 0xae8, use_state, 2) ||
        !af_guarded_words(gaf + 0xb08, program, 2) ||
        !af_guarded_words(gaf + 0xc50, &out->defocus_count, 1) ||
        !af_guarded_words(gaf + 0x29f0, out->area, 6) ||
        !af_guarded_words(stats + LENS_GUARD, lens, 4) ||
        !af_guarded_words(stats + RING_HEAD, ring, 4))
        return 0;
    out->face_valid = !!(flags[1] & 4);
    out->drive = !!(flags[1] & 0x200);
    out->stage = stage[0] & 255;
    out->flags0 = flags[0];
    out->flags12 = flags[3];
    out->mode60 = stage[1];
    out->mode64 = stage[2];
    out->face_state = use_state[0];
    out->phase_use_state = use_state[1] & 255;
    out->phase_invalid_since = program[0];
    out->program = program[1];
    out->restart_rtos_ms = restart_fields[0];
#ifdef NXL_AF_DARK_COMPARE
    out->complete_rtos_ms = restart_fields[1];
    if (!af_guarded_words(gaf + 0x70, out->af_result_mask, 2)) return 0;
#endif
    out->restart = restart_fields[2];
    out->phase_grid = phase_inputs[0];
    out->phase_result = phase_inputs[1];
    out->phase_value = phase_inputs[2];
    out->face_count = phase_inputs[8];
    out->position_valid = (lens[0] & 1) && lens[1] == LENS_TYPE;
    if (out->position_valid)
        out->position = lens[3];
    out->frame_valid = ring[0] == RING_TYPE && ring[1] < 300 && ring[3] < 300 && ring[2] != 0;
    if (out->frame_valid) {
        out->af_frame = ring[2];
        out->af_ring_slot = ring[1];
    }
#ifdef NXL_AF_STATIONARY_TRACE
    uint32_t knee[2];
    if (!af_guarded_words(gaf + 0x2a08, knee, 2)) return 0;
    out->knee_y_max = knee[0];
    out->knee_y_min = knee[1];
#endif
    return 1;
}

static uint64_t monotonic_ms(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) return 0;
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}

static int usb_detached(void)
{
    char value = 0;
    int fd = open("/sys/class/extcon/USB/state", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    ssize_t count = read(fd, &value, 1);
    close(fd);
    return count == 1 && value == '0';
}

/* Query the key state without grabbing the input device or consuming events. */
static int shutter_device(void)
{
    static const char *const inputs[] = {"/dev/input/event0", "/dev/input/event1"};
    int selected = -1;
    for (unsigned i = 0; i < sizeof inputs / sizeof inputs[0]; ++i) {
        int fd = open(inputs[i], O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        unsigned char keys[HALF_SHUTTER / 8 + 1] = {0};
        if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys) >= 0 &&
            (keys[HALF_SHUTTER / 8] & (1u << (HALF_SHUTTER % 8)))) {
            if (selected >= 0) { close(selected); close(fd); return -1; }
            selected = fd;
        } else close(fd);
    }
    return selected;
}

static int shutter_state(int fd)
{
    unsigned char keys[HALF_SHUTTER / 8 + 1] = {0};
    if (fd < 0 || ioctl(fd, EVIOCGKEY(sizeof keys), keys) < 0) return -1;
    return !!(keys[HALF_SHUTTER / 8] & (1u << (HALF_SHUTTER % 8)));
}

struct capture_window {
    uint32_t first_press, last_release, deadline, releases;
    int previous_key;
#ifdef NXL_AF_DARK_COMPARE
    uint32_t pressed;
#endif
};

__attribute__((noinline)) static void capture_key(struct capture_window *window, uint32_t ms, int key)
{
#if defined(NXL_AF_STATIONARY_TRACE)
    if (key == 1 && window->previous_key == 0 && window->first_press == UINT32_MAX) {
        window->first_press = ms;
        window->deadline = ms + CAPTURE_MS;
    }
    if (key == 0 && window->previous_key == 1) {
        window->last_release = ms;
        ++window->releases;
    }
#elif defined(NXL_AF_DARK_COMPARE)
    if (key < 0) window->pressed = UINT32_MAX;
    if (key == 1 && window->previous_key == 0) {
        window->pressed = ms;
        if (window->first_press == UINT32_MAX) {
            window->first_press = ms;
            window->deadline = MAX_MS;
        }
    } else if (key == 0 && window->previous_key == 1 && window->pressed != UINT32_MAX) {
        if (ms - window->pressed >= HOLD_MS && window->releases < TRIALS) {
            window->last_release = ms;
            if (++window->releases == TRIALS) window->deadline = ms + CAPTURE_MS;
        }
        window->pressed = UINT32_MAX;
    }
#else
    if (key == 1 && window->previous_key != 1) {
        if (window->first_press == UINT32_MAX) {
            window->first_press = ms;
            window->deadline = ms + HOLD_MS;
        } else if (window->deadline < ms + HOLD_MS) {
            window->deadline = ms + HOLD_MS;
        }
    } else if (key == 0 && window->previous_key == 1) {
        window->last_release = ms;
        window->deadline = ms + CAPTURE_MS;
        ++window->releases;
    }
#endif
    if (window->deadline > MAX_MS) window->deadline = MAX_MS;
    window->previous_key = key;
}

static void print_rows(unsigned count, uint32_t first_ms)
{
    puts("ms\thalf_shutter\tcoherent\tface_valid\tface_count\tface_state\tx\ty\tw\th\tsource_w\tsource_h\tphase_grid\tphase_result\tphase_value\tphase_invalid_since\tdefocus_count\tstage\trestart\tdrive\tposition_valid\tposition\tframe_valid\taf_frame\trestart_rtos_ms"
         "\tflags0\tflags12\tphase_use_state\tprogram\taf_ring_slot\tmode60\tmode64\tphase_coherent\tphase_binding"
         "\tlens_cache\talgorithm_mode\tcandidate_position\tcandidate_area\tphase_only\tphase_enabled\tallow_restart\taf_mode_01\taf_mode_05\taf_mode_1c"
#ifdef NXL_AF_DARK_COMPARE
         "\tcomplete_rtos_ms\taf_result_mask_lo\taf_result_mask_hi"
#endif
#ifdef NXL_AF_STATIONARY_TRACE
         "\tknee_y_max\tknee_y_min"
#endif
         );
    for (unsigned i = 0; i < count; ++i) {
        const struct row *r = &rows[i];
        const struct native_af *s = &r->af;
        const struct phase_sample *p = &r->phase;
        if (r->ms < first_ms) continue;
        printf("%u\t%d\t%u\t%u\t%u\t%u", r->ms, r->shutter, r->coherent,
               s->face_valid, s->face_count, s->face_state);
        for (unsigned j = 0; j < 6; ++j) printf("\t%u", s->area[j]);
        printf("\t%u\t%u\t%d\t%u\t%u\t%u\t%u\t%u\t%u\t%d\t%u\t%u\t%u",
               s->phase_grid, s->phase_result, (int32_t)s->phase_value, s->phase_invalid_since,
               s->defocus_count, s->stage, s->restart, s->drive, s->position_valid,
               (int32_t)s->position, s->frame_valid, s->af_frame, s->restart_rtos_ms);
        printf("\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%d\t%u\t%u\t%u\t%u\t%u\t%u\t%u",
               s->flags0, s->flags12, s->phase_use_state, s->program, s->af_ring_slot, s->mode60, s->mode64,
               r->phase_coherent, p->bound, p->lens_cache, p->algorithm_mode, (int32_t)p->candidate_position,
               p->candidate_area, p->phase_only, p->phase_enabled, p->allow_restart, p->af_mode_01, p->af_mode_05, p->af_mode_1c);
#ifdef NXL_AF_DARK_COMPARE
        printf("\t%u\t%u\t%u", s->complete_rtos_ms, s->af_result_mask[0], s->af_result_mask[1]);
#endif
#ifdef NXL_AF_STATIONARY_TRACE
        printf("\t%u\t%u", s->knee_y_max, s->knee_y_min);
#endif
        putchar('\n');
    }
}

int main(void)
{
#ifdef NXL_AF_DARK_COMPARE
    puts("# NX500_AF_DARK_COMPARE_1");
#elif defined(NXL_AF_STATIONARY_TRACE)
    puts("# NX500_AF_STATIONARY_TRACE_1");
#else
    puts("# NX500_AF_HUNT_3");
#endif
    if (!camera_matches()) {
        puts("# result=CAMERA_MODEL_UNCONFIRMED");
        return 1;
    }
    int mem = open("/dev/mem", O_RDONLY | O_SYNC | O_CLOEXEC);
    if (mem < 0 || !firmware_matches(mem)) {
        if (mem >= 0) close(mem);
        puts("# result=FIRMWARE_OR_MEMORY_UNAVAILABLE");
        return 1;
    }
    void *gaf = mmap(NULL, GAF_BYTES, PROT_READ, MAP_SHARED, mem, GAF_PAGE);
    void *stats = mmap(NULL, AF_STATS_BYTES, PROT_READ, MAP_SHARED, mem, AF_STATS_PAGE);
    if (gaf == MAP_FAILED || stats == MAP_FAILED) {
        puts("# result=AF_RAM_MAP_FAILED");
        return 1;
    }
    int shutter = shutter_device();
    if (shutter >= 0 && shutter_state(shutter) < 0) { close(shutter); shutter = -1; }
    uint64_t start = monotonic_ms();
    if (!start) { puts("# result=CLOCK_UNAVAILABLE"); return 1; }
    struct capture_window window = {.first_press=UINT32_MAX, .last_release=UINT32_MAX,
#ifdef NXL_AF_STATIONARY_TRACE
                                    .deadline=ARM_MS,
#else
                                    .deadline=shutter >= 0 ? WAIT_MS : CAPTURE_MS,
#endif
                                    .previous_key=-1
#ifdef NXL_AF_DARK_COMPARE
                                    , .pressed=UINT32_MAX
#endif
    };
    struct phase_binding phase = {0};
    unsigned n = 0, failed = 0, coherent = 0, phase_full_rows = 0, bind_attempts = 0, key_errors = 0;
    unsigned reference_reads = 0;
    uint32_t next_bind_ms = 0, elapsed_ms = 0, last_reference_ms = 0;
    uint32_t trace_head, trace_floor = 0, last_restart = 0, last_restart_time = 0;
    trace.descriptor_at_start = trace_cursor(stats, &trace_head);
    struct timespec delay = {0, PERIOD_MS * 1000000L};
    int detached = 1, trace_followup = 0;
    while (n < MAX_ROWS && (detached = usb_detached())) {
        uint64_t now = monotonic_ms();
        if (now < start) break;
        elapsed_ms = (uint32_t)(now - start);
        if (elapsed_ms >= window.deadline) break;
        struct row *r = &rows[n++];
        r->ms = elapsed_ms;
        r->shutter = shutter_state(shutter);
        capture_key(&window, r->ms, r->shutter);
        if (shutter >= 0 && r->shutter < 0) ++key_errors;
        if (bind_attempts < 8 && (!phase.algorithm.data || !phase.values.data) && r->ms >= next_bind_ms) {
            bind_phase(mem, &phase);
            ++bind_attempts;
            next_bind_ms = r->ms + 1000;
        }
        struct native_af again;
        const volatile unsigned char *base = (const volatile unsigned char *)gaf + GAF_OFFSET;
        if (read_native(base, stats, &r->af)) {
            struct phase_sample after;
            read_phase(&phase, &r->phase);
            read_phase(&phase, &after);
            if (read_native(base, stats, &again)) r->coherent = !memcmp(&r->af, &again, sizeof again);
            else if (++failed >= 5) break;
            if (r->coherent) {
                r->phase_coherent = r->af.frame_valid && r->phase.bound && !memcmp(&r->phase, &after, sizeof after);
                if (r->phase_coherent && r->phase.bound == (PHASE_HAS_LENS | PHASE_HAS_ALGORITHM | PHASE_HAS_SETTINGS))
                    ++phase_full_rows;
                if (!coherent) trace_floor = r->af.restart_rtos_ms;
                else {
                    int new_restart = r->af.restart > last_restart || r->af.restart_rtos_ms != last_restart_time;
                    int reference = r->shutter == 0 && r->ms - last_reference_ms >= REFERENCE_MS;
#ifndef NXL_AF_STATIONARY_TRACE
                    reference = reference && window.last_release != UINT32_MAX;
#endif
                    if (reference) {
                        last_reference_ms = r->ms;
                        if (!new_restart && !trace_followup) ++reference_reads;
                    }
                    if (new_restart || trace_followup || reference) sample_trace(mem, stats, r->ms, trace_floor);
                    trace_followup = new_restart;
                }
                last_restart = r->af.restart;
                last_restart_time = r->af.restart_rtos_ms;
                ++coherent;
            }
        } else if (++failed >= 5) break;
        nanosleep(&delay, NULL);
    }
    if (shutter >= 0) close(shutter);
    if (trace.mapping) munmap((void *)trace.mapping, TRACE_MAP_BYTES);
    close_phase(&phase);
    close(mem);
    munmap(gaf, GAF_BYTES);
    munmap(stats, AF_STATS_BYTES);
#ifdef NXL_AF_STATIONARY_TRACE
    int complete = window.first_press != UINT32_MAX && elapsed_ms >= window.deadline && detached && failed < 5;
#else
    int complete = window.last_release != UINT32_MAX && window.previous_key == 0 &&
        elapsed_ms >= window.last_release + CAPTURE_MS && detached && failed < 5;
#endif
#ifdef NXL_AF_DARK_COMPARE
    complete = complete && window.releases == TRIALS;
#endif
    printf("# start_monotonic_ms=%" PRIu64 "\n# first_half_press_ms=%d\n# last_half_release_ms=%d\n"
           "# release_edges=%u\n# elapsed_ms=%u\n# release_window_ms=%u\n# release_window_complete=%d\n"
           "# key_errors=%u\n# phase_bind_attempts=%u\n# phase_full_rows=%u\n# phase_reference_reads=%u\n", start,
           window.first_press == UINT32_MAX ? -1 : (int)window.first_press,
           window.last_release == UINT32_MAX ? -1 : (int)window.last_release, window.releases, elapsed_ms,
           CAPTURE_MS, complete, key_errors, bind_attempts, phase_full_rows, reference_reads);
    uint32_t first = window.first_press != UINT32_MAX && window.first_press > PRE_ROLL_MS ? window.first_press - PRE_ROLL_MS : 0;
    print_rows(n, first);
    print_trace(first);
    print_phase_records(first);
    const char *result = "CAPTURED";
    if (!detached) result = "USB_ATTACHED";
    else if (failed >= 5 || !coherent) result = "AF_RAM_READ_INCOMPLETE";
    else if (shutter < 0) result = "CAPTURED_WITHOUT_SHUTTER_MARKER";
#ifdef NXL_AF_STATIONARY_TRACE
    else if (window.first_press == UINT32_MAX) result = "HALF_SHUTTER_NOT_SEEN";
    else if (!complete) result = "CAPTURE_WINDOW_PARTIAL";
#else
    else if (window.first_press == UINT32_MAX) result = "HALF_SHUTTER_NOT_SEEN";
    else if (window.last_release == UINT32_MAX) result = "HALF_SHUTTER_RELEASE_NOT_SEEN";
    else if (!complete) result = "RELEASE_WINDOW_PARTIAL";
#endif
    printf("# coherent=%u\n# read_failures=%u\n# result=%s\n", coherent, failed, result);
    return fflush(stdout) == 0 && failed < 5 && detached && coherent ? 0 : 1;
}
