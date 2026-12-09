/* SPDX-License-Identifier: AGPL-3.0-only */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include <inttypes.h>
#include <linux/input.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "idle-field.h"

enum { DISP_SLOT=0x4b0724, SAVE_SLOT=0x4b0728, PROTECT=0x4b0f11,
       ECORE_TIMER_MAGIC=0xf7d713f4u, TIMER_BYTES=0x38 };
struct timer_state {
    uint32_t pointer;
    double interval, due, pending;
    const char *status;
};

struct camera_state {
    unsigned char protection;
    struct timer_state display, power;
};

static bool exact_read(int fd, uint32_t address, void *out, size_t size)
{
    ssize_t result;
    do { result=pread(fd,out,size,(off_t)address); } while (result<0 && errno==EINTR);
    return result>=0 && (size_t)result==size;
}

static bool original_layout(int fd)
{
    static const uint32_t guards[][4]={
        {0x23624c,0xe3003f10,0xe340304b,0xe5d33001},
        {0x23625c,0x0a000002,0xe2443034,0xe3530001},
        {0x237568,0xe92d4010,0xe24dde11,0xe3003f10},
        {0x237414,0xe92d4010,0xe24dde11,0xe3a00035},
    };
    for (unsigned i=0;i<sizeof guards/sizeof guards[0];++i) {
        uint32_t readback[3];
        if (!exact_read(fd,guards[i][0],readback,sizeof readback) ||
            memcmp(readback,&guards[i][1],sizeof readback)) return false;
    }
    return true;
}

static bool same_owner(int fd, uint64_t start)
{
    char row[1024];
    ssize_t size=pread(fd,row,sizeof row-1,0);
    if (size<=0) return false;
    row[size]='\0';
    char *fields=strrchr(row,')');
    if (!fields || fields[1]!=' ' || fields[2]=='Z') return false;
    char *part=fields+2;
    for (int field=3;field<22;++field) {
        part=strchr(part,' ');
        if (!part) return false;
        ++part;
    }
    return strtoull(part,NULL,10)==start;
}

static struct timer_state timer_object(int fd, uint32_t pointer)
{
    struct timer_state state={.pointer=pointer,.interval=-1,.due=-1,.pending=-1,.status="absent"};
    if (!pointer) return state;
    state.status="unreadable";
    unsigned char raw[TIMER_BYTES];
    if (pointer<0x49d000u || pointer>=0xbfff0000u || (pointer&3u) || !exact_read(fd,pointer,raw,sizeof raw))
        return state;
    uint32_t magic;
    memcpy(&magic,raw+0xc,sizeof magic);
    if (magic!=ECORE_TIMER_MAGIC) { state.status="object_changed";return state; }
    memcpy(&state.interval,raw+0x10,sizeof state.interval);
    memcpy(&state.due,raw+0x18,sizeof state.due);
    memcpy(&state.pending,raw+0x20,sizeof state.pending);
    state.status=raw[0x34]&4 ? "frozen" : "armed";
    return state;
}

static bool read_state(int mem, struct camera_state *state)
{
    uint32_t handles[2], check[2];
    unsigned char protection;
    if (!exact_read(mem,PROTECT,&protection,1) || !exact_read(mem,DISP_SLOT,handles,sizeof handles)) return false;
    state->display=timer_object(mem,handles[0]);
    state->power=timer_object(mem,handles[1]);
    if (!exact_read(mem,PROTECT,&state->protection,1) || !exact_read(mem,DISP_SLOT,check,sizeof check)) return false;
    return state->protection==protection && !memcmp(handles,check,sizeof handles);
}

int main(int argc, char **argv)
{
    if (argc!=4 || strcmp(argv[1],"snapshot")) return 2;
    if (!usb_detached()) return 9;
    char *pid_end,*birth_end;
    unsigned long pid=strtoul(argv[2],&pid_end,10);
    uint64_t birth=strtoull(argv[3],&birth_end,10);
    if (*pid_end || pid<2 || pid>4194304 || *birth_end || !birth) return 2;
    char path[64];
    snprintf(path,sizeof path,"/proc/%lu/stat",pid);
    int stat_fd=open(path,O_RDONLY|O_CLOEXEC);
    if (stat_fd<0 || !same_owner(stat_fd,birth)) { puts("CAMERA_IDENTITY_CHANGED");return 11; }
    snprintf(path,sizeof path,"/proc/%lu/mem",pid);
    int mem=open(path,O_RDONLY|O_CLOEXEC);
    if (mem<0) { printf("CAMERA_MEM_UNAVAILABLE\t%d\n",errno);return 12; }
    if (!original_layout(mem)) { puts("TIMER_LAYOUT_REJECTED");return 13; }
    setvbuf(stdout,NULL,_IOLBF,0);
    struct camera_state state;
    int readable = read_state(mem,&state) && same_owner(stat_fd,birth);
    if (readable) {
        const bool display_known = !state.display.pointer || !strcmp(state.display.status,"armed");
        const bool power_known = !state.power.pointer || !strcmp(state.power.status,"armed");
        if (!(state.protection&0x80) && display_known && power_known)
            puts("NORMAL_IDLE_TIMER_STATE");
    }
    close(mem);close(stat_fd);
    return readable ? 0 : 14;
}
