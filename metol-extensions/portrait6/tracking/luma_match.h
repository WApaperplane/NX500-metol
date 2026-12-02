/* SPDX-License-Identifier: AGPL-3.0-only */
#pragma once

#include <math.h>
#include <stdint.h>
#include <stdlib.h>

static int luma_clamp(int value,int lo,int hi)
{
    return value<lo?lo:value>hi?hi:value;
}

enum { TX=10, TY=8, T_N=TX*TY, LUMA_WIDTH_MAX=48, LUMA_HEIGHT_MAX=42, LUMA_REFINE_RADIUS=2 };

struct pattern {
    int stride,x,y,xs[TX],ys[TY],minx,miny,maxx,maxy;
    int sum, energy;
    uint8_t pixels[T_N];
};

static inline int luma_pattern_extent(float side,int limit)
{
    return luma_clamp((int)lroundf(.78f*side),12,limit);
}

static struct pattern luma_pattern(const uint8_t *frame,int width,int height,
                                   float x,float y,float box_w,float box_h)
{
    struct pattern p = {.stride=width};
    int w=luma_pattern_extent(box_w,LUMA_WIDTH_MAX);
    int h=luma_pattern_extent(box_h,LUMA_HEIGHT_MAX);
    for (int i=0;i<TX;++i) p.xs[i]=(2*i+1)*w/(2*TX)-w/2;
    for (int j=0;j<TY;++j) p.ys[j]=(2*j+1)*h/(2*TY)-h/2;
    p.minx=-p.xs[0];
    p.miny=-p.ys[0];
    p.maxx=width-1-p.xs[TX-1];
    p.maxy=height-1-p.ys[TY-1];
    p.x=luma_clamp((int)lroundf(x),p.minx,p.maxx);
    p.y=luma_clamp((int)lroundf(y),p.miny,p.maxy);
    int ss=0;
    for (int j=0;j<TY;++j) {
        const uint8_t *row=frame+(p.y+p.ys[j])*p.stride+p.x;
        for (int i=0;i<TX;++i) {
            int v=row[p.xs[i]];
            p.pixels[j*TX+i]=v;
            p.sum+=v;
            ss+=v*v;
        }
    }
    p.energy=T_N*ss-p.sum*p.sum;
    return p;
}

static float correlation(const struct pattern *p,const uint8_t *frame,int x,int y)
{
    int sum=0,ss=0,dot=0;
    for (int j=0;j<TY;++j) {
        const uint8_t *row=frame+(y+p->ys[j])*p->stride+x;
        const uint8_t *ref=p->pixels+j*TX;
        for (int i=0;i<TX;++i) {
            int v=row[p->xs[i]];
            sum+=v;
            ss+=v*v;
            dot+=v*ref[i];
        }
    }
    int energy=T_N*ss-sum*sum, cov=T_N*dot-sum*p->sum;
    if (energy < T_N*T_N*8 || cov <= 0)
        return 0.f;
    return (float)cov/sqrtf((float)p->energy*energy);
}

static void consider(const struct pattern *p,const uint8_t *f,int x,int y,int px,int py,
                     int *best_x,int *best_y,float *best,float *quality)
{
    if (x<p->minx || x>p->maxx || y<p->miny || y>p->maxy) return;
    float q=correlation(p,f,x,y);
    float r=q-.0011f*(abs(x-px)+abs(y-py));
    if (r>*best) { *best=r; *quality=q; *best_x=x; *best_y=y; }
}

static float luma_align(const struct pattern *p,const uint8_t *frame,int vx,int vy,
                           int reach,int *x,int *y)
{
    if (p->energy < T_N*T_N*12) return 0;
    int px=luma_clamp(p->x+vx,p->minx,p->maxx),py=luma_clamp(p->y+vy,p->miny,p->maxy);
    float best=-1,q=0;
    *x=px; *y=py;
    /* Include the clipped edges even when they fall between the coarse samples. */
    for (int j=-reach;j<=reach;j+=3)
        for (int i=-reach;i<=reach;i+=3)
            consider(p,frame,luma_clamp(px+i,p->minx,p->maxx),luma_clamp(py+j,p->miny,p->maxy),
                     px,py,x,y,&best,&q);
    int coarse_x=*x,coarse_y=*y;
    for (int j=coarse_y-LUMA_REFINE_RADIUS;j<=coarse_y+LUMA_REFINE_RADIUS;++j)
        for (int i=coarse_x-LUMA_REFINE_RADIUS;i<=coarse_x+LUMA_REFINE_RADIUS;++i)
            consider(p,frame,i,j,px,py,x,y,&best,&q);
    return q;
}

