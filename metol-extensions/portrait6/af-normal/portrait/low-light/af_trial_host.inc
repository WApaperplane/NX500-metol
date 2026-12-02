static const char *af_lease_path;
static uint32_t af_lease_address, af_lease_data, af_lease_cookie;
static int af_restoring;
#ifdef NXL_AF_FOLLOW_SCAN
#include "af_scan_readback.h"
#endif
#ifdef NXL_AF_PHASE_TRACE
#include "af_phase_trace_readback.h"
#endif

static int af_arguments(const char *verb, const char *path)
{
    static const char prefix[] = "/tmp/nxl-af-dark-repair-03-";
    if (strncmp(path, prefix, sizeof prefix - 1) || strstr(path, "..")) return 0;
    af_lease_path = path;
    af_restoring = !strcmp(verb, "restore");
    if (!af_restoring) {
        struct stat st;
        return lstat(path, &st) < 0 && errno == ENOENT;
    }
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return 0;
    FILE *lease = fdopen(fd, "r");
    if (!lease) { close(fd); return 0; }
    unsigned a, data, cookie, tick;
    unsigned long long anchor;
    int ok = fscanf(lease, "NX500_AF_LEASE2 %x %x %x %u %llu", &a, &data, &cookie, &tick, &anchor) == 5;
    fclose(lease);
    if (!ok || !cookie || !af_trial_code_address(a) || !af_trial_data_address(data) || a == data ||
        anchor > ns() / 1000000u) return 0;
    af_lease_address = a;
    af_lease_data = data;
    af_lease_cookie = cookie;
    return 1;
}

static int af_save_lease(uint32_t address, uint32_t data, uint32_t cookie, uint32_t tick, uint64_t host_ms)
{
    if (!af_trial_code_address(address) || !af_trial_data_address(data) || address == data ||
        cookie != nonce || !section_kind(address) || section_kind(data) != 1) return 0;
    int fd = open(af_lease_path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return 0;
    int ok = dprintf(fd, "NX500_AF_LEASE2 %08x %08x %08x %u %llu\n", address, data, cookie, tick,
                     (unsigned long long)host_ms) > 0;
    if (close(fd)) ok = 0;
    return ok;
}

static int af_pin_rtos(void)
{
    for (unsigned i = 0; i < sizeof af_trial_stock / sizeof *af_trial_stock; ++i) {
        uint32_t address = af_trial_stock[i][0], word;
        uint32_t alternative = af_restoring ? af_patch_word(address, af_lease_address) : 0;
        if (!af_read_words(devfd, address, &word, 1) ||
            (word != af_trial_stock[i][1] && (!alternative || word != alternative))) return 0;
    }
    return 1;
}

static int af_readback(unsigned operation)
{
    uint32_t word, calculate, target, calc_target, link, lease[4];
    uint32_t address = receipt.before, data = receipt.reserved[0];
    if (!af_trial_code_address(address) || !af_trial_data_address(data) || address == data ||
        !section_kind(address) || section_kind(data) != 1 ||
        !af_read_words(devfd, AF_TRIAL_SITE, &word, 1) ||
        !af_read_words(devfd, AF_CALC_SITE, &calculate, 1) ||
        !af_read_words(devfd, AF_TRIAL_LITERAL, &target, 1) ||
        !af_read_words(devfd, AF_CALC_LITERAL, &calc_target, 1) ||
        !af_read_words(devfd, address + AF_TRIAL_DATA_LINK, &link, 1) || link != data ||
        !af_read_words(devfd, data, lease, 4) ||
        lease[0] != AF_TRIAL_MARK || lease[1] != receipt.after) return 0;
#ifdef NXL_AF_FOLLOW_SCAN
    if (!af_scan_readback(devfd, address, operation == VFW_APPLY)) return 0;
#endif
#ifdef NXL_AF_PHASE_TRACE
    if (receipt.writes != sizeof af_phase_trace_words / sizeof *af_phase_trace_words ||
        !af_phase_trace_readback(devfd, address, operation == VFW_APPLY) ||
#ifdef NXL_AF_NORMAL
        word != (operation == VFW_APPLY ? AF_TRIAL_INDIRECT : AF_TRIAL_STOCK) ||
        target != (operation == VFW_APPLY ? address + AF_COVER_JUDGE_OFFSET : AF_TRIAL_LITERAL_STOCK) ||
#else
        word != AF_TRIAL_STOCK || target != AF_TRIAL_LITERAL_STOCK ||
#endif
        calculate != AF_CALC_STOCK || calc_target != AF_CALC_LITERAL_STOCK) return 0;
    if (operation == VFW_APPLY) return lease[1] == nonce && !lease[3];
    return address == af_lease_address && data == af_lease_data && lease[1] == af_lease_cookie &&
        lease[3] == 1 && receipt.rollback_verified;
#else
    if (operation == VFW_APPLY)
        return lease[1] == nonce && word == (AF_TRIAL_JUDGE_ENABLED ? AF_TRIAL_INDIRECT : AF_TRIAL_STOCK) &&
            target == (AF_TRIAL_JUDGE_ENABLED ? address : AF_TRIAL_LITERAL_STOCK) &&
            calculate == AF_CALC_INDIRECT && calc_target == address + AF_CALC_OFFSET && !lease[3];
    return address == af_lease_address && data == af_lease_data && lease[1] == af_lease_cookie && lease[3] == 1 &&
        receipt.rollback_verified && word == AF_TRIAL_STOCK && calculate == AF_CALC_STOCK &&
        target == AF_TRIAL_LITERAL_STOCK && calc_target == AF_CALC_LITERAL_STOCK;
#endif
}

static void result(int ok, int state, const char *directory)
{
    (void)state;
#ifdef NXL_AF_NORMAL
    (void)ok;
    (void)directory;
#else
    if (directory && *directory) { idle_audit(directory); video_allocator_audit(directory); }
    printf("NX500_AF_RAM_REPAIR\nresult=%s\nreason=%s\nnative_status=%u\nwrites=%u\n"
           "code_block=0x%08x\nstate_block=0x%08x\n"
           "original_call_restored=%u\nbridge_memory_returned=%u\nworker_detached=%u\n",
           ok ? "OK" : "STOPPED", reason, receipt.status, receipt.writes,
           receipt.before, receipt.reserved[0],
           receipt.rollback_verified, cap_released, !tid || detached_ok);
#endif
}

