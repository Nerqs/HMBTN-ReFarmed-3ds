/* PS1 GPU: GP0/GP1 command processor with an exact software rasterizer over 1MB VRAM.
 * All commands complete instantly (the GPU is always "ready"). */
#pragma once
#include <stdint.h>
#include <stddef.h>

void     gpu_init(void);
void     gpu_write_gp0(uint32_t v);       /* write to 1F801810h */
void     gpu_write_gp1(uint32_t v);       /* write to 1F801814h */
uint32_t gpu_read_data(void);             /* read  from 1F801810h (GPUREAD) */
uint32_t gpu_read_status(void);           /* read  from 1F801814h (GPUSTAT) */

/* DMA channel 2 helpers (called by the DMA controller) */
void     gpu_dma_write(const uint32_t *src, int words);   /* block mode CPU->GPU (GP0) */
void     gpu_dma_read(uint32_t *dst, int words);          /* block mode GPU->CPU (GPUREAD) */

/* Timing hooks from the scheduler */
void     gpu_vblank(void);                /* called at start of vblank (toggles interlace field) */
void     gpu_set_line_parity(int odd);    /* GPUSTAT.31 for non-interlaced modes */

/* Display output */
typedef struct {
    int enabled;          /* display enabled (GP1(03h)) */
    int vram_x, vram_y;   /* display area start in VRAM (GP1(05h)) */
    int width, height;    /* visible resolution in pixels (from horizontal/vertical range + mode) */
    int is_24bit;
    int interlaced;
    int pal;
    int hres_mode;        /* raw GPUSTAT bits 16-18 */
} GpuDisplay;
void     gpu_get_display(GpuDisplay *d);
/* Convert the visible display area to 0xAARRGGBB pixels; out must hold 1024*512*n*n
 * entries (n = gpu_upscale()). Returns width/height actually written (row stride = *w). */
void     gpu_render_display(uint32_t *out, int *w, int *h);

/* Internal resolution: n = 2..4 also draws into an n-times larger copy of VRAM that
 * gpu_render_display shows; 1 = off (default). The native VRAM is unaffected either way. */
void     gpu_set_upscale(int n);
int      gpu_upscale(void);
/* Band workers: n threads draw the upscaled polygons, each a share of the rows (the same
 * picture as drawn by the GPU alone); 0 = none. Call after gpu_set_upscale. */
void     gpu_set_threads(int n);
int      gpu_threads(void);

/* Frame interpolation (prototype; needs upscaling and PGXP). gpu_set_camera gives the camera of
 * the frame being built (the GTE matrix at the player's projection). For every shown picture the
 * frontend calls gpu_render_interp (0: show gpu_render_display), then gpu_interp_prepare: 1 = run
 * gpu_interp_work(0 .. INTERP_WORKERS - 1) (a band of the picture each, on worker threads) before
 * the next gpu_render_interp, or call gpu_interp_late (the workers aren't done: that picture is
 * not shown). */
#define INTERP_WORKERS 3
extern int g_interp;
void     gpu_interp_enable(void);
void     gpu_set_camera(const int16_t r[9], int32_t tx, int32_t ty, int32_t tz, uint32_t h, int32_t ofx, int32_t ofy);
int      gpu_render_interp(uint32_t *out, int *w, int *h);
int      gpu_interp_prepare(void);
void     gpu_interp_work(int part);
void     gpu_interp_late(void);

/* PGXP (upscaled display only): sub-pixel positions of GTE-projected vertices. The recompiled
 * SWC2 of a screen XY register tags that RAM word with gpu_pgxp_store(); the GPU DMA sets
 * g_gp0_addr to the RAM address of each word it sends, and a polygon vertex whose word still
 * holds the tagged value is drawn at the precise position (and depth, for g_pgxp_persp). */
extern int      g_pgxp;           /* precise vertices (needs upscaling) */
extern int      g_pgxp_persp;     /* perspective-correct textures (needs g_pgxp) */
extern int      g_pgxp_cracks;    /* close the cracks between models (needs g_pgxp; set before gpu_set_upscale) */
extern double   g_depth_margin;   /* depth test (3D after a 2D object): its margin, 0 = off; before gpu_set_upscale */
extern int      g_truecolor;      /* upscaled picture's shading in 8 bits a channel, not 5; before gpu_set_upscale */
extern int      g_smooth_shading; /* neighbouring 3D polygons' corners averaged (needs g_pgxp; gpu_smooth_scan) */
void gpu_smooth_scan(uint32_t addr, const uint8_t *ram, uint32_t h, int32_t ofx, int32_t ofy);  /* a list the GPU is about to walk, the GTE's H, OFX, OFY */
extern uint32_t g_gp0_addr;       /* RAM address of the GP0 word being written, ~0 = none */
void     gpu_pgxp_store(uint32_t addr, uint32_t value, int ok, float x, float y, float w);

/* PGXP for 2D sprites placed at projected points: gpu_sprite_anchor records the sub-pixel
 * offset (precise - whole) of a projected anchor; gpu_sprite_begin(x, y) selects the offset of
 * that anchor (g_sprite_on = found) for the following gpu_sprite_tag calls, which tag RAM words
 * of the sprite being built (or drop an old sprite tag when no anchor was found). A sprite
 * rectangle whose position word carries a matching tag (or a quad whose corners all do) is
 * drawn shifted by the offset in the upscaled copy (rigidly, so the pixel art stays crisp).
 * With g_sprite_depth it is also scaled by the anchor's depth scale s about the anchor, and with
 * g_sprite_ws != 1 (widescreen) squeezed horizontally about it, like the GTE squeezes the world. */
extern int g_sprite_tags;         /* anchors and sprite tags are recorded (pgxp or widescreen; upscaled) */
extern int g_sprite_on;
extern int g_sprite_depth;        /* scale tagged sprites with depth (needs g_pgxp) */
extern float g_sprite_ws;         /* horizontal squeeze of tagged sprites, 1 = none */
/* s: depth scale for the anchor's own ground level, z: its depth; player: 1 = the anchor is the
 * player's, 2 = the player's at the projection centre (the camera follows it: its level is the
 * reference for every depth scale), 3 = the second farmer's (p2.c; only for what it holds) */
void     gpu_sprite_anchor(int x, int y, float dx, float dy, float s, float z, int player);
void     gpu_sprite_begin(int x, int y);
void     gpu_sprite_alias(int ax, int ay, int bx, int by);   /* point b uses anchor a (offset, scale, centre) */
void     gpu_held_begin(int on);  /* tag what the player holds with the player's anchor (on = 0: drop; 2: the second farmer's) */
extern int g_held_call;           /* the player's held object is being drawn */
extern int g_item_call;           /* an item on (or thrown to) the ground is being drawn */
extern int g_above_call;          /* a balloon or the "Here!" hand: drawn above a character's anchor */
extern int g_shadow_call, g_shadow_x, g_shadow_y;   /* a shadow drawn at a character's point (800248E8) */
/* Widescreen: g_menu_tile is set while a full-screen menu's background is tiled (or the title
 * screen's drawn) to the pattern's period across in pixels; its tiles are tagged
 * (gpu_menu_begin) and repeated to fill the wide picture, and gpu_display_menu says the picture
 * shown is such a screen. -1: a sprite of a screen with no background to repeat (the Natsume
 * logo over a plain screen clear), which keeps its 4:3 shape on the wide screen; -2: the same, but
 * the sides beside the quads at its left and right edges are white (the map, in its clouds). */
extern int g_menu_tile;
void     gpu_menu_begin(int period);
int      gpu_display_menu(void);
void     gpu_sprite_tag(uint32_t addr, uint32_t value);
/* Widescreen HUD: the following gpu_sprite_tag calls (on = 1) tag the HUD, which is squeezed by
 * g_sprite_ws about the middle of the drawing area while g_scene_3d says the picture is a 3D
 * scene (shown wide; NULL = always), or (on = 0) drop old tags. */
void     gpu_hud_begin(int on);
extern int (*g_scene_3d)(void);
extern int g_hud_call;            /* the HUD icon routine is calling the sprite builder */

/* Texture packs (texpack.c; upscaled display only): images drawn in the upscaled copy instead of
 * the texels of 2D sprites (quads built at a projected point, every textured rectangle), found by a
 * key of the texels (texpack_key: the size and the 16-bit texels of the sprite's UV box).
 * texpack_load reads every <key>.png in a folder (g_texpack:
 * any there); texpack_find is safe on any thread once loaded. With g_texdump (texpack_dump_to), the
 * GPU writes each texture it could replace to <folder>/<key>.png (texpack_dump). */
/* px: as texels, 0 = transparent (alpha below 128). a, pc: an image whose see-through pixels aren't all
 * wholly so (smooth edges): each pixel's alpha, and the colour of each one that isn't wholly see-through
 * (black 0421h, as px); NULL for the others. The upscaled copy blends those pixels over what is there. */
/* mc, ma, mw, mh: its smaller copies (mip levels 1 .. nmip, each half the one before, colours weighted
 * by alpha), for g_smooth_sprites where it is drawn smaller than it is; [0] unused */
/* c8, m8: with g_truecolor, each pixel's own colour, 0xBBGGRR (the image's 8 bits, not px's 5), and
 * its mip levels' (as mc); NULL without. Which pixels show still comes from px, pc and a. */
#define TEX_MIPS 12
typedef struct {
    uint64_t key; int w, h; uint16_t *px; uint16_t *thin; uint8_t *a; uint16_t *pc;
    int nmip; int mw[TEX_MIPS], mh[TEX_MIPS]; uint16_t *mc[TEX_MIPS]; uint8_t *ma[TEX_MIPS];
    uint32_t *c8; uint32_t *m8[TEX_MIPS];
    int64_t stamp;          /* its file's hash (texpack_reload) */
} TexImage;
extern int g_texpack, g_texdump;
/* 1: the palettes the game ships broken are mended as they are uploaded (gpu.c art_fixes) */
extern int g_artfix;
/* HD images (g_hd_images): a replaced rectangle whose image has more pixels than the upscaled copy
 * shows (the redrawn portraits below upscale 4) is drawn there with texpack_thin's image (its
 * opaque part shrunk by rad pixels, so none of it shows around the HD copy), and the GPU keeps
 * where it is (gpu_hd_pieces): the frontend shows it again over the picture at the window's own
 * resolution, the parts of it nothing was drawn over since (the text box, a fade). */
extern int g_hd_images;
/* 1: texture pack images are filtered where they are drawn scaled (bilinear, their alpha too): smooth
 * edges, also on an image with the game's own resolution drawn 4x. 0: nearest, each image pixel a block.
 * Partly see-through pixels (TexImage a) are blended either way. */
extern int g_smooth_sprites;
const uint16_t *texpack_thin(const TexImage *r, int rad);   /* safe on any thread; rad: the same each time */
typedef struct {
    const TexImage *img;
    float x0, y0, x1, y1;   /* a piece of it, in the pixels of the picture gpu_render_display made */
    float u0, v0, u1, v1;   /* the same piece in the image's pixels */
} HdPiece;
int      gpu_hd_pieces(HdPiece *out, int max);   /* for the picture shown now; returns how many */
int      texpack_load(const char *dir);
/* Button prompts (texpack.c): g_btnstyle 0 none, 1 new PS, 2 Xbox, 3 PC keys (hmbtn.ini buttonprompts).
 * texpack_buttons reads the style's images from dir (button-styles), for xbox and pc the ones named
 * by bind (the first binding of cross, circle, square, triangle, l1, r1, l2, r2), and returns how many.
 * texpack_glyph: which glyph a 4-bit w x h texture whose indices are idx is, -1 none: 0-7 a PS button's
 * (texpack_button: its image, or NULL), 8-11 the letters L R 1 2 (texpack_pair: pair 0-3 = l1 r1 l2 r2,
 * half 0 the letter's, 1 the digit's). */
extern int g_btnstyle;
int      texpack_buttons(const char *dir, int style, const char *const bind[8]);
int      texpack_glyph(int w, int h, const uint16_t *idx);
const TexImage *texpack_button(int g);
const TexImage *texpack_pair(int pair, int half);
void     texpack_dump_to(const char *dir);
uint64_t texpack_key(int w, int h, const uint16_t *px);
const TexImage *texpack_find(uint64_t key);
void     texpack_dump(uint64_t key, int w, int h, const uint16_t *px);
int      texpack_write_png(const char *path, int w, int h, const uint16_t *px);   /* any texels, as RGBA (0 transparent); 1 = written */
/* 3D texture packs (g_texpack3d, g_texdump3d; texpack_load3d, texpack_dump3d_to): images drawn
 * instead of the textures of 3D polygons (every corner with a PGXP depth, not a sprite), found by the
 * key texpack_key3d of the uploaded image the polygon reads (gpu.c Up3: its texels' hash), its
 * palette (the colours of the indices the image uses) and texel size. The files are named
 * <image>-<palette>-<bits>-<x>-<y>-<w>x<h>.png, x .. h where the image was in VRAM (halfwords):
 * texpack_hints3d, to find the images again after a save state is loaded. */
typedef struct { uint64_t u; int16_t x, y, w, h; } TexHint;
extern int g_texpack3d, g_texdump3d;
int      texpack_load3d(const char *dir);
void     texpack_dump3d_to(const char *dir);
uint64_t texpack_key3d(uint64_t u, uint32_t pal, int bits);
const TexImage *texpack_find3d(uint64_t key);
const TexHint *texpack_hints3d(int *n);
void     texpack_places3d(const char *dir);     /* only the places in dir's names (the dumps') */
void     texpack_dump3d(uint64_t key, const char *name, int w, int h, const uint16_t *px);
/* Reloading (Ctrl+R): the folders texpack_load, texpack_load3d, texpack_places3d and texpack_dump3d_to
 * read, read again; an image whose file is as it was is kept, a changed or new one read. Only where no
 * other thread looks for images (no in-between picture being drawn). g_texpack_gen: +1 each time, so
 * caches of images (the GPU's, Vulkan's) drop what they made before. Returns the 2D images, *n3 the 3D. */
int      texpack_reload(int *n3);
extern unsigned g_texpack_gen;
/* Ctrl+T: the texture packs off (the game's own textures, to compare) or on again (as reloading does,
 * between pictures). Returns 1: on. A reload turns them on. */
int      texpack_toggle(void);

const uint16_t *gpu_vram(void);           /* 1024x512 16-bit VRAM (debug / screenshots) */
#ifdef __3DS__
const uint16_t *gpu_vram_rect(int x, int y, int w, int h);   /* gpu_vram, for reading only that rectangle */
#endif
uint32_t gpu_changes(void);       /* changes when anything that can alter the picture shown does */

/* The second view (--p2, p2view.c): a second GPU (gpu_view2.c, the names above with view2_ before
 * them) shown in a second window. g_gpu_route: 0 = what the GPU is sent goes to the GPU only, 1 = to
 * both, 2 = to the second only. */
extern int g_gpu_route;
extern int (*g_view2_built)(void);   /* the second GPU will draw lists the second view's run built */
extern uint32_t view2_g_gp0_addr;
extern int view2_g_pgxp, view2_g_pgxp_persp, view2_g_pgxp_cracks, view2_g_sprite_tags, view2_g_sprite_depth;
extern float view2_g_sprite_ws;
extern int (*view2_g_scene_3d)(void);
void     view2_gpu_init(void);
void     view2_gpu_set_upscale(int n);
int      view2_gpu_upscale(void);
void     view2_gpu_set_threads(int n);
int      view2_gpu_threads(void);
extern int view2_g_interp;           /* its own in-between pictures (gpu_interp_*), on as the game's */
void     view2_gpu_interp_enable(void);
int      view2_gpu_render_interp(uint32_t *out, int *w, int *h);
int      view2_gpu_interp_prepare(void);
void     view2_gpu_interp_work(int part);
void     view2_gpu_interp_late(void);
void     view2_gpu_write_gp0(uint32_t v);
void     view2_gpu_write_gp1(uint32_t v);
const uint16_t *view2_gpu_vram(void);
uint32_t view2_gpu_read_data(void);
uint32_t view2_gpu_read_status(void);
void     view2_gpu_vblank(void);
void     view2_gpu_set_line_parity(int odd);
void     view2_gpu_get_display(GpuDisplay *d);
int      view2_gpu_hd_pieces(HdPiece *out, int max);
void     view2_gpu_render_display(uint32_t *out, int *w, int *h);
uint32_t view2_gpu_changes(void);
int      view2_gpu_display_menu(void);
void     view2_gpu_pgxp_store(uint32_t addr, uint32_t value, int ok, float x, float y, float w);
void     view2_gpu_sprite_anchor(int x, int y, float dx, float dy, float s, float z, int player);
void     view2_gpu_sprite_begin(int x, int y);
void     view2_gpu_held_begin(int on);
void     view2_gpu_menu_begin(int period);
void     view2_gpu_hud_begin(int on);
void     view2_gpu_sprite_alias(int ax, int ay, int bx, int by);
void     view2_gpu_sprite_tag(uint32_t addr, uint32_t value);
void     view2_gpu_set_camera(const int16_t r[9], int32_t tx, int32_t ty, int32_t tz, uint32_t h, int32_t ofx, int32_t ofy);

size_t   gpu_state_size(void);
void     gpu_save_state(void *dst);
void     gpu_load_state(const void *src);
