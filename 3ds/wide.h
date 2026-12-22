/* The 400x240 picture (wide_3ds.c). */
#pragma once
#include <3ds.h>
typedef struct { float mul, add; s16 c0, c1; } WideMap;     /* x' = x * mul + add, shown in columns c0..c1 */
enum { MAX_COPIES = 8 };
enum { W_SOLID = 4, W_ANCHOR = 8, W_TILE = 4096 };          /* codes: a precise corner; a figure's point; a menu's tile */
typedef struct { s16 dx, dy; float w; } Prec;               /* what the GTE rounded off (1/256 dot), the depth (0: unknown) */
/* the camera of a picture (world to view: r, t; projection: h, ofx, ofy) and its player's point */
typedef struct { float r[9], t[3], h, ofx, ofy, px, py; s32 pcx, pcy; } GpuCam;
void gpu_thread_camera(const GpuCam *c);
void gpu_pica_camera(const GpuCam *c);
extern bool wide_on, buf_wide[2];
/* the game's thread */
void wide_start(void);
void wide_frame(void);
typedef struct { u16 code, check; } WideTag;
extern WideTag *wide_tags;                                  /* one per word of the game's memory */
static inline u16 wide_check(u32 v) { return (u16)(v ^ v >> 16 ^ 0x5A5A); }
static inline u16 wide_tag(u32 addr, u32 value) {           /* what the word at addr belongs to */
    if (!wide_tags || addr == 0xFFFFFFFFu) return 0;
    const WideTag *t = &wide_tags[(addr & 0x1FFFFCu) >> 2];
    return t->code && t->check == wide_check(value) ? t->code : 0;
}
extern Prec *wide_prec;                                     /* one per word of the game's memory, for W_SOLID and W_ANCHOR */
/* the drawing thread */
void wide_scene(int on);
void wide_vblank(void);
bool wide_menu(int buf);                                     /* the picture being drawn there is a menu */
u32  wide_gen(void);                                         /* VBlanks */
int  wide_map(u16 code, int x0, int x1, int buf, int offs, WideMap *m);
extern const Prec *gp0_prec;
extern const u16 *gp0_codes;                                /* the codes of the words given to gpu_dma_write */
