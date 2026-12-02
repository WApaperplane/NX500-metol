#ifndef NXL_AF_PHASE_TRACE_READBACK_H
#define NXL_AF_PHASE_TRACE_READBACK_H

static int af_phase_trace_readback(int fd, uint32_t base, int live)
{
    for (unsigned i = 0; i < sizeof af_phase_trace_words / sizeof *af_phase_trace_words; ++i) {
        const uint32_t site = af_phase_trace_words[i][0];
        const uint32_t expected = live ? af_patch_word(site, base) : af_phase_trace_words[i][1];
        uint32_t found;
        if (!af_read_words(fd, site, &found, 1) || found != expected) return 0;
    }
    return 1;
}

#endif
