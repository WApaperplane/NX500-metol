/* Bound read-only views of the NX500 1.12 lens and phase-AF objects. */
#ifndef AF_PHASE_INPUTS_H
#define AF_PHASE_INPUTS_H

enum { PHASE_LENS_GUARD = 0x81572aa0u, PHASE_LENS_TYPE = 0x805e6048u,
       PHASE_ALGORITHM_TYPE = 0x80625078u, PHASE_STATISTICS = 0x816d4410u,
       PHASE_CONTROL_GUARD = 0x816d2cd8u, PHASE_CONTROL = 0x816d2ce0u,
       PHASE_CONTROL_TYPE = 0x80624988u, PHASE_SETTINGS_TYPE = 0x80624e50u,
       PHASE_LENS_WORDS = 1 + 0xc8 / 4, PHASE_ALGORITHM_WORDS = 0x12c / 4,
       PHASE_SETTINGS_WORDS = 6, PHASE_VALUE_WORDS = 0x1d,
       PHASE_HAS_LENS = 1, PHASE_HAS_ALGORITHM = 2, PHASE_HAS_SETTINGS = 4 };

struct phase_view {
    void *map;
    const volatile unsigned char *data;
    size_t length;
    uint32_t address;
};

struct phase_binding {
    struct phase_view lens, algorithm, control, settings, values;
};

struct phase_sample {
    uint32_t bound, lens_cache, algorithm_mode, candidate_position, candidate_area;
    uint32_t phase_only, phase_enabled, allow_restart, af_mode_01, af_mode_05, af_mode_1c;
};

static int phase_view_open(int fd, struct phase_view *view, uint32_t address, unsigned words)
{
    if (view->data) return view->address == address;
    uint64_t end = (uint64_t)address + words * 4u;
    if ((address & 3u) || address < 0x81000000u || end > 0x94000000ULL) return 0;
    size_t length = ((address & 4095u) + words * 4u + 4095u) & ~4095u;
    void *map = mmap(NULL, length, PROT_READ, MAP_SHARED, fd, (off_t)(address & ~4095u));
    if (map == MAP_FAILED) return 0;
    *view = (struct phase_view){map, (const volatile unsigned char *)map + (address & 4095u), length, address};
    return 1;
}

static int phase_words(const struct phase_view *view, uint32_t *output, unsigned count)
{
    if (!view->data) return 0;
    unsigned first = (4096u - (view->address & 4095u)) / 4u;
    if (first >= count) return af_guarded_words(view->data, output, count);
    return af_guarded_words(view->data, output, first) &&
        af_guarded_words(view->data + first * 4u, output + first, count - first);
}

static int phase_lens(const struct phase_binding *binding, uint32_t data[PHASE_LENS_WORDS])
{
    return phase_words(&binding->lens, data, PHASE_LENS_WORDS) &&
        (data[0] & 1u) && data[1] == PHASE_LENS_TYPE;
}

static int phase_control(const struct phase_binding *binding, uint32_t *settings)
{
    uint32_t root[8];
    if (!phase_words(&binding->control, root, 8) || !(root[0] & 1) || root[2] != PHASE_CONTROL_TYPE)
        return 0;
    *settings = root[7]; /* CAFOEM + 0x14. */
    return 1;
}

static int phase_settings(const struct phase_binding *binding, uint32_t *values)
{
    uint32_t group[PHASE_SETTINGS_WORDS];
    if (!phase_words(&binding->settings, group, PHASE_SETTINGS_WORDS) || group[0] != PHASE_SETTINGS_TYPE ||
        group[2] != 0x25u || group[3] != 0x40000u)
        return 0;
    *values = group[5];
    return 1;
}

__attribute__((noinline)) static void bind_phase(int fd, struct phase_binding *binding)
{
    uint32_t lens[PHASE_LENS_WORDS], settings, values;
    if (phase_view_open(fd, &binding->lens, PHASE_LENS_GUARD, PHASE_LENS_WORDS) && phase_lens(binding, lens))
        phase_view_open(fd, &binding->algorithm, lens[1 + 0x98 / 4], PHASE_ALGORITHM_WORDS);
    if (phase_view_open(fd, &binding->control, PHASE_CONTROL_GUARD, 8) && phase_control(binding, &settings) &&
        phase_view_open(fd, &binding->settings, settings, PHASE_SETTINGS_WORDS) && phase_settings(binding, &values))
        phase_view_open(fd, &binding->values, values, PHASE_VALUE_WORDS);
}

__attribute__((noinline)) static void read_phase(const struct phase_binding *binding, struct phase_sample *out)
{
    uint32_t lens[PHASE_LENS_WORDS], algorithm[PHASE_ALGORITHM_WORDS], settings, values;
    memset(out, 0, sizeof *out);
    if (phase_lens(binding, lens)) {
        uint32_t cache = lens[1 + 0xc0 / 4] >> 16;
        /* The OEM getter fills a zero cache by querying the lens. Leave it unknown. */
        if (cache) {
            out->bound |= PHASE_HAS_LENS;
            out->lens_cache = cache;
        }
        if (lens[1 + 0x98 / 4] == binding->algorithm.address &&
            phase_words(&binding->algorithm, algorithm, PHASE_ALGORITHM_WORDS) &&
            algorithm[0] == PHASE_ALGORITHM_TYPE && algorithm[1] == PHASE_STATISTICS && algorithm[2] == PHASE_CONTROL) {
            out->bound |= PHASE_HAS_ALGORITHM;
            out->algorithm_mode = algorithm[0x120 / 4];
            out->candidate_position = algorithm[0x124 / 4];
            out->candidate_area = algorithm[0x128 / 4];
            out->phase_only = algorithm[0x10c / 4] & 255u;
            out->phase_enabled = (algorithm[0x10c / 4] >> 8) & 255u;
        }
    }
    uint32_t option[PHASE_VALUE_WORDS];
    if (phase_control(binding, &settings) && settings == binding->settings.address &&
        phase_settings(binding, &values) && values == binding->values.address &&
        phase_words(&binding->values, option, PHASE_VALUE_WORDS)) {
        out->bound |= PHASE_HAS_SETTINGS;
        out->allow_restart = option[3];
        out->af_mode_01 = option[1];
        out->af_mode_05 = option[5];
        out->af_mode_1c = option[0x1c];
    }
}

static void close_phase(struct phase_binding *binding)
{
    const struct phase_view *const views[] = {
        &binding->lens, &binding->algorithm, &binding->control, &binding->settings, &binding->values
    };
    for (unsigned i = 0; i < sizeof views / sizeof views[0]; ++i)
        if (views[i]->data) munmap(views[i]->map, views[i]->length);
}

#endif
