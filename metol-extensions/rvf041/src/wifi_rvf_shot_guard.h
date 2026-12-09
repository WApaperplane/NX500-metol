/* SPDX-License-Identifier: AGPL-3.0-only */
#ifndef NXL_RVF_SHOT_GUARD_H
#define NXL_RVF_SHOT_GUARD_H

#define NXL_RVF_SHOT_GUARD "/tmp/nx-lut-lite/rvf-shutter"
#define NXL_RVF_SHOT_GUARD_MS 45000u

struct nxl_rvf_shot_guard {
    uint64_t tick;
    uint32_t window, expires;
    int32_t owner;
};

static inline int nxl_rvf_shot_publish(const struct nxl_rvf_shot_guard *shot) {
    char temp[96];
    snprintf(temp, sizeof temp, NXL_RVF_SHOT_GUARD ".%ld", (long)getpid());
    int fd = open(temp, O_CREAT|O_EXCL|O_WRONLY|O_CLOEXEC|O_NOFOLLOW, 0600);
    if (fd < 0) return 0;
    int ok = write(fd, shot, sizeof *shot) == sizeof *shot;
    if (close(fd)) ok = 0;
    if (ok) ok = !rename(temp, NXL_RVF_SHOT_GUARD);
    if (!ok) unlink(temp);
    return ok;
}

static inline int nxl_rvf_shot_owns_half_press(uint32_t window, uint32_t now) {
    int fd = open(NXL_RVF_SHOT_GUARD, O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if (fd < 0) return 0;
    struct nxl_rvf_shot_guard shot = {0};
    unsigned char tail;
    int ok = read(fd, &shot, sizeof shot) == sizeof shot && !read(fd, &tail, 1);
    close(fd);
    uint32_t left = shot.expires - now;
    return ok && shot.window == window && left && left <= NXL_RVF_SHOT_GUARD_MS &&
        nxl_rvf_process(shot.owner, shot.tick, NXL_RVF_UI_SERVER);
}

#endif
