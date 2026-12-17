/* Optional hardware renderer behind runtime/gpu.c.
 *
 * gpu.c keeps parsing GP0/GP1 and owns the CPU copy of VRAM.  When g_gpu_hw is set, primitives are
 * handed over instead of being drawn into that copy. */
#pragma once
#include <stdint.h>

typedef struct { int32_t x, y; int32_t r, g, b; int32_t u, v; float fx, fy, w; } GpuHwVtx;   /* fx, fy: exactly; w: its depth, 0 = unknown */

typedef struct {
    int textured, raw, blend;             /* blend: -1 = opaque, else PS1 mode 0..3 */
    uint32_t tp_x, tp_y, tex_mode, clut;  /* texture page; clut = raw GP0 attribute */
    uint32_t tww, twh, twx, twy;          /* texture window */
    int32_t clip_x0, clip_y0, clip_x1, clip_y1;   /* inclusive */
    int32_t offs_x;
    float flat_w;                         /* a figure's depth, 0 = it has none */
    int flat_y;                           /* ... and its point's line (the column is in the code) */
    unsigned code;                        /* what it belongs to (wide_3ds.c) */
} GpuHwState;

typedef struct {
    void (*triangles)(const GpuHwState *s, const GpuHwVtx *v, int count);     /* 3 vertices each */
    int  (*fill)(int x, int y, int w, int h, uint32_t rgb24);   /* 0: fill the CPU copy instead */
    void (*need_cpu)(int x, int y, int w, int h);       /* make the CPU copy current (rectangle may wrap) */
    void (*cpu_wrote)(int x, int y, int w, int h);      /* the CPU copy changed */
    int  (*in_picture)(int clip_x0, int clip_x1);        /* drawn into the wide picture: no fills, they are moved */
} GpuHw;
extern const GpuHw *g_gpu_hw;
