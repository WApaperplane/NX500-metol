/* SPDX-License-Identifier: AGPL-3.0-only */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include <inttypes.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "frames.h"
#include "timing.h"
#include "allocator_fresh_read.h"

#ifndef FRAME_PROC
#define FRAME_PROC "/proc"
#endif
#define STOCK_APP "/usr/apps/com.samsung.di-camera-app/bin/di-camera-app"

enum { PROVIDER=0x8145b448, VTABLE=0x80585628, MAILBOX_BYTES=0x494, PAGE=4096 };
struct message {
    uint32_t active, flags[5], completed;
    uint32_t claimed[5], offered[5];
};

static bool guarded_read(const uint8_t *from, size_t size, frame_sample_fn sample,
                         void *context, const struct frame_mark *mark)
{
    struct sigaction action={0};
    action.sa_sigaction=oem_ro_handler;
    action.sa_flags=SA_SIGINFO;
    sigemptyset(&action.sa_mask);
    sigaddset(&action.sa_mask,SIGBUS);
    sigaddset(&action.sa_mask,SIGSEGV);
    if (sigaction(SIGBUS,&action,&oem_ro_previous_bus)) return false;
    if (sigaction(SIGSEGV,&action,&oem_ro_previous_segv)) {
        sigaction(SIGBUS,&oem_ro_previous_bus,NULL);
        return false;
    }
    oem_ro_low=(uintptr_t)from;
    oem_ro_high=oem_ro_low+size;
    oem_ro_forwarded=0;
    volatile sig_atomic_t read_ok=0;
    if (!sigsetjmp(oem_ro_jump,1)) {
        oem_ro_active=1;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        sample(context,from,mark);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        read_ok=!oem_ro_forwarded;
    }
    oem_ro_active=0;
    if (sigaction(SIGBUS,&oem_ro_previous_bus,NULL)) read_ok=0;
    if (sigaction(SIGSEGV,&oem_ro_previous_segv,NULL)) read_ok=0;
    return read_ok;
}

struct copy_span { void *destination; size_t bytes; };

static void copy_bytes(void *context, const uint8_t *from, const struct frame_mark *mark)
{
    (void)mark;
    struct copy_span *span=context;
    memcpy(span->destination,from,span->bytes);
}

static bool read_ram(int fd, uint32_t address, void *dest, size_t size)
{
    unsigned offset=address & (PAGE-1);
    size_t bytes=(offset+size+PAGE-1) & ~(size_t)(PAGE-1);
    void *page=mmap(NULL,bytes,PROT_READ,MAP_SHARED,fd,(off_t)(address-offset));
    if (page==MAP_FAILED) return false;
    struct copy_span span={dest,size};
    bool ok=guarded_read((const uint8_t *)page+offset,size,copy_bytes,&span,NULL);
    return !munmap(page,bytes) && ok;
}

bool reader_camera_owner(unsigned pid, uint64_t birth)
{
    char path[96], name[128], line[1024];
    snprintf(path,sizeof path,FRAME_PROC "/%u/exe",pid);
    ssize_t length=readlink(path,name,sizeof name-1);
    if (length<0) return false;
    name[length]='\0';
    if (strcmp(name,STOCK_APP)) return false;
    snprintf(path,sizeof path,FRAME_PROC "/%u/stat",pid);
    FILE *file=fopen(path,"r");
    if (!file) return false;
    bool read_ok=fgets(line,sizeof line,file)!=NULL;
    fclose(file);
    if (!read_ok) return false;
    char *rest=strrchr(line,')'), *save=NULL;
    if (!rest) return false;
    char *value=strtok_r(rest+1," \n",&save);
    if (!value || *value=='Z') return false;
    for (unsigned column=3; column<22 && value; ++column) value=strtok_r(NULL," \n",&save);
    if (!value) return false;
    char *end;
    return strtoull(value,&end,10)==birth && *end=='\0';
}

static bool in_ram(uint32_t address, size_t bytes)
{
    return !(address&3) && address>=0x84000000u && (uint64_t)address+bytes<=0xc0000000ULL;
}

static bool load_camera_ranges(struct frame_reader *r)
{
    char path[96], line[512], permissions[5], name[160];
    snprintf(path,sizeof path,FRAME_PROC "/%u/maps",r->pid);
    r->range_count=0;
    ++r->map_scans;
    FILE *maps=fopen(path,"r");
    if (!maps) return false;
    bool ok=true;
    while (fgets(line,sizeof line,maps)) {
        if (!strstr(line,"/dev/mem")) continue;
        uint64_t low, high, offset;
        if (sscanf(line,"%" SCNx64 "-%" SCNx64 " %4s %" SCNx64 " %*s %*s %159s",
                   &low,&high,permissions,&offset,name)!=5 || strcmp(name,"/dev/mem") ||
            strcmp(permissions,"rw-s") || high<=low || UINT64_MAX-offset<high-low) continue;
        if (r->range_count==r->range_capacity) {
            if (r->range_capacity>SIZE_MAX/sizeof *r->ranges/2) { ok=false;break; }
            size_t capacity=r->range_capacity ? 2*r->range_capacity : 8;
            struct ram_range *ranges=realloc(r->ranges,capacity*sizeof *ranges);
            if (!ranges) { ok=false;break; }
            r->ranges=ranges;r->range_capacity=capacity;
        }
        r->ranges[r->range_count++]=(struct ram_range){offset,offset+(high-low)};
    }
    if (ferror(maps)) ok=false;
    if (fclose(maps)) ok=false;
    if (!ok) r->range_count=0;
    return ok;
}

static bool camera_mapping(const struct frame_reader *r,uint32_t address,size_t size,bool mailbox)
{
    uint64_t first=address & ~(uint32_t)(PAGE-1);
    uint64_t stop=((uint64_t)address+size) & ~(uint64_t)(PAGE-1);
    unsigned hits=0;
    for (size_t i=0;i<r->range_count;++i) {
        struct ram_range map=r->ranges[i];
        if (mailbox ? (map.start==first && map.end==stop+PAGE) :
                      (map.start<=first && map.end>=(uint64_t)address+size)) ++hits;
    }
    return mailbox ? hits==1 : hits>0;
}

bool reader_open(struct frame_reader *r, unsigned pid, uint64_t birth)
{
    static const uint32_t signatures[][3]={
        {0x80146d10,0xe92d4038,0xe5903000}, {0x80146d44,0xe5831474,0xe3001478},
        {0x80146d7c,0xe2811001,0xe5831484}, {0x80146cc0,0xe5900004,0xe12fff1e},
    };
    *r=(struct frame_reader){.fd=-1,.pid=pid,.birth=birth};
    if (!pid || !birth || !reader_camera_owner(pid,birth)) return false;
    int fd=open("/dev/mem",O_RDONLY|O_SYNC|O_CLOEXEC);
    if (fd<0) return false;
    for (unsigned i=0; i<sizeof signatures/sizeof signatures[0]; ++i) {
        uint32_t words[2];
        if (!af_read_words(fd,signatures[i][0],words,2) || memcmp(words,signatures[i]+1,sizeof words)) {
            close(fd);
            return false;
        }
    }
    r->fd=fd;
    return true;
}

static bool same_offer(const struct message *a, const struct message *b)
{
    return b->active && !memcmp(a->offered,b->offered,sizeof a->offered) &&
           !memcmp(b->claimed,b->offered,sizeof b->offered);
}

static void unmap_pixel(struct pixel_map *map)
{
    if (map->length) munmap(map->mapping,map->length);
    *map=(struct pixel_map){0};
}

static void unmap_pixels(struct frame_reader *r)
{
    for (unsigned i=0; i<PIXEL_MAP_LIMIT; ++i) unmap_pixel(&r->pixels[i]);
    r->replace=0;
}

static bool verify_camera_maps(struct frame_reader *r,uint32_t base)
{
    if (!load_camera_ranges(r) || !camera_mapping(r,base,MAILBOX_BYTES,true)) {
        r->mailbox=0;
        unmap_pixels(r);
        return false;
    }
    if (r->mailbox!=base) unmap_pixels(r);
    r->mailbox=base;
    for (unsigned i=0;i<PIXEL_MAP_LIMIT;++i) {
        struct pixel_map *map=&r->pixels[i];
        if (map->length && !camera_mapping(r,map->address,VIEW_BYTES,false)) {
            unmap_pixel(map);
            ++r->map_revoked;
        }
    }
    return true;
}

void reader_close(struct frame_reader *r)
{
    unmap_pixels(r);
    free(r->ranges);
    if (r->fd>=0) close(r->fd);
    r->fd=-1;
}

static enum frame_result map_pixels(struct frame_reader *r,uint32_t address,const uint8_t **source,
                                   struct phase_trace *trace)
{
    unsigned offset=address & (PAGE-1);
    for (unsigned i=0; i<PIXEL_MAP_LIMIT; ++i) {
        const struct pixel_map *map=&r->pixels[i];
        if (map->length && map->address==address) {
            ++r->map_hits;
            *source=(const uint8_t *)map->mapping+offset;
            return FRAME_OK;
        }
    }
    if (trace) trace->map_flags|=PIXEL_MAP_MISS;
    if (!camera_mapping(r,address,VIEW_BYTES,false)) {
        if (trace) trace->map_flags|=RANGE_RESCAN;
        if (!verify_camera_maps(r,r->mailbox) || !camera_mapping(r,address,VIEW_BYTES,false))
            return FRAME_UNMAPPED;
    }
    size_t length=(offset+VIEW_BYTES+PAGE-1) & ~(size_t)(PAGE-1);
    struct pixel_map *slot=&r->pixels[r->replace];
    for (unsigned i=0;i<PIXEL_MAP_LIMIT;++i) if (!r->pixels[i].length) { slot=&r->pixels[i];break; }
    if (slot->length && munmap(slot->mapping,slot->length)) return FRAME_READ_FAILED;
    *slot=(struct pixel_map){0};
    void *mapping=mmap(NULL,length,PROT_READ,MAP_SHARED,r->fd,(off_t)(address-offset));
    if (mapping==MAP_FAILED) return FRAME_READ_FAILED;
    ++r->map_opens;
    *slot=(struct pixel_map){mapping,length,address};
    r->replace=(r->replace+1)%PIXEL_MAP_LIMIT;
    *source=(const uint8_t *)mapping+offset;
    return FRAME_OK;
}

enum frame_result reader_take(struct frame_reader *r, uint64_t now, frame_sample_fn sample,
                              void *context, struct frame_mark *mark, struct phase_trace *trace)
{
    bool refresh=!r->checked_at || now-r->checked_at>=1000000000u;
    if (refresh) {
        if (trace) trace->map_flags|=OWNER_REFRESH;
        if (!reader_camera_owner(r->pid,r->birth)) return FRAME_OWNER_GONE;
    }
    uint32_t provider[5], confirmed[5];
    if (!af_read_words(r->fd,PROVIDER,provider,5)) return FRAME_READ_FAILED;
    if (provider[0]!=VTABLE || !(provider[4]&255)) return FRAME_INACTIVE;
    uint32_t base=provider[1];
    if ((base&3) || base<0x81000000u || (uint64_t)base+MAILBOX_BYTES>0xc0000000ULL)
        return FRAME_UNMAPPED;
    if (refresh || r->mailbox!=base) {
        if (trace) trace->map_flags|=MAILBOX_CHECK;
        if (!verify_camera_maps(r,base)) return FRAME_UNMAPPED;
        if (refresh) r->checked_at=now;
    }
    struct message before, verify;
    if (!read_ram(r->fd,base+0x444,&before,sizeof before)) return FRAME_READ_FAILED;
    if (!before.active || !before.offered[0]) return FRAME_INACTIVE;
    if (memcmp(before.claimed,before.offered,sizeof before.offered)) return FRAME_PENDING;
    uint32_t address=before.offered[0], sequence=before.offered[4];
    if (before.offered[1]!=(VIEW_W | (VIEW_H<<16))) return FRAME_INACTIVE;
    if (r->have && sequence==r->last.sequence) return FRAME_SAME;
    if (!in_ram(address,VIEW_BYTES) ||
        ((uint64_t)address+VIEW_BYTES>base && address<(uint64_t)base+MAILBOX_BYTES))
        return FRAME_UNMAPPED;
    const uint8_t *source;
    enum frame_result mapped=map_pixels(r,address,&source,trace);
    if (mapped!=FRAME_OK) return mapped;
    struct frame_mark pending={.sequence=sequence,.completed=before.completed,
                               .mode={before.offered[2],before.offered[3]}};
    if (trace) trace->stamps[OFFER_READY]=timing_measure();
    bool copied=guarded_read(source,VIEW_BYTES,sample,context,&pending);
    if (trace) trace->stamps[SNAPSHOT_COPIED]=timing_measure();
    /* Recheck before any processing or file reads. Only the clock probe is optional. */
    if (!copied || !read_ram(r->fd,base+0x444,&verify,sizeof verify) ||
        !af_read_words(r->fd,PROVIDER,confirmed,5)) return FRAME_READ_FAILED;
    if (!same_offer(&before,&verify) || confirmed[0]!=provider[0] || confirmed[1]!=base ||
        !(confirmed[4]&255)) return FRAME_CHANGED;
    pending.completed=verify.completed;
    *mark=pending;
    r->last=*mark;
    r->have=true;
    return FRAME_OK;
}
