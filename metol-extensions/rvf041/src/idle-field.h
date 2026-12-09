#ifndef NX_P3_FIELD_H
#define NX_P3_FIELD_H
#include <stdint.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>

static uint64_t clock_ns(clockid_t clock)
{
    struct timespec now;
    if (clock_gettime(clock,&now)) return 0;
    return (uint64_t)now.tv_sec*1000000000u+(uint64_t)now.tv_nsec;
}

static int usb_detached(void)
{
    int fd=open("/sys/class/extcon/USB/state",O_RDONLY|O_CLOEXEC);
    if (fd<0) return 0;
    char ch=0;
    ssize_t size=read(fd,&ch,1);
    close(fd);
    return size==1 && ch=='0';
}

static int sleep_until(uint64_t ns)
{
    for (;;) {
        uint64_t now=clock_ns(CLOCK_MONOTONIC);
        if (!now) return 0;
        if (now>=ns) return 1;
        uint64_t remaining=ns-now;
        struct timespec delay={(time_t)(remaining/1000000000u),(long)(remaining%1000000000u)};
        if (!nanosleep(&delay,NULL)) return 1;
        if (errno!=EINTR) return 0;
    }
}
#endif
