#ifndef NXL_AF_LOG_PUBLISH_H
#define NXL_AF_LOG_PUBLISH_H

#include <stdbool.h>
#include <sys/stat.h>

/* Called by the writer, never by the sampler. Only complete temp reports
 * are published, after the data is synced and USB is checked again. */
static int publish_follow_file(const char *source, const char *dir, const char *leaf)
{
    (void)nice(10);
    if (!*leaf || leaf[0] == '.' || strspn(leaf, "abcdefghijklmnopqrstuvwxyz0123456789.-") != strlen(leaf) ||
        !usb_detached()) return 2;
    char tmp[96];
    int length = snprintf(tmp, sizeof tmp, ".%s.%ld.pending", leaf, (long)getpid());
    if (length < 0 || (size_t)length >= sizeof tmp) return 2;

    int dst_dir = open(dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dst_dir < 0) return 3;
    int src = open(source, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    int dst = -1;
    bool okay = false, pending = false;
    struct stat input, existing;
    if (src < 0 || fstat(src, &input) || !S_ISREG(input.st_mode) ||
        input.st_size < 0 || input.st_size > 1024 * 1024 ||
        fstatat(dst_dir, leaf, &existing, AT_SYMLINK_NOFOLLOW) == 0 || errno != ENOENT) goto done;
    dst = openat(dst_dir, tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (dst < 0) goto done;
    pending = true;

    off_t total = 0;
    char bytes[4096];
    for (;;) {
        ssize_t size = read(src, bytes, sizeof bytes);
        if (size < 0 && errno == EINTR) continue;
        if (size <= 0) {
            if (size < 0 || total != input.st_size) goto done;
            break;
        }
        total += size;
        if (total > input.st_size) goto done;
        for (ssize_t offset = 0; offset < size;) {
            ssize_t written = write(dst, bytes + offset, (size_t)(size - offset));
            if (written < 0 && errno == EINTR) continue;
            if (written <= 0) goto done;
            offset += written;
        }
    }
    if (fsync(dst) || !usb_detached() ||
        fstatat(dst_dir, leaf, &existing, AT_SYMLINK_NOFOLLOW) == 0 || errno != ENOENT ||
        renameat(dst_dir, tmp, dst_dir, leaf)) goto done;
    pending = false;
    okay = fsync(dst_dir) == 0 || ((errno == EINVAL || errno == EOPNOTSUPP) && syncfs(dst_dir) == 0);

done:
    if (pending && usb_detached()) (void)unlinkat(dst_dir, tmp, 0);
    if (dst >= 0 && close(dst)) okay = false;
    if (src >= 0) close(src);
    close(dst_dir);
    return okay ? 0 : 4;
}

#endif
