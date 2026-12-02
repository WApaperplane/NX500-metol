#ifndef NXL_AF_SCAN_READBACK_H
#define NXL_AF_SCAN_READBACK_H

/* The caller has the same guarded physical read used for the existing entries. */
static int af_scan_readback(int fd, uint32_t base, int live)
{
    for (unsigned i = 0; i < sizeof af_scan_words / sizeof *af_scan_words; ++i) {
        const uint32_t site = af_scan_words[i][0];
        const uint32_t expected = live ? af_patch_word(site, base) : af_scan_words[i][1];
        uint32_t got;
        if (!af_read_words(fd, site, &got, 1) || got != expected) return 0;
    }
    return 1;
}

#endif
