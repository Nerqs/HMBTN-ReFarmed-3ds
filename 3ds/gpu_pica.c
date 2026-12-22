/* Draws the PS1 primitives with the 3DS graphics chip (PICA200, through citro3d).
 *
 * PS1 VRAM (1024x512) exists twice: the CPU copy in runtime/gpu.c, which receives image uploads, and
 * a render target of the same size on the graphics chip.  A map of 32x32 blocks tells which one is
 * current:
 *   BLK_TARGET  the block has been drawn to or shown: the render target holds its picture
 *   BLK_STALE   it was drawn since: the CPU copy is out of date (read back only when needed)
 * Uploads into BLK_TARGET blocks are also copied to the render target.
 *
 * The chip can't read PS1 textures with palettes, so texture pages are converted to 256x256
 * RGBA5551 textures, one per page + palette + texture window, in 32x32 pieces as they are used. */
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <citro3d.h>
#include "port.h"
#include "gpu_hw.h"
#include "wide.h"
#include "vshader_shbin.h"

int opt_renderer = 1;
const char *volatile pause_text = "Pause";
const char *volatile below_button;                     /* a button in the corner of the game's picture below (ui.c) */
const char *volatile below_row[4];                     /* ... and a row of them under it (ui_store.c) */
volatile int below_down;                                /* lines all that is moved down by */
volatile u32 hw_changes;                 /* vertices drawn into the picture, uploads to it */
volatile u32 hw_draws, hw_decodes, hw_readbacks, hw_wait;
volatile float hw_gpu_ms;
static bool ready_, in_frame;

/* z: 0 far, -1 near; w: for the perspective; dx, dy, world: for the in-between picture (vshader.v.pica) */
typedef struct { float x, y, z, w; u8 c[4]; float u, v; s16 dx, dy, world, pad; } Vtx;
#define MAX_VTX 24576                    /* for each of the two pictures */
static Vtx *vtx;
static int vcount, vfirst, vsent, vend = 2 * MAX_VTX;       /* vsent: the first one the chip may not see yet */

static DVLB_s *dvlb;
static shaderProgram_s program;
static int loc_proj, loc_cam;
static C3D_Mtx proj_vram, proj_top, proj_wide, proj_hold, proj_bottom, proj_mid[2];
static C3D_Tex vram_tex, wide_tex, hold_tex;            /* wide_tex: VRAM's columns 0-319 (both pictures), 400 wide */
static C3D_RenderTarget *vram_rt, *top_rt, *wide_rt, *hold_rt, *bottom_rt;
static u16 *linear_copy;

static bool swap_pending;                /* the last submitted frame swaps the top screen */
static u32 swap_vbl;

/* ------------------------------------------------------------------ block map */
enum { BLK_TARGET = 1, BLK_STALE = 2 };
static u8 blk[16][32];
static u8 all_drawn;                     /* bit b: every block of picture b is already marked as drawn */
static int stale_count;

/* ------------------------------------------------------------------ texture cache */
enum { V_ALL, V_OPAQUE, V_STP, V_COPY };
typedef struct {
    u64 key;
    C3D_Tex tex;
    u32 used;                    /* frame number */
    u32 pic;                     /* the picture (Rec.seq) that used it last */
    u32 dirty_lo, dirty_hi;      /* bytes written by the CPU and not flushed yet */
    u8 valid[8];                 /* converted 32x32 pieces, one bit per column */
    u8 has;                      /* 1 = opaque texels seen, 2 = semi-transparent ones */
    u8 mode, variant, window;
    u16 tp_x, tp_y, clut_x, clut_y;
    u8 and_u, or_u, and_v, or_v;
    u16 pal[256];                /* converted palette */
    u8 pal_has[256];
} Tex;
#define MAX_TEX 144
static Tex *texs;
static int ntex;
static Tex *last_tex[4];
static u32 frame_no = 1;
static u8 morton_x[64], morton_y[64];

/* ------------------------------------------------------------------ pipeline state */
/* textured 2: a copy of VRAM, with bit 15 in alpha */
/* depth: not used; a solid 3D polygon's; written over (what is flat); all of it wiped */
enum { D_OFF, D_SOLID, D_FLAT, D_WIPE };
typedef struct { Tex *tex; int blend, textured, wide, depth; s16 sx0, sy0, sx1, sy1; } Batch;
static Batch cur;
static bool cur_valid;

/* Camera a 60 quadros (interp), after ReFarmed's: the game shows each picture for two VBlanks, and
 * the next one is drawn already when the second one comes.  For that one the chip draws the next
 * picture's triangles again, from the same vertices, with the camera halfway back to the picture on
 * screen: the vertex program moves the world, and the figures go with their points.  So each picture's
 * batches are kept, with its vertices (one half of the buffer each) and textures. */
#define MAX_REC 1600
#define MAX_MARK 512
typedef struct { Batch b; int first, count; } RecBatch;
typedef struct { int first, count; s16 cx, cy; float w; } RecMark;          /* a figure and its point */
typedef struct {
    u32 seq, gen, last;                  /* first and last VBlank it was drawn in */
    bool bad, done, menu, has_cam;       /* done: no longer needed */
    int nb, nm, y;
    GpuCam cam;
    RecBatch b[MAX_REC];
    RecMark m[MAX_MARK];
} Rec;
static Rec *rec;                         /* [2], top and bottom of VRAM */
static bool rec_on, rec_batch, mid_ok;   /* rec_batch: what is waiting to be flushed is a picture's */
static int rec_now = -1;
static u32 rec_seq, cam_gen;
static GpuCam cam_now;

static void flush_batch(void) {
    int n = vcount - vfirst;
    if (n > 0) {
        C3D_DrawArrays(GPU_TRIANGLES, vfirst, n); hw_draws++;
        if (rec_batch && rec_now >= 0) {
            Rec *r = &rec[rec_now];
            if (r->nb < MAX_REC) r->b[r->nb++] = (RecBatch){ cur, vfirst, n }; else r->bad = true;
        }
    }
    vfirst = vcount;
}
static void send_vertices(void) {
    if (vcount > vsent) GSPGPU_FlushDataCache(vtx + vsent, (u32)(vcount - vsent) * sizeof(Vtx));
    vsent = vcount;
}
static inline bool busy(const Tex *t) {
    if (t->used == frame_no) return true;
    if (rec_on) for (int k = 0; k < 2; k++) if (t->pic == rec[k].seq && !rec[k].done && !rec[k].bad) return true;
    return false;
}

#define WIPE 4                           /* the colours stay: only the depth is written (no colour writes at all is a state the chip may not like) */
static void set_blend(int mode) {
    switch (mode) {
    case 0: C3D_BlendingColor(0x80000000);
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_CONSTANT_ALPHA, GPU_ONE_MINUS_CONSTANT_ALPHA, GPU_ONE, GPU_ZERO); break;
    case 1: C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ONE, GPU_ONE, GPU_ZERO); break;
    case 2: C3D_AlphaBlend(GPU_BLEND_REVERSE_SUBTRACT, GPU_BLEND_ADD, GPU_ONE, GPU_ONE, GPU_ONE, GPU_ZERO); break;
    case 3: C3D_BlendingColor(0x40000000);
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_CONSTANT_ALPHA, GPU_ONE, GPU_ONE, GPU_ZERO); break;
    case WIPE: C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ZERO, GPU_ONE, GPU_ZERO, GPU_ONE); break;
    default: C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO); break;
    }
}

static void set_env(int textured, int scale2) {
    C3D_TexEnv *e = C3D_GetTexEnv(0);
    C3D_TexEnvInit(e);
    if (textured) {
        C3D_TexEnvSrc(e, C3D_RGB, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
        C3D_TexEnvFunc(e, C3D_RGB, GPU_MODULATE);
        if (scale2) C3D_TexEnvScale(e, C3D_RGB, GPU_TEVSCALE_2);          /* PS1: 80h = 1.0 */
        C3D_TexEnvSrc(e, C3D_Alpha, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
        C3D_TexEnvFunc(e, C3D_Alpha, GPU_REPLACE);
    } else {
        C3D_TexEnvSrc(e, C3D_Both, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
        C3D_TexEnvFunc(e, C3D_Both, GPU_REPLACE);
    }
}

static void set_camera(float D[3][4]);
static void begin_frame(void) {
    if (in_frame) return;
    u32 t = (u32)svcGetSystemTick();
    const char *was = gpu_stage;
    gpu_stage = "waiting for the chip";
    C3D_FrameBegin(0);                               /* waits until the chip has finished the last frame */
    gpu_stage = was;
    hw_wait += (u32)svcGetSystemTick() - t;
    if (swap_pending) { swap_pending = false; swap_vbl = C3D_FrameCounter(0); }
    in_frame = true;
    frame_no++;
    if (!rec_on) vcount = 0;
    vfirst = vsent = vcount;
    rec_batch = false;
    C3D_BindProgram(&program);
    set_camera(NULL);                                /* (the console does not start with zeros there) */
    C3D_AttrInfo *a = C3D_GetAttrInfo();
    AttrInfo_Init(a);
    AttrInfo_AddLoader(a, 0, GPU_FLOAT, 4);
    AttrInfo_AddLoader(a, 1, GPU_UNSIGNED_BYTE, 4);
    AttrInfo_AddLoader(a, 2, GPU_FLOAT, 2);
    AttrInfo_AddLoader(a, 3, GPU_SHORT, 4);
    C3D_BufInfo *b = C3D_GetBufInfo();
    BufInfo_Init(b);
    BufInfo_Add(b, vtx, sizeof(Vtx), 4, 0x3210);
    C3D_FrameDrawOn(vram_rt);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, loc_proj, &proj_vram);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_CullFace(GPU_CULL_NONE);
    C3D_AlphaTest(true, GPU_GREATER, 0);
    cur_valid = false;
}

static void end_frame_(void) {
    if (!in_frame) return;
    flush_batch();
    send_vertices();
    for (int i = 0; i < ntex; i++) {
        Tex *t = &texs[i];
        if (t->dirty_hi <= t->dirty_lo) continue;
        GSPGPU_FlushDataCache((u8 *)t->tex.data + t->dirty_lo, t->dirty_hi - t->dirty_lo);
        t->dirty_lo = ~0u;
        t->dirty_hi = 0;
    }
    C3D_FrameEnd(0);
    in_frame = false;
    hw_gpu_ms = C3D_GetDrawingTime();
}

/* room for n more vertices in this frame (C3D_GetCmdBufUsage only tells about the last one) */
static void reserve_vtx(int n) {
    if (in_frame && (vcount + n > vend || gpuCmdBufOffset + gpuCmdBufSize / 16 > gpuCmdBufSize)) end_frame_();
    begin_frame();
    if (vcount + n > vend) {                         /* (keeping pictures: this half is full) */
        if (rec_now >= 0) rec[rec_now].bad = true;
        vcount = vfirst = vsent = vend - MAX_VTX;
    }
}

static void set_state(const Batch *b) {              /* where it differs from cur */
    if (!cur_valid || b->textured != cur.textured) {
        set_env(b->textured, 1);
        C3D_AlphaTest(b->textured != 2, GPU_GREATER, 0);
    }
    if (b->textured && (!cur_valid || b->tex != cur.tex)) C3D_TexBind(0, &b->tex->tex);
    if (!cur_valid || b->blend != cur.blend) set_blend(b->blend);
    if (!cur_valid || b->depth != cur.depth)
        C3D_DepthTest(true, b->depth == D_SOLID ? GPU_GEQUAL : GPU_ALWAYS, b->depth == D_OFF ? GPU_WRITE_COLOR : GPU_WRITE_ALL);
}

static void set_batch(const Batch *b) {
    if (cur_valid && !memcmp(b, &cur, sizeof cur)) return;
    flush_batch();
    if (b->wide != (cur_valid ? cur.wide : 0)) {
        C3D_FrameDrawOn(b->wide ? wide_rt : vram_rt);
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, loc_proj, b->wide ? &proj_wide : &proj_vram);
    }
    set_state(b);
    C3D_SetScissor(GPU_SCISSOR_NORMAL, (u32)b->sx0, (u32)b->sy0, (u32)b->sx1, (u32)b->sy1);
    cur = *b;
    cur_valid = true;
    rec_batch = rec_on && b->wide;
}

static inline void put(float x, float y, int r, int g, int b, float u, float v) {
    Vtx *o = &vtx[vcount++];
    o->x = x; o->y = y; o->z = 0; o->w = 1;
    o->c[0] = (u8)r; o->c[1] = (u8)g; o->c[2] = (u8)b; o->c[3] = 255;
    o->u = u; o->v = v;
    o->dx = o->dy = o->world = 0;
}

/* The PS1 decides coverage at integer pixel positions, left/top edges included; the 3DS at pixel
 * centres.  A little less than half a pixel keeps vertices on integers on the right side. */
#define SHIFT 0.4375f

static void quad(float x0, float y0, float x1, float y1, int r, int g, int b, float u0, float v0, float u1, float v1) {
    put(x0, y0, r, g, b, u0, v0); put(x1, y0, r, g, b, u1, v0); put(x0, y1, r, g, b, u0, v1);
    put(x1, y0, r, g, b, u1, v0); put(x0, y1, r, g, b, u0, v1); put(x1, y1, r, g, b, u1, v1);
}

/* ------------------------------------------------------------------ textures */
static inline u16 conv(u32 c, int variant, u8 *has) {
    u32 stp = c >> 15;
    u32 a = variant == V_COPY ? stp : c == 0 ? 0 : variant == V_ALL ? 1 : variant == V_STP ? stp : !stp;
    if (c) *has = stp ? 2 : 1;
    return (u16)((c & 0x1F) << 11 | (c & 0x3E0) << 1 | ((c >> 9) & 0x3E) | a);
}

static void decode(Tex *t, int bx, int by) {
    const u16 *vram = gpu_vram();
    u16 *out = t->tex.data;
    u8 has = 0;
    for (int ty = by * 4; ty < by * 4 + 4; ty++)
        for (int tx = bx * 4; tx < bx * 4 + 4; tx++) {
            u16 *o = out + (ty * 32 + tx) * 64;
            for (int i = 0; i < 64; i++) {
                u32 u = (u32)(tx * 8 + morton_x[i]), v = (u32)(ty * 8 + morton_y[i]);
                if (t->window) { u = (u & t->and_u) | t->or_u; v = (v & t->and_v) | t->or_v; }
                const u16 *row = vram + ((t->tp_y + v) << 10);
                if (t->mode == 2) {
                    u8 h = 0;
                    o[i] = conv(row[(t->tp_x + u) & 1023], t->variant, &h);
                    has |= h;
                } else {
                    u32 n = t->mode == 0 ? (row[t->tp_x + (u >> 2)] >> ((u & 3) * 4)) & 15
                                         : (row[(t->tp_x + (u >> 1)) & 1023] >> ((u & 1) * 8)) & 255;
                    o[i] = t->pal[n];
                    has |= t->pal_has[n];
                }
            }
        }
    u32 lo = (u32)(by * 4 * 32 + bx * 4) * 128, hi = (u32)((by * 4 + 3) * 32 + bx * 4 + 4) * 128;
    if (lo < t->dirty_lo) t->dirty_lo = lo;
    if (hi > t->dirty_hi) t->dirty_hi = hi;
    t->has |= has;
    t->valid[by] |= (u8)(1 << bx);
    hw_decodes++;
}

static void readback(void);
static bool any_stale(int x, int y, int w, int h) {
    if (!stale_count) return false;
    for (int by = y >> 5; by <= (y + h - 1) >> 5; by++)
        for (int bx = x >> 5; bx <= (x + w - 1) >> 5; bx++)
            if (blk[by & 15][bx & 31] & BLK_STALE) return true;
    return false;
}

#ifdef PICA_TRACE
/* what costs time: printed for a few frames every now and then */
static u32 trace_mark, trace_lines;
#define TRACE(...) do { if ((int)(hw_decodes - trace_mark) > 250 && trace_lines < 400) { trace_lines++; LOGI(__VA_ARGS__); }; } while (0)
#else
#define TRACE(...) ((void)0)
#endif

static void forget(Tex *t) {
    for (int k = 0; k < 4; k++) if (last_tex[k] == t) last_tex[k] = NULL;
    t->key = 0;
}

static Tex *get_tex(const GpuHwState *s, int variant) {
    bool win = s->tww | s->twh;
    u64 key = 1 | (u64)s->tex_mode << 1 | (u64)(s->tp_x >> 6) << 3 | (u64)(s->tp_y >> 8) << 7 | (u64)variant << 8 |
              (u64)s->clut << 10 |
              (win ? (u64)(s->tww | s->twh << 5 | (s->twx & s->tww) << 10 | (s->twy & s->twh) << 15) << 32 : 0);
    Tex *t = last_tex[variant];
    u32 pic = rec_on && rec_now >= 0 ? rec[rec_now].seq : 0;
    if (t && t->key == key) { t->used = frame_no; t->pic = pic; return t; }
    for (int i = 0; i < ntex; i++) {
        t = &texs[i];
        if (t->key == key) { t->used = frame_no; t->pic = pic; return last_tex[variant] = t; }
    }
    int clut_x = (int)(s->clut & 0x3F) << 4, clut_y = (int)(s->clut >> 6 & 0x1FF), n = s->tex_mode ? 256 : 16;
    if (s->tex_mode < 2 && any_stale(clut_x, clut_y, n, 1)) { readback(); begin_frame(); }
    Tex *old = NULL;
    while (!old) {
        for (int i = 0; i < ntex; i++) {
            t = &texs[i];
            if (!busy(t) && (!old || (old->key && (!t->key || t->used < old->used)))) old = t;
        }
        if (!old) {                                  /* every texture is in use by this frame, or kept */
            if (rec_on) rec[0].bad = rec[1].bad = true;
            end_frame_(); begin_frame();
        }
    }
    t = old;
    TRACE("new tex mode %u page %u,%u clut %d,%d var %d win %d", (unsigned)s->tex_mode, (unsigned)s->tp_x, (unsigned)s->tp_y, clut_x, clut_y, variant, win);
    forget(t);
    t->key = key;
    t->used = frame_no;
    t->pic = pic;
    memset(t->valid, 0, sizeof t->valid);
    t->has = 0;
    t->mode = (u8)s->tex_mode;
    t->variant = (u8)variant;
    t->tp_x = (u16)s->tp_x;
    t->tp_y = (u16)s->tp_y;
    t->window = win;
    t->and_u = (u8)~(s->tww << 3); t->or_u = (u8)((s->twx & s->tww) << 3);
    t->and_v = (u8)~(s->twh << 3); t->or_v = (u8)((s->twy & s->twh) << 3);
    t->clut_x = (u16)clut_x;
    t->clut_y = (u16)clut_y;
    if (t->mode < 2) {
        const u16 *row = gpu_vram() + (clut_y << 10);
        for (int i = 0; i < n; i++) { t->pal_has[i] = 0; t->pal[i] = conv(row[(clut_x + i) & 1023], variant, &t->pal_has[i]); }
    }
    return last_tex[variant] = t;
}

/* convert the pieces of a texture covered by u0..u1, v0..v1 (inclusive, may wrap) */
static void use_area(Tex *t, int u0, int v0, int u1, int v1) {
    if (t->window || u0 < 0 || u1 > 255) { u0 = 0; u1 = 255; }
    if (t->window || v0 < 0 || v1 > 255) { v0 = 0; v1 = 255; }
    for (int by = v0 >> 5; by <= v1 >> 5; by++)
        for (int bx = u0 >> 5; bx <= u1 >> 5; bx++)
            if (!(t->valid[by] & 1 << bx)) decode(t, bx, by);
}

/* VRAM changed: forget what was converted from there.  Pieces used by the current frame can't be
 * overwritten, the chip reads them later; such textures are dropped and converted anew. */
static void invalidate(int x, int y, int w, int h) {
    for (int i = 0; i < ntex; i++) {
        Tex *t = &texs[i];
        if (!t->key) continue;
        int tw = 64 << t->mode;
        bool wraps = t->tp_x + tw > 1024;
        bool pal = t->mode < 2 && t->clut_y >= y && t->clut_y < y + h && t->clut_x < x + w && t->clut_x + (t->mode ? 256 : 16) > x;
        int x0 = x - t->tp_x, x1 = x + w - t->tp_x, y0 = y - t->tp_y, y1 = y + h - t->tp_y;
        bool page = y1 > 0 && y0 < 256 && ((x1 > 0 && x0 < tw) || (wraps && x < t->tp_x + tw - 1024));
        if (!pal && !page) continue;
        if (pal || t->window || wraps || busy(t)) { forget(t); continue; }
        int sh = 2 - t->mode;                        /* texels per halfword */
        int u0 = (x0 < 0 ? 0 : x0) << sh, u1 = ((x1 > tw ? tw : x1) << sh) - 1;
        if (y0 < 0) y0 = 0;
        if (y1 > 256) y1 = 256;
        for (int by = y0 >> 5; by <= (y1 - 1) >> 5; by++)
            for (int bx = u0 >> 5; bx <= u1 >> 5; bx++) t->valid[by] &= (u8)~(1 << bx);
    }
}

/* ------------------------------------------------------------------ CPU copy <-> render target */
/* something goes into picture buf: the start of a new one, when nothing did in the VBlank before */
static int d_buf = -1;
static void rec_draw(int buf) {
    if (!rec_on) return;
    Rec *r = &rec[buf];
    u32 g = wide_gen();
    bool fresh = g - r->last > 1;
    r->last = g;
    if (rec_now == buf && !fresh) return;
    flush_batch();
    rec_now = buf;
    if (!fresh) { r->bad = true; return; }           /* (it may be in the other one's half) */
    r->seq = ++rec_seq;
    r->gen = g;
    r->bad = r->done = r->menu = false;
    r->nb = r->nm = 0;
    r->has_cam = g - cam_gen <= 3;
    r->cam = cam_now;
    send_vertices();
    vcount = vfirst = vsent = buf * MAX_VTX;
    vend = vcount + MAX_VTX;
    d_buf = -1;
}

/* draw a rectangle of the CPU copy into the render target */
static void push_rect(int x, int y, int w, int h) {
    GpuHwState s = { 0 };
    s.tex_mode = 2;
    for (int y0 = y; y0 < y + h; ) {
        int y1 = (y0 & ~255) + 256 < y + h ? (y0 & ~255) + 256 : y + h;
        if (wide_on && y0 < 240 && y1 > 240) y1 = 240;       /* the two pictures may have other shapes */
        for (int x0 = x; x0 < x + w; ) {
            int px = x0 & ~63, x1 = px + 256 < x + w ? px + 256 : x + w;
            reserve_vtx(6);
            bool pic = wide_on && x0 < 320 && y0 < 480;
            if (pic) { rec_draw(y0 >= 240); reserve_vtx(6); }
            s.tp_x = (u32)px;
            s.tp_y = (u32)(y0 & 256);
            Tex *t = get_tex(&s, V_COPY);
            int u0 = x0 - px, u1 = x1 - px, v0 = y0 & 255, v1 = v0 + y1 - y0;
            use_area(t, u0, v0, u1 - 1, v1 - 1);
            Batch b = { .tex = t, .blend = -1, .textured = 2, .sx1 = 1024, .sy1 = 512 };
            float X0 = (float)x0, X1 = (float)x1;
            if (pic) {
                bool w = buf_wide[y0 >= 240];
                b.wide = 1; b.sx1 = 400; b.sy1 = 480;
                X0 = w ? X0 * 1.25f : X0 + 40; X1 = w ? X1 * 1.25f : X1 + 40;
            }
            set_batch(&b);
            quad(X0, (float)y0, X1, (float)y1, 128, 128, 128,
                 (float)u0 / 256, 1 - (float)v0 / 256, (float)u1 / 256, 1 - (float)v1 / 256);
            x0 = x1;
        }
        y0 = y1;
    }
}

/* bring the CPU copy up to date: the whole render target is copied once, stale blocks are taken over.
 * Ends the current frame; bit 15 of drawn pixels is lost. */
static void readback(void) {
    if (!stale_count) return;
    hw_readbacks++;
    all_drawn = 0;
    if (rec_on) rec[0].bad = rec[1].bad = true;
    if (wide_on) {                                   /* the wide pictures back into VRAM's shape */
        for (int k = 0; k < 2; k++) {
            bool any = false;
            for (int by = k * 7; by < 8 + k * 7; by++) for (int bx = 0; bx < 10; bx++) any |= (blk[by][bx] & BLK_STALE) != 0;
            if (!any) continue;
            reserve_vtx(6);
            flush_batch();
            rec_batch = false;
            C3D_FrameDrawOn(vram_rt);
            C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, loc_proj, &proj_vram);
            C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
            C3D_AlphaTest(false, GPU_ALWAYS, 0);
            set_blend(-1);
            set_env(1, 0);
            C3D_TexBind(0, &wide_tex);
            float y0 = (float)(k * 240), a = buf_wide[k] ? 0 : 40.0f / 512, z = buf_wide[k] ? 400.0f / 512 : 360.0f / 512;
            quad(0, y0, 320, y0 + 240, 255, 255, 255, a, y0 / 512, z, (y0 + 240) / 512);
            flush_batch();
            cur_valid = false;
        }
    }
    end_frame_();
    gpu_stage = "reading the picture back";
    C3D_SyncDisplayTransfer((u32 *)vram_tex.data, GX_BUFFER_DIM(1024, 512), (u32 *)linear_copy, GX_BUFFER_DIM(1024, 512),
                            GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB5A1));
    gpu_stage = "commands";
    GSPGPU_InvalidateDataCache(linear_copy, 1024 * 512 * 2);
    u16 *vram = (u16 *)gpu_vram();
    for (int by = 0; by < 16; by++)
        for (int bx = 0; bx < 32; bx++) {
            if (!(blk[by][bx] & BLK_STALE)) continue;
            blk[by][bx] &= (u8)~BLK_STALE;
            for (int y = by * 32; y < by * 32 + 32; y++) {
                const u16 *in = linear_copy + (511 - y) * 1024 + bx * 32;
                u16 *o = vram + y * 1024 + bx * 32;
                for (int x = 0; x < 32; x++) { u32 c = in[x]; o[x] = (u16)(c >> 11 | (c >> 1 & 0x3E0) | (c & 0x3E) << 9 | (c & 1) << 15); }
            }
            invalidate(bx * 32, by * 32, 32, 32);
        }
    stale_count = 0;
}

/* the blocks of a rectangle become part of the render target; drawn = the picture there changes */
static void touch(int x0, int y0, int x1, int y1, bool drawn) {           /* exclusive end */
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > 1024) x1 = 1024;
    if (y1 > 512) y1 = 512;
    if (x0 >= x1 || y0 >= y1) return;
    for (int by = y0 >> 5; by <= (y1 - 1) >> 5; by++)
        for (int bx = x0 >> 5; bx <= (x1 - 1) >> 5; bx++) {
            u8 *b = &blk[by][bx];
            if (!(*b & BLK_TARGET)) { *b |= BLK_TARGET; push_rect(bx * 32, by * 32, 32, 32); }
            if (drawn && !(*b & BLK_STALE)) {
                *b |= BLK_STALE;
                stale_count++;
                invalidate(bx * 32, by * 32, 32, 32);
            }
        }
}

/* ------------------------------------------------------------------ callbacks from gpu.c */
static inline int imin(int a, int b) { return a < b ? a : b; }
static inline int imax(int a, int b) { return a > b ? a : b; }

/* 3D melhorado (better3d): the corners where the GTE put them, not on whole dots, with their depth.
 * The depth gives the perspective of the textures, and a depth test like ReFarmed's: the game's order
 * (by average depth) stays, but a solid 3D polygon does not cover what was drawn before it and is
 * nearer.  What is flat is always drawn, and covered by any 3D after it; a field object stands at its
 * point's depth.  The buffer holds 1/depth, straight over the picture; ReFarmed's 0.2% in favour of what
 * comes later is a step for each polygon here.  A polygon much farther than the one before starts a new
 * layer, nearer than all of the last one. */
#define D_LAYERS 16
#define D_NEAR 128.0f                    /* nearer ones count as this near */
#define D_STEP 2e-5f
#define D_NEW_LAYER 4096.0f
static int d_layer;
static u32 d_seq;
static float d_last = 1e30f;
static bool has_depth;
static void depth_wipe(int buf) {
    reserve_vtx(6);
    Batch b = { .wide = 1, .blend = WIPE, .depth = D_WIPE, .sy0 = (s16)(buf * 240), .sx1 = 400, .sy1 = (s16)(buf * 240 + 240) };
    set_batch(&b);
    quad(0, (float)(buf * 240), 400, (float)(buf * 240 + 240), 0, 0, 0, 0, 0, 0, 0);
    d_layer = 0; d_seq = 0; d_buf = buf;
}
static inline float depth_of(float w) {
    float q = D_NEAR / w * (1.0f + (float)d_seq * D_STEP);
    return -((float)d_layer + (q > 0.999f ? 0.999f : q)) / D_LAYERS;
}

static int hw_in_picture(int clip_x0, int clip_x1) { return wide_on && clip_x0 < 320 && clip_x1 < 320; }

static void hw_triangles(const GpuHwState *s, const GpuHwVtx *v, int n) {
    hw_changes += (u32)n;
    int x0 = 4096, y0 = 4096, x1 = -4096, y1 = -4096, u0 = 4096, v0 = 4096, u1 = -4096, v1 = -4096;
    for (int i = 0; i < n; i++) {
        x0 = imin(x0, v[i].x); x1 = imax(x1, v[i].x);
        y0 = imin(y0, v[i].y); y1 = imax(y1, v[i].y);
        u0 = imin(u0, v[i].u); u1 = imax(u1, v[i].u);
        v0 = imin(v0, v[i].v); v1 = imax(v1, v[i].v);
    }
    int cx0 = imax(x0, s->clip_x0), cy0 = imax(y0, s->clip_y0);
    int cx1 = imin(x1, s->clip_x1 + 1), cy1 = imin(y1, imin(s->clip_y1, 511) + 1);
    bool wide = hw_in_picture(s->clip_x0, s->clip_x1);
    WideMap maps[MAX_COPIES] = { { 1, 0, 0, 0 } };
    int copies = 1, buf = s->clip_y0 >= 240;
    bool deep = wide && has_depth && g_cfg.better3d, solid = true;
    for (int i = 0; i < n; i++) solid = solid && v[i].w > 0;
    if (wide) {
        copies = wide_map((u16)s->code, x0, x1, buf, s->offs_x, maps);
        cx0 = s->clip_x0; cx1 = s->clip_x1 + 1;      /* what is moved may show anywhere */
        if (copies == 1 && ((float)x1 * maps[0].mul + maps[0].add <= 0 || (float)x0 * maps[0].mul + maps[0].add >= 400)) return;
    }
    if (cx0 >= cx1 || cy0 >= cy1) return;

    if (s->textured && stale_count) {                /* texture taken from a drawn picture */
        bool win = s->tww | s->twh;
        int sh = 2 - (int)s->tex_mode;
        int tu0 = win || u0 < 0 || u1 > 256 ? 0 : u0, tu1 = win || u0 < 0 || u1 > 255 ? 255 : u1;
        int tv0 = win || v0 < 0 || v1 > 256 ? 0 : v0, tv1 = win || v0 < 0 || v1 > 255 ? 255 : v1;
        if (any_stale((int)s->tp_x + (tu0 >> sh), (int)s->tp_y + tv0, (tu1 >> sh) - (tu0 >> sh) + 1, tv1 - tv0 + 1)) {
            TRACE("readback: texture mode %u page %u,%u uv %d,%d-%d,%d", (unsigned)s->tex_mode, (unsigned)s->tp_x, (unsigned)s->tp_y, u0, v0, u1, v1);
            readback();
        }
    }
    if (wide) { rec_draw(buf); if (rec_on && wide_menu(buf)) rec[buf].menu = true; }
    if (!wide) touch(cx0, cy0, cx1, cy1, true);
    else if (!(all_drawn & 1 << buf)) { touch(0, buf * 240, 320, buf * 240 + 240, true); all_drawn |= (u8)(1 << buf); }

    if (deep) {
        if (buf != d_buf) depth_wipe(buf);
        if (solid && s->blend < 0) {
            float a = 0;
            for (int i = 0; i < n; i++) a += v[i].w;
            a /= (float)n;
            if (a - d_last >= D_NEW_LAYER && ++d_layer >= D_LAYERS) depth_wipe(buf);
            d_last = a;
        }
        d_seq++;
    }

    /* Semi-transparency only applies to texels with bit 15 set: draw the two kinds separately. */
    int passes = s->textured && s->blend >= 0 ? 2 : 1;
    for (int pass = 0; pass < passes; pass++) {
        for (int k = 0; k < copies; k++) {
        const WideMap *m = &maps[k];
        reserve_vtx(n);
        Batch b = { .wide = wide, .blend = pass == 1 ? -1 : s->blend, .textured = s->textured,
                    .sx0 = (s16)s->clip_x0, .sy0 = (s16)imin(s->clip_y0, 511),
                    .sx1 = (s16)(s->clip_x1 + 1), .sy1 = (s16)(imin(s->clip_y1, 511) + 1) };
        if (wide) { b.sx0 = m->c0; b.sx1 = m->c1; }
        if (deep) b.depth = b.blend >= 0 ? D_OFF : solid ? D_SOLID : D_FLAT;
        if (s->textured) {
            b.tex = get_tex(s, passes == 1 ? V_ALL : pass == 0 ? V_STP : V_OPAQUE);
            /* sprites give the coordinate after their last texel: 256 is not a wrap */
            use_area(b.tex, u0, v0, u1 == 256 ? 255 : u1, v1 == 256 ? 255 : v1);
            if (passes == 2 && pass == 0) {
                if (!(b.tex->has & 1)) passes = 1;                    /* no opaque texels */
                if (!(b.tex->has & 2)) break;                         /* no transparent ones */
            }
        }
        set_batch(&b);
        if (rec_on && wide && s->code >= W_ANCHOR && s->code < W_TILE) {
            Rec *r = &rec[buf];
            s16 ax = (s16)((int)s->code - W_ANCHOR - 1024), ay = (s16)s->flat_y;
            RecMark *q = r->nm ? &r->m[r->nm - 1] : NULL;
            if (q && q->cx == ax && q->cy == ay && q->first + q->count == vcount) q->count += n;
            else if (r->nm < MAX_MARK) r->m[r->nm++] = (RecMark){ vcount, n, ax, ay, s->flat_w };
            else r->bad = true;
        }
        for (int i = 0; i < n; i++) {
            int r = s->raw ? 128 : v[i].r, g = s->raw ? 128 : v[i].g, bl = s->raw ? 128 : v[i].b;
            put(v[i].fx * m->mul + m->add + SHIFT, v[i].fy + SHIFT, r, g, bl,
                ((float)v[i].u + 0.5f) / 256, 1 - ((float)v[i].v + 0.5f) / 256);
            Vtx *o = &vtx[vcount - 1];
            const GpuHwVtx *t = &v[i - i % 3];
            if (t[0].w > 0 && t[1].w > 0 && t[2].w > 0) { o->w = v[i].w; o->world = rec_on && m->mul != 1; if (deep) o->z = depth_of(v[i].w); }
            else if (deep && s->flat_w > 0) o->z = depth_of(s->flat_w);
        }
        }
    }
}

/* Fills in the picture area go to the graphics chip.  Larger ones (the game clears all of VRAM when
 * loading) go to the CPU copy, and what they cover completely stops being part of the target. */
static int hw_fill(int x, int y, int w, int h, uint32_t rgb) {
    bool all = x + w <= 1024 && y + h <= 512;
    for (int by = y >> 5; all && by <= (y + h - 1) >> 5; by++)
        for (int bx = x >> 5; bx <= (x + w - 1) >> 5; bx++) all = all && (blk[by][bx] & BLK_TARGET);
    if (!all) {
        all_drawn = 0;
        for (int by = 0; by < 16; by++)
            for (int bx = 0; bx < 32; bx++) {
                if (bx * 32 < x || by * 32 < y || bx * 32 + 32 > x + w || by * 32 + 32 > y + h) continue;
                if (blk[by][bx] & BLK_STALE) stale_count--;
                blk[by][bx] = 0;
            }
        return 0;
    }
    for (int yy = y, hh = h; hh > 0; yy = 0) {       /* fills wrap around the VRAM edges */
        int h1 = imin(hh, 512 - yy);
        for (int xx = x, ww = w; ww > 0; xx = 0) {
            int w1 = imin(ww, 1024 - xx);
            touch(xx, yy, xx + w1, yy + h1, true);
            reserve_vtx(6);
            int X = xx, Y1 = yy + h1;
            if (wide_on && xx < 320 && yy < 480) {
                if (yy < 240) rec_draw(0);
                if (Y1 > 240) rec_draw(1);
                reserve_vtx(6);
                Batch b = { .blend = -1, .wide = 1, .sx1 = 400, .sy1 = 480 };
                set_batch(&b);
                quad((float)xx * 1.25f, (float)yy, (float)imin(xx + w1, 320) * 1.25f, (float)imin(Y1, 480),
                     (int)(rgb & 255), (int)(rgb >> 8 & 255), (int)(rgb >> 16 & 255), 0, 0, 0, 0);
                X = 320;
            }
            if (X < xx + w1) {
                reserve_vtx(6);
                Batch b = { .blend = -1, .sx1 = 1024, .sy1 = 512 };
                set_batch(&b);
                quad((float)X, (float)yy, (float)(xx + w1), (float)Y1,
                     (int)(rgb & 255), (int)(rgb >> 8 & 255), (int)(rgb >> 16 & 255), 0, 0, 0, 0);
            }
            ww -= w1;
        }
        hh -= h1;
    }
    return 1;
}

static void hw_need_cpu(int x, int y, int w, int h) {
    if (!any_stale(x, y, w, h)) return;
    TRACE("readback: copy/read %d,%d %dx%d", x, y, w, h);
    readback();
}

static void wrote(int x, int y, int w, int h) {
    if (x < 320) hw_changes += 1000;
    all_drawn = 0;
    TRACE("upload %d,%d %dx%d", x, y, w, h);
    invalidate(x, y, w, h);
    /* keep the render target in step where it is in use */
    int bx0 = x >> 5, bx1 = (x + w - 1) >> 5, by0 = y >> 5, by1 = (y + h - 1) >> 5, all = 1;
    for (int by = by0; by <= by1; by++)
        for (int bx = bx0; bx <= bx1; bx++) {
            all &= blk[by][bx] & BLK_TARGET;
            if ((blk[by][bx] & BLK_STALE) && x <= bx * 32 && y <= by * 32 && x + w >= bx * 32 + 32 && y + h >= by * 32 + 32) {
                blk[by][bx] &= (u8)~BLK_STALE;       /* replaced as a whole */
                stale_count--;
            }
        }
    if (all) { push_rect(x, y, w, h); return; }
    for (int by = by0; by <= by1; by++)
        for (int bx = bx0; bx <= bx1; bx++) {
            if (!(blk[by][bx] & BLK_TARGET)) continue;
            int ax = imax(x, bx * 32), ay = imax(y, by * 32), ex = imin(x + w, bx * 32 + 32), ey = imin(y + h, by * 32 + 32);
            push_rect(ax, ay, ex - ax, ey - ay);
        }
}

static void hw_cpu_wrote(int x, int y, int w, int h) {
    for (int yy = y, hh = h; hh > 0; yy = 0) {
        int h1 = imin(hh, 512 - yy);
        for (int xx = x, ww = w; ww > 0; xx = 0) {
            int w1 = imin(ww, 1024 - xx);
            wrote(xx, yy, w1, h1);
            ww -= w1;
        }
        hh -= h1;
    }
}

/* save states: before one is made, VRAM gets what is only on the chip; after one is loaded, the chip
 * gets VRAM (and what was converted from the old one is forgotten) */
void gpu_pica_state(bool loaded) {
    if (!ready_) return;
    if (loaded) hw_cpu_wrote(0, 0, 1024, 512);
    else readback();
}

static const GpuHw callbacks = { hw_triangles, hw_fill, hw_need_cpu, hw_cpu_wrote, hw_in_picture };

/* ------------------------------------------------------------------ frame */
static int view_dark;
static bool view_hold, hold_new, view_below;

/* the window the game draws its texts in, and its own letters (4 bits a pixel at 896,0) */
static void window(float x, float y, float w, float h) {
    static const u8 side[3][3] = { { 0xBA, 0x8B, 0x47 }, { 0xFD, 0xEC, 0xD2 }, { 0xBA, 0x8B, 0x47 } };
    for (int i = 0; i < 3; i++) quad(x + (float)i, y + (float)i, x + w - (float)i, y + h - (float)i, side[i][0], side[i][1], side[i][2], 0, 0, 0, 0);
    x += 3; y += 3; w -= 6; h -= 6;
    put(x, y, 0xF4, 0xDF, 0xBD, 0, 0); put(x + w, y, 0xF4, 0xDF, 0xBD, 0, 0); put(x, y + h, 0xF9, 0xCF, 0x8F, 0, 0);
    put(x + w, y, 0xF4, 0xDF, 0xBD, 0, 0); put(x, y + h, 0xF9, 0xCF, 0x8F, 0, 0); put(x + w, y + h, 0xF9, 0xCF, 0x8F, 0, 0);
}

static Tex *label_tex(void) {
    GpuHwState st = { .tex_mode = 0, .tp_x = 896, .clut = 254u << 6 | 896 >> 4 };
    Tex *t = get_tex(&st, V_ALL);
    use_area(t, 0, 0, 127, 119);
    return t;
}

static void letters(Tex *t, const char *s, float x, float y, float size);
static void pause_label(Tex *t) {
    const char *s = pause_text;
    int n = (int)strlen(s);
    float x = 200 - (float)n * 8, y = 108;
    window(x - 18, y - 10, (float)n * 16 + 36, 44);
    letters(t, s, x, y, 16);
}

/* the game's letters, size points wide (and half again as high); a to z and A to Z only.  Sharp only at
 * 8 or 16 on whole points: at others some of a letter's lines are twice as thick, and where a point's
 * middle falls between two dots of the font the chip may take either, also the next letter's */
static void letters(Tex *t, const char *s, float x, float y, float size) {
    flush_batch();
    set_env(1, 1);
    C3D_TexBind(0, &t->tex);
    C3D_AlphaTest(true, GPU_GREATER, 0);
    for (; *s; s++, x += size) {
        int g = *s >= 'a' ? 0x20 + *s - 'a' : *s - 'A';
        float u = (float)((g & 15) * 8), v = (float)((g >> 4) * 12);
        quad(x, y, x + size, y + size * 1.5f, 128, 128, 128, u / 256, 1 - v / 256, (u + 8) / 256, 1 - (v + 12) / 256);
    }
    flush_batch();
}

/* a part of a render target that is also a texture */
static void whole(C3D_Tex *t, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1) {
    flush_batch();
    set_env(1, 0);
    C3D_TexSetFilter(t, GPU_NEAREST, GPU_NEAREST);
    C3D_TexBind(0, t);
    float w = (float)t->width, h = (float)t->height;
    quad(x0, y0, x1, y1, 255, 255, 255, u0 / w, v0 / h, u1 / w, v1 / h);
    flush_batch();
}

static void onto(C3D_RenderTarget *rt, const C3D_Mtx *proj) {
    flush_batch();
    rec_batch = false;
    C3D_FrameDrawOn(rt);
    C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, loc_proj, proj);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    set_blend(-1);
    set_env(0, 0);
}

void gpu_pica_view(int dark, bool hold, bool below) {
    view_dark = dark;
    if (hold && !view_hold) hold_new = true;
    view_hold = hold && hold_rt && bottom_rt;
    view_below = below && view_hold;
}

/* 24 bits a dot on the top screen, with the better 3D: no steps in the shades */
static bool top24;
#define TOP_OUT(f24) (GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT((f24) ? GX_TRANSFER_FMT_RGB8 : GX_TRANSFER_FMT_RGB5A1))
static void top_format(void) {
    if (top24 == (g_cfg.better3d != 0)) return;
    end_frame_();
    begin_frame();                                   /* (the last picture is on its way to the screen no more) */
    top24 = !top24;
    gfxSetScreenFormat(GFX_TOP, top24 ? GSP_BGR8_OES : GSP_RGB5_A1_OES);
    C3D_RenderTargetSetOutput(top_rt, GFX_TOP, GFX_LEFT, TOP_OUT(top24));
}

/* ------------------------------------------------------------------ the in-between picture */
volatile u32 mid_draws;
void gpu_pica_camera(const GpuCam *c) { cam_now = *c; cam_gen = wide_gen(); }

static void rec_switch(void) {                       /* the option was changed */
    bool on = mid_ok && g_cfg.interp && g_cfg.better3d;
    if (on == rec_on) return;
    end_frame_();
    if (on && !rec) { rec = calloc(2, sizeof *rec); if (!rec) { mid_ok = false; return; } }
    rec_on = on;
    rec_now = -1;
    begin_frame();                                   /* (nothing of the old vertices is in use any more) */
    vcount = vfirst = vsent = 0;
    vend = on ? MAX_VTX : 2 * MAX_VTX;
    if (on) for (int k = 0; k < 2; k++) rec[k] = (Rec){ .last = wide_gen() - 2, .done = true, .y = -1 };
}

/* this display area comes on screen: the picture there needs no redraw any more */
void gpu_pica_flip(const GpuDisplay *d) {
    if (!ready_ || !rec_on) return;
    rec[d->vram_y >= 240].done = true;
    rec[d->vram_y >= 240].y = d->vram_y;
}

static bool inverse(const float *m, float *o) {
    float d = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
    if (fabsf(d) < 1e-9f) return false;
    o[0] = (m[4] * m[8] - m[5] * m[7]) / d; o[1] = (m[2] * m[7] - m[1] * m[8]) / d; o[2] = (m[1] * m[5] - m[2] * m[4]) / d;
    o[3] = (m[5] * m[6] - m[3] * m[8]) / d; o[4] = (m[0] * m[8] - m[2] * m[6]) / d; o[5] = (m[2] * m[3] - m[0] * m[5]) / d;
    o[6] = (m[3] * m[7] - m[4] * m[6]) / d; o[7] = (m[1] * m[6] - m[0] * m[7]) / d; o[8] = (m[0] * m[4] - m[1] * m[3]) / d;
    return true;
}

/* what the camera halfway between c's and p's adds to (x w, y w, w, 1) of c's picture; false: it
 * stands still, or jumped */
static bool halfway(const GpuCam *c, const GpuCam *p, float D[3][4]) {
    float ri[9], M[9], K[3], turn = 0, go = 0;
    for (int k = 0; k < 9; k++) turn += fabsf(c->r[k] - p->r[k]);
    for (int k = 0; k < 3; k++) go += fabsf(c->t[k] - p->t[k]);
    if ((turn == 0 && go == 0) || turn > 0.1f || go > 600 || c->h != p->h || !inverse(c->r, ri)) return false;
    /* view to view: P' = Rm Rc^-1 (P - Tc) + Tm */
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            M[i * 3 + j] = 0;
            for (int k = 0; k < 3; k++) M[i * 3 + j] += 0.5f * (c->r[i * 3 + k] + p->r[i * 3 + k]) * ri[k * 3 + j];
        }
        K[i] = 0.5f * (c->t[i] + p->t[i]) - (M[i * 3] * c->t[0] + M[i * 3 + 1] * c->t[1] + M[i * 3 + 2] * c->t[2]);
    }
    /* in the picture's columns and lines: view = (x w - cx w) / h ..., and back */
    float h = c->h, cx = c->ofx * 1.25f + SHIFT, cy = c->ofy + SHIFT, V[3][4];
    for (int i = 0; i < 3; i++) {
        V[i][0] = M[i * 3] / h; V[i][1] = M[i * 3 + 1] / h;
        V[i][2] = M[i * 3 + 2] - (M[i * 3] * cx + M[i * 3 + 1] * cy) / h;
        V[i][3] = K[i];
    }
    for (int j = 0; j < 4; j++) {
        D[0][j] = h * V[0][j] + cx * V[2][j];
        D[1][j] = h * V[1][j] + cy * V[2][j];
        D[2][j] = V[2][j];
    }
    for (int i = 0; i < 3; i++) D[i][i] -= 1;
    return true;
}

static void set_camera(float D[3][4]) {
    for (int i = 0; i < 3; i++)
        if (D) C3D_FVUnifSet(GPU_VERTEX_SHADER, loc_cam + i, D[i][0], D[i][1], D[i][2], D[i][3]);
        else C3D_FVUnifSet(GPU_VERTEX_SHADER, loc_cam + i, 0, 0, 0, 0);
}

/* d: the display area on screen.  Draws and shows the picture between it and the next one; false:
 * there is none (a menu, a film, a cut, the game is late, nothing moves) */
bool gpu_pica_mid(const GpuDisplay *d) {
    if (!ready_ || !rec_on || view_dark || view_hold || !d->enabled || d->is_24bit || d->width != 320 || d->vram_x) return false;
    int k = d->vram_y < 240;                         /* the next picture */
    Rec *c = &rec[k], *p = &rec[!k];
    float D[3][4];
    if (c->done || c->bad || c->menu || p->menu || !c->nb || !c->has_cam || !p->has_cam || c->y < 0 || c->gen - p->gen != 2 || !buf_wide[k]) return false;
    if (!halfway(&c->cam, &p->cam, D)) return false;
    top_format();
    reserve_vtx(24);
    flush_batch();
    float oy = (float)(k * 240);

    /* the figures: like the camera, the player by half its own step */
    bool pl = fabsf(p->cam.px - c->cam.px) + fabsf(p->cam.py - c->cam.py) < 24.0f;
    int lo = 1 << 30, hi = 0;
    for (int i = 0; i < c->nm; i++) {
        RecMark *q = &c->m[i];
        float sx = 0, sy = 0;
        if (q->cx == c->cam.pcx && q->cy == c->cam.pcy) {
            if (pl) { sx = 0.5f * (p->cam.px - c->cam.px) * 1.25f; sy = 0.5f * (p->cam.py - c->cam.py); }
        } else if (q->w > 0) {
            float x = (float)q->cx * 1.25f + SHIFT, y = (float)q->cy + SHIFT, w = q->w;
            float X = (x * D[0][0] + y * D[0][1] + D[0][2]) * w + D[0][3] + x * w, Y = (x * D[1][0] + y * D[1][1] + D[1][2]) * w + D[1][3] + y * w;
            float W = (x * D[2][0] + y * D[2][1] + D[2][2]) * w + D[2][3] + w;
            if (W >= 16) { sx = X / W - x; sy = Y / W - y; }
        }
        s16 dx = (s16)lrintf(sx), dy = (s16)lrintf(sy);
        if (!dx && !dy) continue;
        for (int j = q->first; j < q->first + q->count; j++) { vtx[j].dx = dx; vtx[j].dy = dy; }
        if (q->first < lo) lo = q->first;
        if (q->first + q->count > hi) hi = q->first + q->count;
    }
    if (hi > lo) GSPGPU_FlushDataCache(vtx + lo, (u32)(hi - lo) * sizeof(Vtx));

    /* (D is for lines from 0; the bottom picture's are 240 further down) */
    for (int i = 0; i < 3; i++) D[i][2] -= D[i][1] * oy;
    for (int j = 0; j < 4; j++) D[1][j] += oy * D[2][j];
    onto(hold_rt, &proj_mid[k]);
    C3D_DepthTest(true, GPU_ALWAYS, GPU_WRITE_COLOR);
    whole(&wide_tex, 0, oy, 400, oy + 240, 0, oy, 400, oy + 240);        /* what the moved picture leaves free */
    set_camera(D);
    cur_valid = false;
    for (int i = 0; i < c->nb; i++) {
        const RecBatch *q = &c->b[i];
        int y0 = imax(q->b.sy0 - k * 240, 0), y1 = imin(q->b.sy1 - k * 240, 240);
        if (y0 >= y1) continue;
        set_state(&q->b);
        C3D_SetScissor(GPU_SCISSOR_NORMAL, (u32)q->b.sx0, (u32)y0, (u32)q->b.sx1, (u32)y1);
        C3D_DrawArrays(GPU_TRIANGLES, q->first, q->count);
        mid_draws++;
        cur = q->b;
        cur_valid = true;
    }
    set_camera(NULL);
    cur_valid = false;
    c->done = true;

    float lines = d->height > 240 ? 240 : (float)d->height, top = (float)((240 - (int)lines) / 2), y = (float)c->y - oy;
    onto(top_rt, &proj_top);
    C3D_DepthTest(true, GPU_ALWAYS, GPU_WRITE_COLOR);
    quad(0, 0, 400, 240, 0, 0, 0, 0, 0, 0, 0);
    whole(&hold_tex, 0, top, 400, top + lines, 0, y, 400, y + lines);
    gpu_stage = "waiting for the screen";
    while (C3D_FrameCounter(0) == swap_vbl) gspWaitForEvent(GSPGPU_EVENT_VBlank0, true);
    gpu_stage = "commands";
    end_frame_();
    swap_pending = true;
    return true;
}

/* submit what was drawn; show = also put this display area on the top screen */
void gpu_pica_frame(const GpuDisplay *d, bool show) {
    if (!show) { end_frame_(); rec_switch(); return; }
    top_format();
    bool on = d->enabled && d->width > 0 && d->height > 0, big = wide_on && d->vram_x == 0 && d->width == 320 && d->vram_y + d->height <= 480;
    if (on) touch(d->vram_x, d->vram_y, d->vram_x + d->width, d->vram_y + d->height, false);
    float y0 = (float)d->vram_y, lines = d->height > 240 ? 240 : (float)d->height, top = (float)((240 - (int)lines) / 2);
    bool full = big && buf_wide[d->vram_y >= 240];
    reserve_vtx(14 * 48);                            /* the screens, the pause label and the buttons below */
    Tex *label = view_dark >= 16 ? label_tex() : NULL;
    if (hold_new && hold_rt) {
        onto(hold_rt, &proj_hold);
        quad(0, 0, 400, 240, 0, 0, 0, 0, 0, 0, 0);
        if (on && big) whole(&wide_tex, full ? 0 : 40, top, full ? 400 : 360, top + lines, full ? 0 : 40, y0, full ? 400 : 360, y0 + (float)d->height);
    }
    hold_new = false;
    onto(top_rt, &proj_top);
    if (view_hold) whole(&hold_tex, 0, 0, 400, 240, 0, 0, 400, 240);
    else {
        quad(0, 0, 400, 240, 0, 0, 0, 0, 0, 0, 0);       /* black borders */
        if (on && big) whole(&wide_tex, full ? 0 : 40, top, full ? 400 : 360, top + lines, full ? 0 : 40, y0, full ? 400 : 360, y0 + (float)d->height);
        else if (on) whole(&vram_tex, 40, top, 360, top + lines, (float)d->vram_x, y0, (float)(d->vram_x + d->width), y0 + (float)d->height);
    }
    if (view_dark) {
        flush_batch();
        set_env(0, 0);
        C3D_BlendingColor((u32)(view_dark * 10) << 24);
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_CONSTANT_ALPHA, GPU_ONE_MINUS_CONSTANT_ALPHA, GPU_ONE, GPU_ZERO);
        quad(0, 0, 400, 240, 0, 0, 0, 0, 0, 0, 0);
        flush_batch();
        set_blend(-1);
        if (view_dark >= 16) pause_label(label);
    }
    if (view_below) {                                /* the game's own menu, on the bottom screen */
        onto(bottom_rt, &proj_bottom);
        quad(0, 0, 320, 240, 0, 0, 0, 0, 0, 0, 0);
        float down = (float)below_down, end = y0 + (float)d->height;
        if (on && big) whole(&wide_tex, 0, top + down, 320, top + lines, 40, y0, 360, end - down);
        if (on && big && down > 0) {                 /* above it the pattern goes on: it is the same 48 lines down and 48 dots right, */
            whole(&wide_tex, 0, top, 272, top + down, 88, end - down, 360, end);        /* and 96 dots on: 240 down is the 48 */
            whole(&wide_tex, 272, top, 320, top + down, 264, end - down, 312, end);
        }
        const char *b = below_button;
        if (b && label) {                            /* at 216,4 98x30, where ui.c looks for the finger */
            flush_batch();
            set_env(0, 0);
            window(216, 4, 98, 30);
            letters(label, b, 265 - (float)strlen(b) * 6, 10, 12);
        }
        const char *r[4];
        int n = 0;
        while (n < 4 && (r[n] = below_row[n])) n++;
        for (int i = 0; i < n && label; i++) {       /* 3 or 4 of the same width, the first and the last at the window's edges */
            float gap = n > 1 ? 6 / (float)(n - 1) : 0, w = (W_BELOW - gap * (float)(n - 1)) / (float)n, x = X_BELOW + (w + gap) * (float)i;
            int len = (int)strlen(r[i]);
            if (len > 8) len = 8;
            flush_batch();
            set_env(0, 0);
            window(x, Y_BELOW + down, w, H_BELOW);
            letters(label, r[i], floorf(x + w / 2) - (float)len * 4, Y_BELOW + down + 9, 8);
        }
    }
    flush_batch();
    /* the buffer written next may still be on screen until a VBlank has passed since the last swap */
    gpu_stage = "waiting for the screen";
    while (C3D_FrameCounter(0) == swap_vbl) gspWaitForEvent(GSPGPU_EVENT_VBlank0, true);
    gpu_stage = "commands";
    end_frame_();
    swap_pending = true;
#ifdef PICA_TRACE
    trace_mark = hw_decodes;
#endif
    TRACE("---- shown %d,%d %dx%d", d->vram_x, d->vram_y, d->width, d->height);
}

/* testing: the top screen's picture, as in its framebuffer */
const u16 *gpu_pica_top(bool *c24) {
    if (!ready_) return NULL;
    end_frame_();
    *c24 = top24;
    C3D_SyncDisplayTransfer((u32 *)top_rt->frameBuf.colorBuf, GX_BUFFER_DIM(240, 400), (u32 *)linear_copy, GX_BUFFER_DIM(240, 400), TOP_OUT(top24));
    GSPGPU_InvalidateDataCache(linear_copy, 240 * 400 * 3);
    return linear_copy;
}

const u16 *gpu_pica_low(void) {                         /* the same for the bottom one, while the game's menu is there */
    if (!ready_ || !view_below) return NULL;
    end_frame_();
    memset(linear_copy, 0, 400 * 240 * 2);
    GSPGPU_FlushDataCache(linear_copy, 400 * 240 * 2);
    C3D_SyncDisplayTransfer((u32 *)bottom_rt->frameBuf.colorBuf, GX_BUFFER_DIM(240, 320), (u32 *)linear_copy, GX_BUFFER_DIM(240, 320),
                            GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB5A1));
    GSPGPU_InvalidateDataCache(linear_copy, 240 * 400 * 2);
    return linear_copy;
}

bool gpu_pica_start(void) {
    if (!opt_renderer) return false;
    if (!C3D_Init(0x100000)) return false;
    if (!C3D_TexInitVRAM(&vram_tex, 1024, 512, GPU_RGBA8)) { LOGE("no video memory"); C3D_Fini(); return false; }
    C3D_TexSetWrap(&vram_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    vram_rt = C3D_RenderTargetCreateFromTex(&vram_tex, GPU_TEXFACE_2D, 0, -1);
    if (C3D_TexInitVRAM(&wide_tex, 512, 512, GPU_RGBA8)) {
        wide_rt = C3D_RenderTargetCreateFromTex(&wide_tex, GPU_TEXFACE_2D, 0, GPU_RB_DEPTH24_STENCIL8);
        has_depth = wide_rt != NULL;
        if (!wide_rt) wide_rt = C3D_RenderTargetCreateFromTex(&wide_tex, GPU_TEXFACE_2D, 0, -1);
    }
    if (C3D_TexInitVRAM(&hold_tex, 512, 256, GPU_RGBA8)) {
        hold_rt = C3D_RenderTargetCreateFromTex(&hold_tex, GPU_TEXFACE_2D, 0, GPU_RB_DEPTH24_STENCIL8);
        mid_ok = hold_rt != NULL && has_depth;
        if (!hold_rt) hold_rt = C3D_RenderTargetCreateFromTex(&hold_tex, GPU_TEXFACE_2D, 0, -1);
    }
    bottom_rt = C3D_RenderTargetCreate(240, 320, GPU_RB_RGBA8, -1);
    top_rt = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, -1);
    linear_copy = linearMemAlign(1024 * 512 * 2, 0x80);
    vtx = linearAlloc(2 * MAX_VTX * sizeof(Vtx));
    texs = calloc(MAX_TEX, sizeof *texs);
    if (!vram_rt || !top_rt || !wide_rt || !linear_copy || !vtx || !texs) { LOGE("not enough memory for the graphics chip"); C3D_Fini(); return false; }
    C3D_RenderTargetSetOutput(top_rt, GFX_TOP, GFX_LEFT,
        GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB5A1));
    while (ntex < MAX_TEX && linearSpaceFree() > 3 * 1024 * 1024) {
        Tex *t = &texs[ntex];
        if (!C3D_TexInit(&t->tex, 256, 256, GPU_RGBA5551)) break;
        C3D_TexSetFilter(&t->tex, GPU_NEAREST, GPU_NEAREST);
        C3D_TexSetWrap(&t->tex, GPU_REPEAT, GPU_REPEAT);
        t->dirty_lo = ~0u;
        ntex++;
    }
    if (ntex < 8) { LOGE("not enough memory for textures"); C3D_Fini(); return false; }
    dvlb = DVLB_ParseFile((u32 *)vshader_shbin, vshader_shbin_size);
    shaderProgramInit(&program);
    shaderProgramSetVsh(&program, &dvlb->DVLE[0]);
    loc_proj = shaderInstanceGetUniformLocation(program.vertexShader, "projection");
    loc_cam = shaderInstanceGetUniformLocation(program.vertexShader, "camera");
    Mtx_Ortho(&proj_vram, 0, 1024, 0, 512, -1, 1, true);       /* render target line y = VRAM line y */
    Mtx_Ortho(&proj_wide, 0, 512, 0, 512, -1, 1, true);
    Mtx_Ortho(&proj_hold, 0, 512, 0, 256, -1, 1, true);
    for (int k = 0; k < 2; k++) Mtx_Ortho(&proj_mid[k], 0, 512, (float)(k * 240), (float)(k * 240 + 256), -1, 1, true);
    Mtx_OrthoTilt(&proj_bottom, 0, 320, 240, 0, -1, 1, true);
    if (bottom_rt) C3D_RenderTargetSetOutput(bottom_rt, GFX_BOTTOM, GFX_LEFT,
        GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB565));
    Mtx_OrthoTilt(&proj_top, 0, 400, 240, 0, -1, 1, true);
#ifdef TEST_DIRTY       /* what the console may have left in the registers */
    for (int i = 0; i < 3; i++) C3D_FVUnifSet(GPU_VERTEX_SHADER, loc_cam + i, 0.1f, -0.15f, 0.2f, 30.0f);
#endif
    for (int i = 0; i < 64; i++) {
        morton_x[i] = (u8)((i & 1) | (i >> 1 & 2) | (i >> 2 & 4));
        morton_y[i] = (u8)((i >> 1 & 1) | (i >> 2 & 2) | (i >> 3 & 4));
    }
    LOGI("graphics chip: %d textures%s", ntex, !has_depth ? ", no depth buffer" : mid_ok ? "" : ", no in-between pictures");
    g_gpu_hw = &callbacks;
    wide_on = true;
    ready_ = true;
    return true;
}

void gpu_pica_stop(void) {
    if (!ready_) return;
    end_frame_();
    g_gpu_hw = NULL;
    ready_ = false;
    C3D_Fini();
}

/* the chip hangs: what it was given last */
void gpu_pica_report(FILE *f) {
    fprintf(f, "chip: frame %lu, in_frame %d, swap pending %d, screen 24 bits %d, vertices %d-%d (limit %d), command buffer %.2f, draws %lu, decodes %lu, readbacks %lu, linear free %lu, vram free %lu\n",
            (unsigned long)frame_no, in_frame, swap_pending, top24, vfirst, vcount, vend, (double)C3D_GetCmdBufUsage(), (unsigned long)hw_draws, (unsigned long)hw_decodes,
            (unsigned long)hw_readbacks, (unsigned long)linearSpaceFree(), (unsigned long)vramSpaceFree());
    float lo[4] = { 1e30f, 1e30f, 1e30f, 1e30f }, hi[4] = { -1e30f, -1e30f, -1e30f, -1e30f };
    int odd = 0;
    for (int i = 0; vtx && i < vcount; i++) {
        const float *p = &vtx[i].x;
        for (int k = 0; k < 4; k++) { if (p[k] < lo[k]) lo[k] = p[k]; if (p[k] > hi[k]) hi[k] = p[k]; if (!(fabsf(p[k]) < 1e9f)) odd++; }
    }
    fprintf(f, "x %g to %g, y %g to %g, z %g to %g, w %g to %g, odd %d\n", (double)lo[0], (double)hi[0], (double)lo[1], (double)hi[1], (double)lo[2], (double)hi[2], (double)lo[3], (double)hi[3], odd);
    u32 v = 0;                                       /* 3dbrew, GPU/External Registers: busy bits, the running list */
    if (R_SUCCEEDED(GSPGPU_ReadHWRegs(0x400034, &v, 4))) fprintf(f, "busy %08lX", (unsigned long)v);
    if (R_SUCCEEDED(GSPGPU_ReadHWRegs(0x4018F0, &v, 4))) fprintf(f, ", list %08lX", (unsigned long)v);
    if (R_SUCCEEDED(GSPGPU_ReadHWRegs(0x4018E0, &v, 4))) fprintf(f, ", size %08lX", (unsigned long)v);
    fprintf(f, "\n");
    FILE *d = vtx ? fopen(DATA_DIR "freeze_vtx.bin", "wb") : NULL;
    if (d) { fwrite(vtx, sizeof(Vtx), (size_t)vcount, d); fclose(d); }
}
