/* Nintendo 3DS Citro3D Hardware PS1 GPU Renderer for HMBTN-ReFarmed.
 *
 * Implements the vk_renderer.h interface so gpu.c feeds all GP0 commands,
 * PGXP floating-point vertices (prec), widescreen/sprite transforms (VkXform),
 * texture pack / portrait replacements (VkRep), and HD overlays (VkHdPiece)
 * directly to the PICA200 GPU.
 *
 * Key design choices for 3DS hardware:
 *  - Runs with g_vk >= 2 and g_vk_cpu_off = 1: gpu.c skips slow CPU polygon
 *    rasterization while keeping native 1MB VRAM updated for texture/CLUT reads.
 *  - Records PS1 primitives per display buffer (buf 0: y<240, buf 1: y>=240,
 *    buf 2: interp replay target) and executes them on PICA200 inside C3D_FrameBegin.
 *  - Uses a 48-slot LRU cache of 256x256 GPU_RGBA5551 Morton-tiled textures in
 *    linear FCRAM with per-page and per-CLUT-row dirty generation tracking.
 *  - Uses PICA200 hardware TEVSCALE_2 for exact PS1 0..2x color modulation,
 *    hardware alpha test for PS1 0x0000 transparency, hardware blending for all
 *    4 PS1 semi-transparency modes, and PGXP perspective-correct W in psx.v.pica.
 */
#include "c3d_renderer.h"
#include "port.h"
#include "psx_shbin.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int g_pgxp_persp, g_pgxp_cracks;
extern double g_depth_margin;
extern int g_truecolor;
extern unsigned g_texpack_gen;

volatile u32 hw_changes, hw_draws, hw_decodes, hw_readbacks, hw_wait;
volatile float hw_gpu_ms;

int g_vk = 0;
int g_vk_cpu_off = 0;

/* ------------------------------------------------------------------ constants */
#define MAX_VERTS       24576   /* per display buffer slot (~672 KB each) */
#define MAX_BATCHES     4096    /* draw calls per buffer slot */
#define TEX_CACHE_SLOTS 64      /* preallocated at init: 64 * 128 KB = 8 MB linear FCRAM */
/* the cache grows past the preallocated slots (one 128 KB texture at a time) when a frame
 * needs more textures than it holds -- the town draws 70-100 different texpage+CLUT pairs, and with
 * 64 slots every frame evicted textures it had just resolved (rebuilding 10-17 per frame, and
 * drawing earlier batches with a texture rewritten under them). It stops while linear memory is
 * short (TEX_LINEAR_RESERVE kept free) or at TEX_CACHE_MAX (New 3DS) / TEX_CACHE_MAX_OLD. */
#define TEX_CACHE_MAX     192
#define TEX_CACHE_MAX_OLD 96
#define TEX_LINEAR_RESERVE (6u * 1024u * 1024u)
#define TEX_RECENT_FRAMES 4         /* a slot used this recently is not evicted while the cache can grow */
#define REP_CACHE_SLOTS 24      /* texture pack / HD portrait cache */
#define NUM_SLOTS       3       /* 0: y<240, 1: y>=240, 2: interp target */

/* Vertex format matching psx.v.pica */
typedef struct {
    float x, y, z, w;
    float u, v;
    uint32_t color;             /* 0xAABBGGRR (GPU_UNSIGNED_BYTE x 4) */
} PsxVertex;

typedef struct {
    uint32_t first_vert;
    uint16_t vert_count;
    uint8_t  prim_type;         /* GPU_TRIANGLES */
    uint8_t  textured;          /* 0 = flat/gouraud, 1 = PS1 texpage, 2 = VkRep/HD */
    uint8_t  raw;               /* 1 = no color modulation */
    uint8_t  abe;               /* 1 = semi-transparent */
    uint8_t  abr;               /* 0..3 blend mode */
    uint8_t  tex_mode;          /* 0=4bpp, 1=8bpp, 2=15bpp */
    uint8_t  depth;             /* D_*: how it takes part in the depth test (not when it blends) */
    uint32_t ext;               /* the texture window (GP0 E2h's 20 bits), and in the copy presented which texels: V_* << 20 */
    uint16_t tp_x, tp_y;        /* texpage origin in PS1 VRAM */
    uint16_t clut_x, clut_y;    /* CLUT origin in PS1 VRAM */
    int16_t  clip_x0, clip_y0, clip_x1, clip_y1; /* scissor in buffer-local coords */
    int16_t  rep_slot;          /* textured == 2: a rep handle (rep_handle) while recorded */
    int16_t  tslot;             /* in the copy presented: the texture cache slot (1) or rep cache slot (2) */
} DrawBatch;

typedef struct {
    PsxVertex *verts;
    uint32_t   nverts;
    DrawBatch  batches[MAX_BATCHES];
    float      uvbox[MAX_BATCHES][4];   /* each batch's u0, u1, v0, v1, kept as recorded (tex_box_pieces) */
    uint32_t   nbatches;
    uint32_t   clear_color;     /* 0xRRGGBBAA */
    int        base_y;          /* 0 or 240 */
    bool       has_draw;
    bool       dirty_reset;     /* reset on next draw after being presented */
    uint8_t    depth;           /* the primitive being recorded: its batch's */
    uint32_t   ext;
    /* the depth test (depth_of) */
    bool       d_any;
    int        d_layer, d_layer_max;
    uint32_t   d_seq;
    float      d_last;
} CmdSlot;

enum { D_OFF, D_SOLID, D_FLAT, D_WIPE };    /* DrawBatch.depth: no depth; tested, written; written; the buffer emptied */

/* GP0 drawing state per target (0 = main, 1 = interp) */
typedef struct {
    unsigned tp_x, tp_y, abr, tex_mode, flip_x, flip_y;
    uint32_t win;
    int offx, offy;
    int e3x, e3y, e4x, e4y;
    int pl_gouraud, pl_abe, pl_count;
    uint32_t pl_words[2];
    float pl_x, pl_y;
    uint32_t pl_col;
    uint8_t mask_set;           /* E6h bit 0: what is written gets the mask bit */
} Gp0State;

/* PS1 Texpage + CLUT cache entry */
typedef struct {
    bool     allocated;
    bool     used;
    uint8_t  tex_mode;
    uint16_t tp_x, tp_y;
    uint16_t clut_x, clut_y;
    uint32_t ext;
    uint32_t page_gen;
    uint32_t clut_gen;
    uint32_t last_frame;
    uint64_t valid;             /* converted 32x32 pieces, bit py * 8 + px */
    uint16_t clut_raw[256];     /* the CLUT's VRAM words it was converted with (16 / 256) */
    C3D_Tex  tex;
} TexCacheEntry;

/* Replacement / HD Portrait texture cache entry */
typedef struct {
    bool     used;
    uint64_t key;
    unsigned gen;
    int      w, h;
    int      tex_w, tex_h;
    uint32_t last_frame;
    C3D_Tex  tex;
} RepCacheEntry;

/* ------------------------------------------------------------------ state */
static bool g_c3d_inited = false;
static C3D_RenderTarget *g_top_target = NULL;
static C3D_RenderTarget *g_bot_target = NULL;    /* the game's own menus, while the bottom screen shows them */
static C3D_Tex g_hold_tex;               /* the picture the top screen keeps meanwhile */
static C3D_RenderTarget *g_hold_target = NULL;
static volatile int t3_held;
static volatile int t3_target;          /* the top screen's third buffer (t3_*, below) */
static const void *t3_front;

static DVLB_s *g_dvlb = NULL;
static shaderProgram_s g_prog;
static int g_uloc_proj = -1;
static C3D_AttrInfo g_attr;
static C3D_BufInfo  g_buf;

static CmdSlot  g_slots[NUM_SLOTS];
static CmdSlot  g_half;                 /* the in-between picture's second half, when the GPU worker records it (target 2) */
static bool     g_half_clear;           /* ... it began with a clear of the whole buffer */
static Gp0State g_st[3];
static __thread int g_cur_target = 0;   /* 0 = main, 1 = interp; per thread: the game's thread records 0, the presentation thread the replay's 1 */
static int      g_scale = 2;

/* Display info captured at vkr_vblank */
static int g_disp_shown = 0;
static int g_disp_x = 0, g_disp_y = 0, g_disp_w = 320, g_disp_h = 240;
static int g_present_slot = 0;      /* slot to draw on top screen */
static int g_interp_ready = 0;      /* 1 if interp slot 2 has a picture */
static int g_use_interp_slot = 0;

/* work the game's thread hands to the presentation thread (c3d_defer): it runs there after the
 * thread has drawn the frame it was given. NULL when none is pending. */
static void (*g_rt_deferred)(void);
static bool g_rt_on;               /* the presentation thread runs (rt_start) */
static LightEvent g_rt_replay;     /* see c3d_replay_wait */

/* VRAM dirty generation tracking */
static uint32_t g_vram_page_gen[16][2];
static uint32_t g_vram_clut_gen[512][16];
static uint32_t g_vram_gen;
static u32 g_present_vblank;
static uint32_t g_frame_seq = 1;

static TexCacheEntry g_tex_cache[TEX_CACHE_MAX];
static int g_tex_nslots = 0;          /* slots in use (allocated textures): 0..g_tex_cap */
static int g_tex_cap = TEX_CACHE_MAX; /* TEX_CACHE_MAX_OLD on the Old 3DS */
static unsigned g_tex_miss;           /* lookups that took a slot (tex_quick_get) */
static RepCacheEntry g_rep_cache[REP_CACHE_SLOTS];

/* Hash index over the tex cache: chains of used slots per bucket (slot + 1; 0 = empty/end), so a
 * lookup is a short chain walk instead of a scan of all 64 slots. Invariant: a chain holds exactly
 * the used slots of that key; every key change unlinks first (tex_hash_unlink), and every
 * invalidate-all clears the buckets. */
#define TEX_HASH_BUCKETS 128
static int16_t g_tex_bucket[TEX_HASH_BUCKETS];
static int16_t g_tex_next[TEX_CACHE_MAX];

/* HD overlay pieces queued for current frame */
#define MAX_HD_OVERLAY 16
static VkHdPiece g_hd_overlay[MAX_HD_OVERLAY];
static int       g_hd_overlay_n = 0;

/* the frame being shown (see Presentation below) */
typedef struct {
    PsxVertex *verts;               /* linear memory, for the GPU */
    uint32_t   nverts;
    DrawBatch  batches[MAX_BATCHES];
    uint32_t   nbatches;
} PresSlot;

typedef struct {
    int wide, sync_draw;
    int dark;                       /* 0-16, the pause: 16 with its label (c3d_view) */
    bool hold, hold_new, below;     /* the top keeps its picture (from now on); the game's goes below */
    int label;                      /* the texture cache slot of the game's letters, -1: none */
    /* top screen */
    bool top_draw;                  /* a picture to draw (else only the clear) */
    uint32_t clear_color;
    int disp_x, disp_y, disp_w, disp_h, scale;
    /* HD overlay pieces: the quads and their rep cache slots */
    int hd_n;
    PsxVertex hd_q[MAX_HD_OVERLAY * 6];
    int hd_slot[MAX_HD_OVERLAY];
    bool title_draw;                /* the bottom screen: the title's art, or the memory card's wallpaper */
} PresFrame;

static PresSlot  g_pres_top, g_pres_title;
static PresFrame g_pres;
#define OV_VERTS 1024
static PsxVertex *g_ov;             /* what is drawn over the pictures: written while the chip is idle */
static int g_ov_n;

/* Stats */
static int g_stat_draws = 0;
static int g_stat_verts = 0;

static s32 g_main_prio = 0x30;          /* the game's thread's priority (the presentation thread's is one above) */
static void slot_push_tri(CmdSlot *s, const PsxVertex v[3],
                          uint8_t textured, uint8_t raw, uint8_t abe, uint8_t abr,
                          uint8_t tex_mode, uint16_t tp_x, uint16_t tp_y,
                          uint16_t clut_x, uint16_t clut_y,
                          int16_t cx0, int16_t cy0, int16_t cx1, int16_t cy1,
                          int16_t rep_slot);

/* ---- the title screen and the memory card screens on the bottom one
 * The title's art (the meadow, the flowers, PRESS START and its menu, the credits) is drawn on the
 * bottom screen as the game draws it, 1:1, and the top keeps the logo. The memory card screens'
 * scrolling wallpaper (24x24 tiles) is drawn on both, in step. ui.c leaves its own bottom picture
 * out while one of them is there (c3d_title_shown). */
int             g_c3d_title_ttl = 0;
volatile int    g_c3d_title_hide = 0;   /* ui.c: its settings page is over the title's art */    /* gpu.c / gpu_queue.c: gpu_menu_begin(320) came within the last frames */
static CmdSlot  g_title_bot_slot;
static bool     g_title_active  = false;
static uint32_t g_title_bot_seq = 0;
static int      g_title_dark_acc, g_title_dark = 255;   /* the title's fade this frame, 0-255 dark (for the animals) */
int             g_c3d_menu_rect = 0;    /* gpu.c: the rectangle being recorded is a menu's wallpaper tile */
static bool     g_card_has[2];          /* the top's display buffer 0/1 holds the wallpaper (since it last started over) */
static int      g_card_n[2];            /* its tiles: a whole screen of them is the wallpaper (a HUD piece is not) */
static bool     g_card_active  = false; /* the frame shown: the top shows the wallpaper, so the bottom does too */
static int      g_card_buf     = -1;    /* the buffer whose tiles g_title_bot_slot holds this frame (-1: none yet) */
static void card_route_rect(const PsxVertex v[4], uint8_t tex_kind, uint8_t raw, uint8_t abe, uint8_t abr,
                            uint8_t tex_mode, uint16_t tp_x, uint16_t tp_y,
                            uint16_t clut_x, uint16_t clut_y, int16_t rep_slot, int buf);
static void card_route_cover(const PsxVertex v[4], uint8_t abe, uint8_t abr, int buf);

/* Route the original title artwork by its VRAM palette. Screen coordinates vary as
 * the logo and PRESS START slide in and out, and the credits occupy two quads. */
extern const int g_game_lang;     /* generated/modules.c: 1 = the Portuguese disc */
static bool title_route_quad(const PsxVertex v[4],
                             uint8_t tex_kind, uint8_t raw, uint8_t abe, uint8_t abr,
                             uint8_t tex_mode, uint16_t tp_x, uint16_t tp_y,
                             uint16_t clut_x, uint16_t clut_y, int16_t rep_slot) {
    bool meadow = tex_mode == 1 && clut_x == 320 && (clut_y == 508 || clut_y == 509);
    bool flowers = tex_mode == 0 && clut_y == 496 &&
                   (clut_x == 352 || clut_x == 368 || clut_x == 384);
    bool menu = tex_mode == 0 && clut_y == 497 && (clut_x == 368 || clut_x == 384);
    bool credits = tex_mode == 0 && clut_y == 497 && clut_x == 400;
    if (!meadow && !flowers && !menu && !credits) return false;

    /* Keep a single bottom-screen picture from the main pass. Hide routed quads
     * from the top during interpolation too. */
    if (g_cur_target == 0) {
        if (g_title_bot_seq != g_frame_seq) {
            g_title_bot_seq = g_frame_seq;
            g_title_bot_slot.nverts = 0;
            g_title_bot_slot.nbatches = 0;
            g_title_bot_slot.has_draw = false;
            g_title_dark_acc = 0;
        }

        float dy = 0.0f;
        if (flowers) {
            float y0 = v[0].y, y1 = v[0].y;
            for (int i = 1; i < 4; i++) {
                if (v[i].y < y0) y0 = v[i].y;
                if (v[i].y > y1) y1 = v[i].y;
            }
            dy = 232.0f - y0 - y1;
        } else if (menu) {
            dy = -45.0f;                /* the options (INICIAR 141-165, CONTINUAR 166-190): their block in the middle of the screen */
        }
        /* the credits keep their place on the PS1 screen (dy 0), now on the bottom screen */
        /* The Portuguese translation scrolls PRESSIONE START across the screen as a 160-wide
         * marquee (x 400 -> -240); on the bottom screen it slid past both edges, so hold it in
         * the middle, where the English PRESS START stands. */
        float dx = 0.0f;
        if (menu) {
            float x0 = v[0].x, x1 = v[0].x;
            for (int i = 1; i < 4; i++) {
                if (v[i].x < x0) x0 = v[i].x;
                if (v[i].x > x1) x1 = v[i].x;
            }
            float y0 = v[0].y;
            for (int i = 1; i < 4; i++) if (v[i].y < y0) y0 = v[i].y;
            if (x1 - x0 == 160.0f) { dx = 80.0f - x0; dy = -40.0f; }   /* PRESS START (148-172): in the middle of the screen */
            else {
                /* INICIAR / CONTINUAR (80-wide pictures, the words centred in them) and the hand (24 wide,
                 * bobbing): the words lined up on the left, as a list, and the hand clear of them, a bit
                 * apart (the game puts it where the English words begin, over CONTINUAR here) */
                dx = 4.0f;
                if (clut_x == 384) dx -= 9.0f;
                else if (g_game_lang == 1 && x1 - x0 == 80.0f && y0 < 155.0f) dx -= 11.0f;   /* (INICIAR: 11 in) */
            }
        }

        PsxVertex b[4];
        for (int i = 0; i < 4; i++) {
            b[i] = v[i];
            b[i].x += dx;
            b[i].y += dy;
        }
        PsxVertex t0[3] = { b[0], b[1], b[2] };
        PsxVertex t1[3] = { b[1], b[2], b[3] };
        slot_push_tri(&g_title_bot_slot, t0, tex_kind, raw, abe, abr, tex_mode, tp_x, tp_y,
                      clut_x, clut_y, 0, 0, 640, 240, rep_slot);
        slot_push_tri(&g_title_bot_slot, t1, tex_kind, raw, abe, abr, tex_mode, tp_x, tp_y,
                      clut_x, clut_y, 0, 0, 640, 240, rep_slot);
    }
    return !meadow;
}

static void card_route_rect(const PsxVertex v[4], uint8_t tex_kind, uint8_t raw, uint8_t abe, uint8_t abr,
                            uint8_t tex_mode, uint16_t tp_x, uint16_t tp_y,
                            uint16_t clut_x, uint16_t clut_y, int16_t rep_slot, int buf) {
    if (g_cur_target != 0) return;
    if (g_title_bot_seq != g_frame_seq) {
        g_title_bot_seq = g_frame_seq;
        g_title_bot_slot.nverts = 0;
        g_title_bot_slot.nbatches = 0;
        g_title_bot_slot.has_draw = false;
    }
    if (g_card_buf != buf) {                /* (a frame's tiles go to one buffer; a new one starts over) */
        g_card_buf = buf;
        g_title_bot_slot.nverts = 0;
        g_title_bot_slot.nbatches = 0;
    }
    if (++g_card_n[buf] >= 60) g_card_has[buf] = true;
    PsxVertex t0[3] = { v[0], v[1], v[2] };
    PsxVertex t1[3] = { v[1], v[2], v[3] };
    slot_push_tri(&g_title_bot_slot, t0, tex_kind, raw, abe, abr, tex_mode, tp_x, tp_y, clut_x, clut_y, 0, 0, 640, 240, rep_slot);
    slot_push_tri(&g_title_bot_slot, t1, tex_kind, raw, abe, abr, tex_mode, tp_x, tp_y, clut_x, clut_y, 0, 0, 640, 240, rep_slot);
}

/* What the game draws over the whole wallpaper after it (its fades to and from black, untextured
 * and translucent) goes on the bottom's copy too, so the bottom darkens with the top. */
static void card_route_cover(const PsxVertex v[4], uint8_t abe, uint8_t abr, int buf) {
    if (g_cur_target != 0 || g_title_bot_seq != g_frame_seq) return;
    if (g_c3d_title_ttl <= 0 && (!g_card_has[buf] || g_card_buf != buf)) return;   /* (the title's art: its fades too) */
    if (g_c3d_title_ttl > 0) {                      /* how dark it makes the picture */
        uint32_t c = v[0].color;
        int hi = (int)(c & 255); if ((int)(c >> 8 & 255) > hi) hi = (int)(c >> 8 & 255); if ((int)(c >> 16 & 255) > hi) hi = (int)(c >> 16 & 255);
        int d = !abe ? 255 - hi : abr == 2 ? hi : abr == 0 ? (255 - hi) / 2 : 0;
        g_title_dark_acc = 255 - (255 - g_title_dark_acc) * (255 - d) / 255;
    }
    PsxVertex q[4];
    for (int i = 0; i < 4; i++) {
        q[i] = v[i];
        q[i].x = v[i].x < 160.0f ? -64.0f : 384.0f;   /* (all of the bottom: the 5:3 wallpaper is wider) */
        q[i].y = v[i].y < 120.0f ? 0.0f : 240.0f;
        q[i].w = 1.0f;
    }
    PsxVertex t0[3] = { q[0], q[1], q[2] };
    PsxVertex t1[3] = { q[1], q[2], q[3] };
    slot_push_tri(&g_title_bot_slot, t0, 0, 0, abe, abr, 0, 0, 0, 0, 0, 0, 0, 640, 240, -1);
    slot_push_tri(&g_title_bot_slot, t1, 0, 0, abe, abr, 0, 0, 0, 0, 0, 0, 0, 640, 240, -1);
}

/* A display buffer that starts over no longer holds the wallpaper until its tiles come again */
static inline void card_buf_reset(const CmdSlot *s) {
    if (s == &g_slots[0]) g_card_has[0] = false, g_card_n[0] = 0;
    else if (s == &g_slots[1]) g_card_has[1] = false, g_card_n[1] = 0;
}


/* Morton LUT for 8x8 tile swizzling (x, y in 0..7 -> offset 0..63) */
static uint8_t g_morton_lut[8][8];

static void init_morton_lut(void) {
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 8; x++) {
            uint8_t m = ((x & 1) << 0) | ((y & 1) << 1) |
                        ((x & 2) << 1) | ((y & 2) << 2) |
                        ((x & 4) << 2) | ((y & 4) << 3);
            g_morton_lut[y][x] = m;
        }
    }
}

/* Write a pixel into a PICA200 Morton-tiled texture (stride = tex_w, power of 2).
 * Note: PICA200 tiled textures have row 0 at the bottom of the texture unless flipped;
 * we store row y directly at tiled row y and sample with v = y / (float)tex_h. */
static inline uint32_t morton_index(int x, int y, int tex_w) {
    int tx = x >> 3;
    int ty = y >> 3;
    int tiles_per_row = tex_w >> 3;
    return (uint32_t)((ty * tiles_per_row + tx) << 6) + g_morton_lut[y & 7][x & 7];
}

/* Semi-transparency applies only to the texels with bit 15 set: a primitive that has both kinds is drawn
 * twice, each time with one kind (pres_copy). */
enum { V_ALL, V_OPAQUE, V_STP };
static inline uint16_t psx_to_rgba5551(uint16_t p, uint32_t kind) {
    if (p == 0 || (kind && (p >> 15) != (kind == V_STP))) return 0;
    uint16_t r = p & 0x1Fu;
    uint16_t g = (p >> 5) & 0x1Fu;
    uint16_t b = (p >> 10) & 0x1Fu;
    return (uint16_t)((r << 11) | (g << 6) | (b << 1) | 1u);
}

static inline uint32_t psx_col_to_abgr(uint32_t c, uint8_t alpha) {
    /* PS1 color word is 0xBBGGRR; GPU_UNSIGNED_BYTE x4 expects R, G, B, A in memory (little-endian: 0xAABBGGRR) */
    return (c & 0x00FFFFFFu) | ((uint32_t)alpha << 24);
}

static inline int32_t sext11(uint32_t v) {
    return (int32_t)((v & 0x7FFu) ^ 0x400u) - 0x400;
}

static inline float moved_coord(float p, int off, float c, float d, float s) {
    return (rintf((c + d + (p + off - c) * s) * g_scale) - (1.0f / 256.0f)) / g_scale - off;
}

static int next_pow2(int v) {
    int p = 8;
    while (p < v && p < 1024) p <<= 1;
    return p;
}

/* ------------------------------------------------------------------ tex cache */
static inline uint32_t tex_hash(uint8_t mode, uint16_t tp_x, uint16_t tp_y, uint16_t clut_x, uint16_t clut_y, uint32_t ext) {
    uint32_t h = 2166136261u;
    h = (h ^ mode) * 16777619u;
    h = (h ^ tp_x) * 16777619u;
    h = (h ^ tp_y) * 16777619u;
    if (ext) h = (h ^ (ext ^ ext >> 16)) * 16777619u;
    if (mode < 2) {                    /* 15bpp ignores the CLUT: keep it out of the key, as the scan did */
        h = (h ^ clut_x) * 16777619u;
        h = (h ^ clut_y) * 16777619u;
    }
    return h & (TEX_HASH_BUCKETS - 1);
}

static void tex_hash_unlink(int slot) {
    TexCacheEntry *e = &g_tex_cache[slot];
    int16_t *link = &g_tex_bucket[tex_hash(e->tex_mode, e->tp_x, e->tp_y, e->clut_x, e->clut_y, e->ext)];
    while (*link) {
        if (*link - 1 == slot) { *link = g_tex_next[slot]; return; }
        link = &g_tex_next[*link - 1];
    }
}

/* the 32x32 pieces of a 256x256 texture a batch samples, from its vertices' UVs (texel =
 * u * 256, (1 - v) * 256; one texel of margin for the bilinear filter's neighbour). A triangle's
 * texels lie within its vertices' UV box, so converting only these pieces gives the same picture. */
/* a batch's UV box, kept by slot_push_tri as it records (the min/max steps a scan of the
 * batch's vertices would take, in the same order: the same box, NaNs included) */
static inline void uvbox_add(float b[4], const PsxVertex *v) {
    float u = v->u, w = v->v;
    if (u < b[0]) b[0] = u;
    if (u > b[1]) b[1] = u;
    if (w < b[2]) b[2] = w;
    if (w > b[3]) b[3] = w;
}
static inline void uvbox_start(float b[4], const PsxVertex *v) {
    b[0] = b[1] = v->u;
    b[2] = b[3] = v->v;
}

static uint64_t tex_box_pieces(float u0, float u1, float w0, float w1) {
    /* texel rows grow as v falls: rows (1 - w1) .. (1 - w0) */
    float fx0 = u0 * 256.0f - 1.0f, fx1 = u1 * 256.0f + 1.0f;
    float fy0 = (1.0f - w1) * 256.0f - 1.0f, fy1 = (1.0f - w0) * 256.0f + 1.0f;
    if (!(fx0 == fx0) || !(fy0 == fy0) || !(fx1 == fx1) || !(fy1 == fy1)) return ~0ull;   /* NaN: all */
    int x0 = fx0 < 0.0f ? 0 : fx0 > 255.0f ? 255 : (int)fx0;
    int x1 = fx1 < 0.0f ? 0 : fx1 > 255.0f ? 255 : (int)fx1;
    int y0 = fy0 < 0.0f ? 0 : fy0 > 255.0f ? 255 : (int)fy0;
    int y1 = fy1 < 0.0f ? 0 : fy1 > 255.0f ? 255 : (int)fy1;
    x0 >>= 5; x1 >>= 5; y0 >>= 5; y1 >>= 5;
    uint64_t row = 0;
    for (int px = x0; px <= x1; px++) row |= 1ull << px;
    uint64_t m = 0;
    for (int py = y0; py <= y1; py++) m |= row << (py * 8);
    return m;
}

/* the CLUT row's VRAM words, for telling a rewrite of the same palette (the CLUT rows are
 * marked by any upload to them: palettes the game sends again, unchanged, every frame) from a new one */
static int clut_same(const TexCacheEntry *e) {
    int n = e->tex_mode == 0 ? 16 : 256;
    const uint16_t *crow = gpu_vram() + ((e->clut_y & 511) << 10);
    if (e->clut_x + n <= 1024) return !memcmp(e->clut_raw, crow + e->clut_x, (size_t)n * 2);
    for (int i = 0; i < n; i++) if (e->clut_raw[i] != crow[(e->clut_x + i) & 1023]) return 0;
    return 1;
}
static void clut_keep(TexCacheEntry *e) {
    if (e->tex_mode >= 2) return;
    int n = e->tex_mode == 0 ? 16 : 256;
    const uint16_t *crow = gpu_vram() + ((e->clut_y & 511) << 10);
    for (int i = 0; i < n; i++) e->clut_raw[i] = crow[(e->clut_x + i) & 1023];
}

/* convert the given 32x32 pieces of a texpage (+ CLUT) into the texture */
static void tex_convert(TexCacheEntry *e, uint64_t todo) {
    const uint8_t mode = e->tex_mode;
    const uint16_t tp_x = e->tp_x, tp_y = e->tp_y, clut_x = e->clut_x, clut_y = e->clut_y;
    const uint32_t kind = e->ext >> 20, win = e->ext & 0xFFFFFu;
    /* the texture window: these bits of u and v are taken from it */
    const uint32_t mu = (win & 31u) << 3, mv = (win >> 5 & 31u) << 3;
    const uint32_t ou = (win >> 10 & 31u) << 3 & mu, ov = (win >> 15 & 31u) << 3 & mv;
    const uint16_t *vram = gpu_vram();
    uint16_t *dst = (uint16_t *)e->tex.data;
    uint16_t pal[256];
    uint32_t pal2[256];
    if (mode == 0) {
        /* 4bpp: precompute 256-entry pair LUT -> 4x 32-bit writes per 8-pixel tile row */
        const uint16_t *crow = vram + ((clut_y & 511) << 10);
        for (int i = 0; i < 16; i++)
            pal[i] = psx_to_rgba5551(crow[(clut_x + i) & 1023], kind);
        for (int b = 0; b < 256; b++)
            pal2[b] = (uint32_t)pal[b & 0xF] | ((uint32_t)pal[b >> 4] << 16);
    } else if (mode == 1) {
        const uint16_t *crow = vram + ((clut_y & 511) << 10);
        for (int i = 0; i < 256; i++)
            pal[i] = psx_to_rgba5551(crow[(clut_x + i) & 1023], kind);
    }
    uint32_t lo = 0xFFFFFFFFu, hi = 0;
    for (int py = 0; py < 8; py++) {
        uint32_t prow = (uint32_t)(todo >> (py * 8)) & 0xFFu;
        if (!prow) continue;
        for (int ty = py * 4; ty < py * 4 + 4; ty++) {
            int y0 = ty << 3;
            uint32_t rlo = 0xFFFFFFFFu, rhi = 0;
            for (int tx = 0; tx < 32; tx++) {
                if (!(prow & (1u << (tx >> 2)))) continue;
                uint32_t toff = (uint32_t)(ty * 32 + tx) << 6;
                if (toff < rlo) rlo = toff;
                rhi = toff + 64;
                if (win) {
                    for (uint32_t t = 0; t < 64; t++) {
                        uint32_t u = (((uint32_t)tx << 3 | (t & 7)) & ~mu) | ou, v = (((uint32_t)y0 | t >> 3) & ~mv) | ov;
                        const uint16_t *srow = vram + (((tp_y + v) & 511) << 10);
                        dst[toff + g_morton_lut[t >> 3][t & 7]] =
                            mode == 0 ? pal[srow[(tp_x + (u >> 2)) & 1023] >> ((u & 3) << 2) & 15] :
                            mode == 1 ? pal[srow[(tp_x + (u >> 1)) & 1023] >> ((u & 1) << 3) & 255] :
                                        psx_to_rgba5551(srow[(tp_x + u) & 1023], kind);
                    }
                } else if (mode == 0) {
                    uint32_t *tile32 = (uint32_t *)(dst + toff);
                    int sx0 = (tp_x + (tx << 1)) & 1023;
                    int sx1 = (sx0 + 1) & 1023;
                    for (int ly = 0; ly < 8; ly++) {
                        const uint16_t *srow = vram + (((tp_y + y0 + ly) & 511) << 10);
                        uint16_t w0 = srow[sx0];
                        uint16_t w1 = srow[sx1];
                        const uint8_t *ml = g_morton_lut[ly];
                        tile32[ml[0] >> 1] = pal2[w0 & 0xFF];
                        tile32[ml[2] >> 1] = pal2[w0 >> 8];
                        tile32[ml[4] >> 1] = pal2[w1 & 0xFF];
                        tile32[ml[6] >> 1] = pal2[w1 >> 8];
                    }
                } else if (mode == 1) {
                    uint32_t *tile32 = (uint32_t *)(dst + toff);
                    int sx = (tp_x + (tx << 2)) & 1023;
                    for (int ly = 0; ly < 8; ly++) {
                        const uint16_t *srow = vram + (((tp_y + y0 + ly) & 511) << 10);
                        const uint8_t *ml = g_morton_lut[ly];
                        uint16_t w0 = srow[sx];
                        uint16_t w1 = srow[(sx + 1) & 1023];
                        uint16_t w2 = srow[(sx + 2) & 1023];
                        uint16_t w3 = srow[(sx + 3) & 1023];
                        tile32[ml[0] >> 1] = (uint32_t)pal[w0 & 0xFF] | ((uint32_t)pal[w0 >> 8] << 16);
                        tile32[ml[2] >> 1] = (uint32_t)pal[w1 & 0xFF] | ((uint32_t)pal[w1 >> 8] << 16);
                        tile32[ml[4] >> 1] = (uint32_t)pal[w2 & 0xFF] | ((uint32_t)pal[w2 >> 8] << 16);
                        tile32[ml[6] >> 1] = (uint32_t)pal[w3 & 0xFF] | ((uint32_t)pal[w3 >> 8] << 16);
                    }
                } else {
                    /* 15bpp direct */
                    uint16_t *tile = dst + toff;
                    int x0 = tx << 3;
                    for (int ly = 0; ly < 8; ly++) {
                        const uint16_t *srow = vram + (((tp_y + y0 + ly) & 511) << 10);
                        const uint8_t *ml = g_morton_lut[ly];
                        for (int lx = 0; lx < 8; lx++)
                            tile[ml[lx]] = psx_to_rgba5551(srow[(tp_x + x0 + lx) & 1023], kind);
                    }
                }
            }
            if (rlo < lo) lo = rlo;
            if (rhi > hi) hi = rhi;
        }
    }
    if (hi > lo) GSPGPU_FlushDataCache(dst + lo, (hi - lo) * 2u);
}

static int tex_cache_get(uint8_t mode, uint16_t tp_x, uint16_t tp_y, uint16_t clut_x, uint16_t clut_y,
                         uint32_t ext, uint64_t need) {
    int col = (tp_x >> 6) & 15;
    int row = (tp_y >= 256) ? 1 : 0;
    /* The newest upload across each region changes whenever it is written. */
    uint32_t pgen = 0, cgen = 0;
    int page_cols = 1 << (mode < 2 ? mode : 2);
    for (int i = 0; i < page_cols; i++) {
        uint32_t gen = g_vram_page_gen[(col + i) & 15][row];
        if (gen > pgen) pgen = gen;
    }
    /* The CLUT shares VRAM rows with other palettes and with texture uploads. */
    if (mode < 2) {
        const uint32_t *generations = g_vram_clut_gen[clut_y & 511];
        int end = (clut_x + (mode == 0 ? 15 : 255)) >> 6;
        for (int i = clut_x >> 6; i <= end; i++) {
            uint32_t gen = generations[i & 15];
            if (gen > cgen) cgen = gen;
        }
    }

    int slot = -1;
    for (int i = g_tex_bucket[tex_hash(mode, tp_x, tp_y, clut_x, clut_y, ext)]; i; i = g_tex_next[i - 1]) {
        TexCacheEntry *e = &g_tex_cache[i - 1];
        if (e->used && e->tex_mode == mode && e->tp_x == tp_x && e->tp_y == tp_y && e->ext == ext &&
            (mode >= 2 || (e->clut_x == clut_x && e->clut_y == clut_y))) {
            slot = i - 1;
            break;
        }
    }
    TexCacheEntry *e;
    if (slot >= 0) {
        e = &g_tex_cache[slot];
        e->last_frame = g_frame_seq;
        if (e->page_gen != pgen || e->clut_gen != cgen) {
            /* Dirty. A new palette: every piece again. Else only the pieces with a VRAM row
             * written since (g_vram_clut_gen: the generation of each row per page column) -- the
             * others are the same in VRAM as when they were converted. */
            int clut_new = e->clut_gen != cgen && !clut_same(e);
            if (clut_new || e->page_gen == 0 || pgen < e->page_gen || (pgen != e->page_gen && (ext & 0xFFFFFu))) {
                e->valid = 0;
                if (clut_new) clut_keep(e);
            } else if (pgen != e->page_gen) {
                for (int py = 0; py < 8; py++) {
                    if (!((e->valid >> (py * 8)) & 0xFFu)) continue;
                    int dirty = 0;
                    for (int ly = 0; ly < 32 && !dirty; ly++) {
                        const uint32_t *g = g_vram_clut_gen[(tp_y + (py << 5) + ly) & 511];
                        for (int i = 0; i < page_cols; i++)
                            if (g[(col + i) & 15] > e->page_gen) { dirty = 1; break; }
                    }
                    if (dirty) e->valid &= ~(0xFFull << (py * 8));
                }
            }
            e->page_gen = pgen;
            e->clut_gen = cgen;
        }
    } else {
        g_tex_miss++;
        /* the least recently used slot, never one this frame already resolved (an earlier batch
         * of this frame draws with it) */
        int lru = -1;
        uint32_t lru_frame = 0xFFFFFFFFu;
        for (int i = 0; i < g_tex_nslots; i++) {
            if (!g_tex_cache[i].used) {
                lru = i;
                lru_frame = 0;
                break;
            } else if (g_tex_cache[i].last_frame < lru_frame) {
                lru_frame = g_tex_cache[i].last_frame;
                lru = i;
            }
        }
        if ((lru < 0 || (g_tex_cache[lru].used && lru_frame + TEX_RECENT_FRAMES > g_frame_seq)) &&
            g_tex_nslots < g_tex_cap &&
            linearSpaceFree() > TEX_LINEAR_RESERVE + 256 * 256 * 2) {
            /* every slot was used in the last few frames (the scene's working set is bigger than
             * the cache, and the victim would come back right away): grow by one */
            TexCacheEntry *ne = &g_tex_cache[g_tex_nslots];
            memset(ne, 0, sizeof *ne);
            if (C3D_TexInit(&ne->tex, 256, 256, GPU_RGBA5551)) {
                C3D_TexSetFilter(&ne->tex, GPU_NEAREST, GPU_NEAREST);
                C3D_TexSetWrap(&ne->tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
                ne->allocated = true;
                lru = g_tex_nslots++;
                lru_frame = 0;
            }
        }
        if (lru < 0) return -1;
        slot = lru;
        e = &g_tex_cache[slot];
        if (!e->allocated) {
            if (!C3D_TexInit(&e->tex, 256, 256, GPU_RGBA5551))
                return -1;
            C3D_TexSetFilter(&e->tex, GPU_NEAREST, GPU_NEAREST);
            C3D_TexSetWrap(&e->tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
            e->allocated = true;
        }
        if (e->used) tex_hash_unlink(slot);   /* the victim's old key leaves the chain */
        e->used = true;
        e->tex_mode = mode;
        e->tp_x = tp_x;
        e->tp_y = tp_y;
        e->clut_x = clut_x;
        e->clut_y = clut_y;
        e->ext = ext;
        e->page_gen = pgen;
        e->clut_gen = cgen;
        e->last_frame = g_frame_seq;
        e->valid = 0;
        clut_keep(e);
        uint32_t b = tex_hash(mode, tp_x, tp_y, clut_x, clut_y, ext);
        g_tex_next[slot] = g_tex_bucket[b];
        g_tex_bucket[b] = (int16_t)(slot + 1);
    }

    uint64_t todo = need & ~e->valid;
    if (todo) {
        tex_convert(e, todo);
        e->valid |= todo;
        hw_decodes++;
    }
    return slot;
}

/* Replacement / HD portrait texture upload (RGBA8888 for full quality + smooth alpha) */
static int rep_cache_get(uint64_t key, int w, int h, const uint16_t *px, const uint8_t *a,
                         const uint16_t *pc, const uint32_t *c8) {
    if (!px || w <= 0 || h <= 0 || w > 512 || h > 512) return -1;
    int lru = 0;
    uint32_t lru_frame = 0xFFFFFFFFu;
    for (int i = 0; i < REP_CACHE_SLOTS; i++) {
        RepCacheEntry *e = &g_rep_cache[i];
        if (e->used && e->key == key && e->gen == g_texpack_gen && e->w == w && e->h == h) {
            e->last_frame = g_frame_seq;
            return i;
        }
        if (!e->used) {
            lru = i;
            lru_frame = 0;
        } else if (e->last_frame < lru_frame) {
            lru_frame = e->last_frame;
            lru = i;
        }
    }

    RepCacheEntry *e = &g_rep_cache[lru];
    int tw = next_pow2(w);
    int th = next_pow2(h);
    if (e->used) {
        if (e->tex_w != tw || e->tex_h != th) {
            C3D_TexDelete(&e->tex);
            e->used = false;
        }
    }
    if (!e->used) {
        if (!C3D_TexInit(&e->tex, tw, th, GPU_RGBA8))
            return -1;
        C3D_TexSetFilter(&e->tex, GPU_LINEAR, GPU_LINEAR);
        C3D_TexSetWrap(&e->tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
        e->tex_w = tw;
        e->tex_h = th;
        e->used = true;
    }
    e->key = key;
    e->gen = g_texpack_gen;
    e->w = w;
    e->h = h;
    e->last_frame = g_frame_seq;

    uint32_t *dst = (uint32_t *)e->tex.data;
    memset(dst, 0, (size_t)tw * th * 4);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int idx = y * w + x;
            uint8_t r, g, b, al;
            if (a && pc) {
                al = a[idx];
                if (c8) {
                    uint32_t c = c8[idx];
                    r = c & 0xFF; g = (c >> 8) & 0xFF; b = (c >> 16) & 0xFF;
                } else {
                    uint16_t p = pc[idx];
                    r = (uint8_t)((p & 31) * 255 / 31);
                    g = (uint8_t)(((p >> 5) & 31) * 255 / 31);
                    b = (uint8_t)(((p >> 10) & 31) * 255 / 31);
                }
            } else {
                uint16_t p = px[idx];
                if (p == 0) { r = g = b = al = 0; }
                else {
                    al = 255;
                    if (c8) {
                        uint32_t c = c8[idx];
                        r = c & 0xFF; g = (c >> 8) & 0xFF; b = (c >> 16) & 0xFF;
                    } else {
                        r = (uint8_t)((p & 31) * 255 / 31);
                        g = (uint8_t)(((p >> 5) & 31) * 255 / 31);
                        b = (uint8_t)(((p >> 10) & 31) * 255 / 31);
                    }
                }
            }
            /* GPU_RGBA8 in memory is ABGR (A at low byte, R at high byte: R<<24 | G<<16 | B<<8 | A) */
            dst[morton_index(x, y, tw)] = ((uint32_t)r << 24) | ((uint32_t)g << 16) | ((uint32_t)b << 8) | al;
        }
    }
    GSPGPU_FlushDataCache(e->tex.data, (uint32_t)(tw * th * 4));
    return lru;
}

/* A texture pack / HD image a recorded primitive draws with. Recording only notes it (a handle);
 * the image is put into the rep cache when the frame is handed over to be shown (prepare_frame),
 * so the GPU, or the presentation thread, never sees a cache entry change under it. */
#define REP_HANDLES 128
typedef struct {
    bool used;
    uint64_t key;
    unsigned gen;
    int w, h;
    const uint16_t *px, *pc;
    const uint8_t *a;
    const uint32_t *c8;
    uint32_t last;
} RepHandle;
static RepHandle g_rep_handles[REP_HANDLES];
static uint32_t g_rep_handle_tick;
static LightLock g_rep_lock;   /* rep_handle runs on the game's thread and the presentation thread */

static int rep_handle(const VkRep *rep) {
    int lru = 0;
    uint32_t lru_last = 0xFFFFFFFFu;
    LightLock_Lock(&g_rep_lock);
    g_rep_handle_tick++;
    for (int i = 0; i < REP_HANDLES; i++) {
        RepHandle *h = &g_rep_handles[i];
        if (h->used && h->key == rep->key && h->gen == g_texpack_gen && h->w == rep->w && h->h == rep->h) {
            h->px = rep->px; h->a = rep->a; h->pc = rep->pc; h->c8 = rep->c8;
            h->last = g_rep_handle_tick;
            LightLock_Unlock(&g_rep_lock);
            return i;
        }
        if (!h->used) { lru = i; lru_last = 0; }
        else if (h->last < lru_last) { lru = i; lru_last = h->last; }
    }
    RepHandle *h = &g_rep_handles[lru];
    h->used = true;
    h->key = rep->key; h->gen = g_texpack_gen; h->w = rep->w; h->h = rep->h;
    h->px = rep->px; h->a = rep->a; h->pc = rep->pc; h->c8 = rep->c8;
    h->last = g_rep_handle_tick;
    LightLock_Unlock(&g_rep_lock);
    return lru;
}

static int rep_handle_slot(int handle) {
    if (handle < 0 || handle >= REP_HANDLES || !g_rep_handles[handle].used) return -1;
    const RepHandle *h = &g_rep_handles[handle];
    if (h->gen != g_texpack_gen) return -1;
    return rep_cache_get(h->key, h->w, h->h, h->px, h->a, h->pc, h->c8);
}

/* ------------------------------------------------------------------ slot recording */
static CmdSlot *active_slot_for_y(int y) {
    if (g_cur_target == 1) return &g_slots[2];
    if (g_cur_target == 2) return &g_half;
    return &g_slots[y >= 240 ? 1 : 0];
}

/* the frame shown draws from the recorded slot's own vertices (pres_copy shares the buffer
 * instead of copying ~200 KB a frame on the game's core). A slot that starts over while the shown
 * frame still draws from its buffer moves to the buffer nobody uses: g_vbuf holds the three slots'
 * buffers, the shown frame's and one more, so one is always free. Only the slot the shown frame
 * shares can need it, so two threads never look for it at once; the shown frame's pointer changes
 * only in prepare_frame, while no slot records. */
#define NUM_VBUF (NUM_SLOTS + 2)
static PsxVertex *g_vbuf[NUM_VBUF];

static void slot_unshare(CmdSlot *s) {
    if (s->verts != g_pres_top.verts) return;
    for (int i = 0; i < NUM_VBUF; i++) {
        PsxVertex *b = g_vbuf[i];
        bool used = b == g_pres_top.verts;
        for (int j = 0; j < NUM_SLOTS && !used; j++) used = g_slots[j].verts == b;
        if (!used) { s->verts = b; return; }
    }
}

static void depth_start(CmdSlot *s) {
    s->d_any = false;
    s->d_layer = s->d_layer_max = 0;
    s->d_seq = 0;
    s->d_last = 1e30f;
}

static void slot_clear(CmdSlot *s, uint32_t clear_rgba) {
    depth_start(s);
    card_buf_reset(s);
    if (s == &g_half) g_half_clear = true;
    slot_unshare(s);
    s->nverts = 0;
    s->nbatches = 0;
    s->clear_color = clear_rgba;
    s->has_draw = true;
    s->dirty_reset = false;
}

static void slot_prepare(CmdSlot *s) {
    if (s->dirty_reset) {
        card_buf_reset(s);
        slot_unshare(s);
        s->nverts = 0;
        s->nbatches = 0;
        s->dirty_reset = false;
        depth_start(s);
    }
    s->depth = s->d_any ? D_FLAT : D_OFF;
    s->ext = 0;
    s->has_draw = true;
}

static void slot_push_tri(CmdSlot *s, const PsxVertex v[3],
                          uint8_t textured, uint8_t raw, uint8_t abe, uint8_t abr,
                          uint8_t tex_mode, uint16_t tp_x, uint16_t tp_y,
                          uint16_t clut_x, uint16_t clut_y,
                          int16_t cx0, int16_t cy0, int16_t cx1, int16_t cy1,
                          int16_t rep_slot) {
    if (!g_cur_target) hw_changes += 3;
    if (!s->verts || s->nverts + 3 > MAX_VERTS) return;

    /* Try to merge into the previous batch if state matches */
    if (s->nbatches > 0) {
        DrawBatch *b = &s->batches[s->nbatches - 1];
        if (b->textured == textured && b->raw == raw && b->abe == abe &&
            (!abe || b->abr == abr) && b->depth == s->depth && b->ext == s->ext &&
            b->clip_x0 == cx0 && b->clip_y0 == cy0 && b->clip_x1 == cx1 && b->clip_y1 == cy1 &&
            (textured == 0 ||
             (textured == 1 && b->tex_mode == tex_mode && b->tp_x == tp_x && b->tp_y == tp_y &&
              (tex_mode >= 2 || (b->clut_x == clut_x && b->clut_y == clut_y))) ||
             (textured == 2 && b->rep_slot == rep_slot))) {
            memcpy(&s->verts[s->nverts], v, 3 * sizeof(PsxVertex));
            s->nverts += 3;
            b->vert_count += 3;
            float *bx = s->uvbox[s->nbatches - 1];
            uvbox_add(bx, &v[0]); uvbox_add(bx, &v[1]); uvbox_add(bx, &v[2]);
            return;
        }
    }

    if (s->nbatches >= MAX_BATCHES) return;
    DrawBatch *b = &s->batches[s->nbatches++];
    b->first_vert = s->nverts;
    b->vert_count = 3;
    b->prim_type  = GPU_TRIANGLES;
    b->textured   = textured;
    b->raw        = raw;
    b->abe        = abe;
    b->abr        = abr;
    b->tex_mode   = tex_mode;
    b->tp_x       = tp_x;
    b->tp_y       = tp_y;
    b->clut_x     = clut_x;
    b->clut_y     = clut_y;
    b->clip_x0    = cx0;
    b->clip_y0    = cy0;
    b->clip_x1    = cx1;
    b->clip_y1    = cy1;
    b->rep_slot   = rep_slot;
    b->depth      = s->depth;
    b->ext        = s->ext;
    memcpy(&s->verts[s->nverts], v, 3 * sizeof(PsxVertex));
    s->nverts += 3;
    float *bx = s->uvbox[s->nbatches - 1];
    uvbox_start(bx, &v[0]); uvbox_add(bx, &v[1]); uvbox_add(bx, &v[2]);
}

/* ------------------------------------------------------------------ the depth test (with better3d)
 * ReFarmed's, for this chip: the game's order (by average depth) stays, but a solid 3D polygon does not
 * cover what was drawn before it and is nearer.  What is flat is always drawn, and covered by any 3D
 * after it; a field object stands at its point's depth.  The buffer holds 1/depth, straight over the
 * picture; ReFarmed's 0.2% in favour of what comes later is a step for each polygon here.  A polygon much
 * farther than the one before starts a new layer, nearer than all of the last one.  Until the first solid
 * polygon there is nothing to test or to write: a menu does without. */
#define D_LAYERS 16
#define D_NEAR 128.0f               /* nearer ones count as this near */
#define D_STEP 2e-5f
#define D_NEW_LAYER 4096.0f
static inline float depth_of(const CmdSlot *s, float w) {
    float q = D_NEAR / w * (1.0f + (float)s->d_seq * D_STEP);
    return -((float)s->d_layer + (q > 0.999f ? 0.999f : q)) / D_LAYERS;
}
static void depth_wipe(CmdSlot *s) {
    const PsxVertex t[3] = { { -64, -512, 0, 1, 0, 0, 0 }, { 4096, -512, 0, 1, 0, 0, 0 }, { -64, 4096, 0, 1, 0, 0, 0 } };
    uint32_t ext = s->ext;
    s->ext = 0;
    s->depth = D_WIPE;
    slot_push_tri(s, t, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, (int16_t)(640 * g_scale), 240, -1);
    s->ext = ext;
    s->d_layer = 0;
    s->d_seq = 0;
}
/* the next primitive's: w: the average depth of a solid one, 0: it is flat */
static void depth_next(CmdSlot *s, float w) {
    if (w > 0.0f) {
        s->d_any = true;
        if (w - s->d_last >= D_NEW_LAYER) {
            if (++s->d_layer >= D_LAYERS) depth_wipe(s);
            if (s->d_layer > s->d_layer_max) s->d_layer_max = s->d_layer;
        }
        s->d_last = w;
        s->depth = D_SOLID;
    }
    if (s->d_any) s->d_seq++;
}

/* ------------------------------------------------------------------ GP0 decoding */
static void set_texpage(Gp0State *st, uint32_t v) {
    st->tp_x = (v & 0xFu) * 64u;
    st->tp_y = (v & 0x10u) ? 256u : 0u;
    st->abr  = (v >> 5) & 3u;
    st->tex_mode = (v >> 7) & 3u;
}

/* how far inside its texels' edges a sprite's corners read: the chip's rounding stays off the next one */
#define TEXEL_IN (1.0f / 32.0f)

static void record_polygon(Gp0State *st, const uint32_t *p, const VkXform *xf, int edge,
                           const VkRep *rep, const float *prec) {
    (void)edge;
    uint32_t op = p[0] >> 24;
    int gouraud = (op >> 4) & 1;
    int quad    = (op >> 3) & 1;
    int tex     = (op >> 2) & 1;
    int abe     = (op >> 1) & 1;
    int raw     = op & 1;
    int nv      = quad ? 4 : 3;
    int idx     = 0;
    uint32_t clut = 0;

    PsxVertex v[4];
    float psx_u[4], psx_v[4];          /* written and read under tex only */
    float raw_x[4], raw_y[4];          /* the title quads' corners: only read with g_c3d_title_ttl */
    const float offx = (float)st->offx, offy = (float)st->offy;
    const int title = g_c3d_title_ttl > 0;

    for (int i = 0; i < nv; i++) {
        uint32_t col = (i == 0 || gouraud) ? p[idx++] : p[0];
        uint32_t xy  = p[idx++];
        float x = (float)sext11(xy);
        float y = (float)sext11(xy >> 16);
        if (title) {
            raw_x[i] = x + offx;
            raw_y[i] = y + offy;
        }
        float w = 1.0f;
        if (prec && prec[i * 3 + 2] > 0.0f) {
            x = prec[i * 3];
            y = prec[i * 3 + 1];
            w = prec[i * 3 + 2];
        } else if (xf) {
            x = moved_coord(x, st->offx, xf->cx, xf->dx, xf->sx);
            y = moved_coord(y, st->offy, xf->cy, xf->dy, xf->sy);
        }
        v[i].x = x + offx;
        v[i].y = y + offy;
        v[i].z = 0.0f;
        v[i].w = w;
        v[i].u = 0.0f;
        v[i].v = 0.0f;
        v[i].color = (tex && raw) ? 0xFFFFFFFFu : psx_col_to_abgr(col, 0xFF);
        if (tex) {
            uint32_t uv = p[idx++];
            psx_u[i] = (float)(uv & 0xFFu);
            psx_v[i] = (float)((uv >> 8) & 0xFFu);
            if (i == 0) clut = uv >> 16;
            else if (i == 1) set_texpage(st, uv >> 16);
        }
    }

    /* Perspective-correct only when all vertices have valid PGXP depth */
    bool persp = g_pgxp_persp != 0;
    for (int i = 0; i < nv; i++)
        if (v[i].w <= 0.0f) persp = false;

    int slot_y = (st->e3y >= 240) ? 240 : 0;
    CmdSlot *s = active_slot_for_y(slot_y);
    slot_prepare(s);
    s->ext = tex ? st->win : 0;
    if (g_pgxp) {
        bool solid = prec != NULL;
        float sum = 0.0f;
        for (int i = 0; i < nv && solid; i++) {
            solid = prec[i * 3 + 2] > 0.0f;
            sum += prec[i * 3 + 2];
        }
        depth_next(s, solid && !abe ? sum / (float)nv : 0.0f);
        if (s->d_any) {
            if (solid) for (int i = 0; i < nv; i++) v[i].z = depth_of(s, prec[i * 3 + 2]);
            else if (xf && xf->z > 0.0f) for (int i = 0; i < nv; i++) v[i].z = depth_of(s, xf->z);
            if (solid) s->depth = D_SOLID;      /* (one that blends: its opaque texels) */
        }
    }
    if (!persp) {
        for (int i = 0; i < nv; i++) v[i].w = 1.0f;
    }

    int16_t cx0 = (int16_t)(st->e3x * g_scale);
    int16_t cy0 = (int16_t)(st->e3y - slot_y);
    int16_t cx1 = (int16_t)((st->e4x + 1) * g_scale);
    int16_t cy1 = (int16_t)(st->e4y - slot_y + 1);

    uint8_t tex_kind = 0;
    int16_t rep_slot = -1;
    if (tex) {
        if (rep && rep->px && rep->w > 0 && rep->h > 0 && rep->w <= 512 && rep->h <= 512)
            rep_slot = (int16_t)rep_handle(rep);
        if (rep_slot >= 0) {
            float tw = (float)next_pow2(rep->w), th = (float)next_pow2(rep->h);
            tex_kind = 2;
            for (int i = 0; i < nv; i++) {
                v[i].u = ((psx_u[i] - rep->u0) * rep->su) / tw;
                v[i].v = 1.0f - (((psx_v[i] - rep->v0) * rep->sv) / th);
            }
        } else {
            tex_kind = 1;
            /* An upright quad (a menu's, a sprite's) shows its texels from edge to edge, wherever between two
             * dots it stands: with a fixed offset its last column would come from beyond them (a seam).
             * The same mirrored: the texel its first corner names is already the next picture's. */
            if (quad && v[0].x == v[2].x && v[1].x == v[3].x && v[0].y == v[1].y && v[2].y == v[3].y &&
                psx_u[0] == psx_u[2] && psx_u[1] == psx_u[3] && psx_v[0] == psx_v[1] && psx_v[2] == psx_v[3]) {
                const float iu = psx_u[1] < psx_u[0] ? -TEXEL_IN : TEXEL_IN, iv = psx_v[2] < psx_v[0] ? -TEXEL_IN : TEXEL_IN;
                for (int i = 0; i < 4; i++) {
                    v[i].u = (psx_u[i] + (i & 1 ? -iu : iu)) / 256.0f;
                    v[i].v = 1.0f - (psx_v[i] + (i & 2 ? -iv : iv)) / 256.0f;
                }
            } else for (int i = 0; i < nv; i++) {
                v[i].u = (psx_u[i] + 0.25f) / 256.0f;
                v[i].v = 1.0f - ((psx_v[i] + 0.25f) / 256.0f);
            }
        }
    }

    for (int i = 0; i < nv; i++)
        v[i].y -= (float)slot_y;
    if (quad && !tex && g_cur_target == 0 && (g_card_has[slot_y ? 1 : 0] || title)) {   /* (a fade over the memory card's wallpaper, or the title's) */
        float x0 = v[0].x, x1 = v[0].x, y0 = v[0].y, y1 = v[0].y;
        for (int i = 1; i < 4; i++) {
            x0 = fminf(x0, v[i].x); x1 = fmaxf(x1, v[i].x);
            y0 = fminf(y0, v[i].y); y1 = fmaxf(y1, v[i].y);
        }
        if (x0 <= 0.0f && y0 <= 0.0f && x1 >= 320.0f && y1 >= 224.0f)
            card_route_cover(v, (uint8_t)abe, (uint8_t)st->abr, slot_y ? 1 : 0);
    }

    uint16_t clut_x = (uint16_t)((clut & 0x3Fu) << 4);
    uint16_t clut_y = (uint16_t)((clut >> 6) & 0x1FFu);

    if (tex && quad && title) {
        PsxVertex rv[4];
        for (int i = 0; i < 4; i++) {
            rv[i] = v[i];
            rv[i].x = raw_x[i];
            rv[i].y = raw_y[i] - (float)slot_y;
            rv[i].w = 1.0f;
        }
        if (title_route_quad(rv, tex_kind, (uint8_t)(tex && raw), (uint8_t)abe, (uint8_t)st->abr,
                             (uint8_t)st->tex_mode, (uint16_t)st->tp_x, (uint16_t)st->tp_y,
                             clut_x, clut_y, rep_slot))
            return;
    }

    slot_push_tri(s, &v[0], tex_kind, (uint8_t)(tex && raw), (uint8_t)abe, (uint8_t)st->abr,
                  (uint8_t)st->tex_mode, (uint16_t)st->tp_x, (uint16_t)st->tp_y,
                  clut_x, clut_y, cx0, cy0, cx1, cy1, rep_slot);
    if (quad) {
        slot_push_tri(s, &v[1], tex_kind, (uint8_t)(tex && raw), (uint8_t)abe, (uint8_t)st->abr,
                      (uint8_t)st->tex_mode, (uint16_t)st->tp_x, (uint16_t)st->tp_y,
                      clut_x, clut_y, cx0, cy0, cx1, cy1, rep_slot);
    }
}

static void record_rect(Gp0State *st, const uint32_t *p, const VkXform *xf, int nxf, const VkRep *rep) {
    uint32_t op = p[0] >> 24;
    int tex = (op >> 2) & 1;
    int abe = (op >> 1) & 1;
    int raw = op & 1;
    int idx = 1;
    uint32_t xy = p[idx++];
    uint32_t u = 0, vv = 0, clut = 0;
    int32_t w, h;

    if (tex) {
        uint32_t uv = p[idx++];
        u = uv & 0xFFu;
        vv = (uv >> 8) & 0xFFu;
        clut = uv >> 16;
    }
    switch ((op >> 3) & 3u) {
        case 0: w = p[idx] & 0x3FFu; h = (p[idx] >> 16) & 0x1FFu; break;
        case 1: w = h = 1; break;
        case 2: w = h = 8; break;
        default: w = h = 16; break;
    }
    if (!w || !h || nxf < 0) return;

    int slot_y = (st->e3y >= 240) ? 240 : 0;
    CmdSlot *s = active_slot_for_y(slot_y);
    slot_prepare(s);
    s->ext = tex ? st->win : 0;
    if (s->d_any) depth_next(s, 0.0f);

    uint8_t tex_kind = 0;
    int16_t rep_slot = -1;
    float ua = 0, ub = 0, va = 0, vb = 0;
    if (!tex && w >= 256 && g_cur_target == 0 && (g_card_has[slot_y ? 1 : 0] || g_c3d_title_ttl > 0)) {   /* (a fade over the memory card's wallpaper, or the title's) */
        float rx0 = (float)sext11(xy) + (float)st->offx, ry0 = (float)sext11(xy >> 16) + (float)st->offy - (float)slot_y;
        uint32_t c = psx_col_to_abgr(p[0], 0xFF);
        if (rx0 <= 0.0f && ry0 <= 0.0f && rx0 + w >= 320.0f && ry0 + h >= 224.0f) {
            PsxVertex q[4] = {
                { rx0, ry0, 0, 1, 0, 0, c }, { rx0 + w, ry0, 0, 1, 0, 0, c },
                { rx0, ry0 + h, 0, 1, 0, 0, c }, { rx0 + w, ry0 + h, 0, 1, 0, 0, c },
            };
            card_route_cover(q, (uint8_t)abe, (uint8_t)st->abr, slot_y ? 1 : 0);
        }
    }
    if (tex) {
        if (rep && rep->px && rep->w > 0 && rep->h > 0 && rep->w <= 512 && rep->h <= 512)
            rep_slot = (int16_t)rep_handle(rep);
        if (rep_slot >= 0) {
            float tw = (float)next_pow2(rep->w), th = (float)next_pow2(rep->h);
            tex_kind = 2;
            ua = (((float)u - rep->u0) * rep->su) / tw;
            ub = (((float)(u + w) - rep->u0) * rep->su) / tw;
            va = 1.0f - ((((float)vv - rep->v0) * rep->sv) / th);
            vb = 1.0f - ((((float)(vv + h) - rep->v0) * rep->sv) / th);
        } else {
            tex_kind = 1;
            float u0 = st->flip_x ? (float)(u + 1) : (float)u;
            float u1 = st->flip_x ? (float)(u + 1 - w) : (float)(u + w);
            float v0 = st->flip_y ? (float)(vv + 1) : (float)vv;
            float v1 = st->flip_y ? (float)(vv + 1 - h) : (float)(vv + h);
            const float iu = u1 < u0 ? -TEXEL_IN : TEXEL_IN, iv = v1 < v0 ? -TEXEL_IN : TEXEL_IN;
            ua = (u0 + iu) / 256.0f; ub = (u1 - iu) / 256.0f;
            va = 1.0f - (v0 + iv) / 256.0f; vb = 1.0f - (v1 - iv) / 256.0f;
        }
    }

    uint32_t col = (tex && raw) ? 0xFFFFFFFFu : psx_col_to_abgr(p[0], 0xFF);
    uint16_t clut_x = (uint16_t)((clut & 0x3Fu) << 4);
    uint16_t clut_y = (uint16_t)((clut >> 6) & 0x1FFu);

    /* (in 4:3 nothing tags the tiles: the memory card wallpaper's 24x24 tile, by its texture page) */
    int card_tile = g_cur_target == 0 && (g_c3d_menu_rect ||
                    (tex && w == 24 && h == 24 && st->tp_x == 832 && st->tp_y == 0 && st->tex_mode == 0));
    if (tex && (g_c3d_title_ttl > 0 || card_tile)) {
        float rx0 = (float)sext11(xy) + (float)st->offx;
        float ry0 = (float)sext11(xy >> 16) + (float)st->offy - (float)slot_y;
        float rx1 = rx0 + (float)w, ry1 = ry0 + (float)h;
        PsxVertex rv[4] = {
            { rx0, ry0, 0.0f, 1.0f, ua, va, col },
            { rx1, ry0, 0.0f, 1.0f, ub, va, col },
            { rx0, ry1, 0.0f, 1.0f, ua, vb, col },
            { rx1, ry1, 0.0f, 1.0f, ub, vb, col },
        };
        if (g_c3d_title_ttl <= 0)                   /* (a menu's wallpaper tile: drawn on top as well) */
            card_route_rect(rv, tex_kind, (uint8_t)(tex && raw), (uint8_t)abe, (uint8_t)st->abr,
                            (uint8_t)st->tex_mode, (uint16_t)st->tp_x, (uint16_t)st->tp_y, clut_x, clut_y, rep_slot,
                            slot_y ? 1 : 0);
        else if (title_route_quad(rv, tex_kind, (uint8_t)(tex && raw), (uint8_t)abe, (uint8_t)st->abr,
                                  (uint8_t)st->tex_mode, (uint16_t)st->tp_x, (uint16_t)st->tp_y,
                                  clut_x, clut_y, rep_slot))
            return;
    }

    int count = nxf > 0 ? nxf : 1;
    for (int k = 0; k < count; k++) {
        float x0 = (float)sext11(xy), y0 = (float)sext11(xy >> 16);
        float x1 = x0 + (float)w, y1 = y0 + (float)h;
        int16_t cx0 = (int16_t)(st->e3x * g_scale);
        int16_t cy0 = (int16_t)(st->e3y - slot_y);
        int16_t cx1 = (int16_t)((st->e4x + 1) * g_scale);
        int16_t cy1 = (int16_t)(st->e4y - slot_y + 1);

        if (nxf > 0) {
            const VkXform *f = &xf[k];
            x0 = moved_coord((float)(f->x - st->offx), st->offx, f->cx, f->dx, f->sx);
            x1 = moved_coord((float)(f->x - st->offx + w), st->offx, f->cx, f->dx, f->sx);
            y0 = moved_coord((float)(f->y - st->offy), st->offy, f->cy, f->dy, f->sy);
            y1 = moved_coord((float)(f->y - st->offy + h), st->offy, f->cy, f->dy, f->sy);
            if (f->clip1 > f->clip0) {
                int c0 = f->clip0;
                int c1 = f->clip1;
                if (c0 > cx0) cx0 = (int16_t)c0;
                if (c1 < cx1) cx1 = (int16_t)c1;
                if (cx1 <= cx0) continue;
            }
        }
        x0 += (float)st->offx; x1 += (float)st->offx;
        y0 += (float)st->offy - (float)slot_y;
        y1 += (float)st->offy - (float)slot_y;

        if (x1 <= 0.0f || x0 >= 1024.0f || y1 <= -240.0f || y0 >= 512.0f) continue;

        const float z = s->d_any && nxf > 0 && xf[k].z > 0.0f ? depth_of(s, xf[k].z) : 0.0f;
        PsxVertex v0 = { x0, y0, z, 1.0f, ua, va, col };
        PsxVertex v1 = { x1, y0, z, 1.0f, ub, va, col };
        PsxVertex v2 = { x0, y1, z, 1.0f, ua, vb, col };
        PsxVertex v3 = { x1, y1, z, 1.0f, ub, vb, col };
        PsxVertex t0[3] = { v0, v1, v2 };
        PsxVertex t1[3] = { v1, v2, v3 };
        slot_push_tri(s, t0, tex_kind, (uint8_t)(tex && raw), (uint8_t)abe, (uint8_t)st->abr,
                      (uint8_t)st->tex_mode, (uint16_t)st->tp_x, (uint16_t)st->tp_y,
                      clut_x, clut_y, cx0, cy0, cx1, cy1, rep_slot);
        slot_push_tri(s, t1, tex_kind, (uint8_t)(tex && raw), (uint8_t)abe, (uint8_t)st->abr,
                      (uint8_t)st->tex_mode, (uint16_t)st->tp_x, (uint16_t)st->tp_y,
                      clut_x, clut_y, cx0, cy0, cx1, cy1, rep_slot);
    }
}

static void record_line(Gp0State *st, float x0, float y0, uint32_t c0, float x1, float y1, uint32_t c1,
                        int abe, const VkXform *xf) {
    /* The PS1 draws a line through the centres of the pixels at its ends, both ends included: the
     * line at x = 10 fills column 10, [10, 11). Drawn about x itself, as before, it straddled
     * columns 9 and 10 and stopped half a pixel short, which split the window borders' edges
     * into a thin second line once scaled to the screen. */
    x0 += 0.5f; y0 += 0.5f; x1 += 0.5f; y1 += 0.5f;
    if (xf) {
        x0 = moved_coord(x0, st->offx, xf->cx, xf->dx, xf->sx);
        x1 = moved_coord(x1, st->offx, xf->cx, xf->dx, xf->sx);
    }
    int slot_y = (st->e3y >= 240) ? 240 : 0;
    CmdSlot *s = active_slot_for_y(slot_y);
    slot_prepare(s);

    x0 += (float)st->offx; x1 += (float)st->offx;
    y0 += (float)st->offy - (float)slot_y;
    y1 += (float)st->offy - (float)slot_y;

    /* Expand 1px line into a thin quad (2 triangles) */
    float dx = x1 - x0, dy = y1 - y0;
    float len = sqrtf(dx * dx + dy * dy);
    float nx = (len > 0.001f) ? (-dy / len * 0.5f) : 0.0f;
    float ny = (len > 0.001f) ? ( dx / len * 0.5f) : 0.5f;
    /* stretch half a pixel past each end, so the end pixels are covered whole (a single point
     * becomes a 1x1 square) */
    float ex = (len > 0.001f) ? (dx / len * 0.5f) : 0.5f;
    float ey = (len > 0.001f) ? (dy / len * 0.5f) : 0.0f;
    x0 -= ex; y0 -= ey; x1 += ex; y1 += ey;

    uint32_t col0 = psx_col_to_abgr(c0, 0xFF);
    uint32_t col1 = psx_col_to_abgr(c1, 0xFF);
    PsxVertex v0 = { x0 - nx, y0 - ny, 0.0f, 1.0f, 0, 0, col0 };
    PsxVertex v1 = { x0 + nx, y0 + ny, 0.0f, 1.0f, 0, 0, col0 };
    PsxVertex v2 = { x1 - nx, y1 - ny, 0.0f, 1.0f, 0, 0, col1 };
    PsxVertex v3 = { x1 + nx, y1 + ny, 0.0f, 1.0f, 0, 0, col1 };
    int16_t cx0 = (int16_t)(st->e3x * g_scale), cy0 = (int16_t)(st->e3y - slot_y);
    int16_t cx1 = (int16_t)((st->e4x + 1) * g_scale), cy1 = (int16_t)(st->e4y - slot_y + 1);
    PsxVertex t0[3] = { v0, v1, v2 };
    PsxVertex t1[3] = { v1, v2, v3 };
    slot_push_tri(s, t0, 0, 0, (uint8_t)abe, (uint8_t)st->abr, 0, 0, 0, 0, 0, cx0, cy0, cx1, cy1, -1);
    slot_push_tri(s, t1, 0, 0, (uint8_t)abe, (uint8_t)st->abr, 0, 0, 0, 0, 0, cx0, cy0, cx1, cy1, -1);
}

static void record_fill(const uint32_t *p) {
    int x = p[1] & 0x3F0u;
    int y = (p[1] >> 16) & 0x1FFu;
    int w = ((p[2] & 0x3FFu) + 0xFu) & ~0xFu;
    int h = (p[2] >> 16) & 0x1FFu;
    if (!w || !h) return;

    uint8_t r = p[0] & 0xFFu;
    uint8_t g = (p[0] >> 8) & 0xFFu;
    uint8_t b = (p[0] >> 16) & 0xFFu;
    uint32_t clear_rgba = ((uint32_t)r << 24) | ((uint32_t)g << 16) | ((uint32_t)b << 8) | 0xFFu;

    /* Full-buffer clear resets the command list for that display buffer */
    if (x == 0 && w >= 256 && h >= 200) {
        int slot_y = (y >= 240) ? 240 : 0;
        CmdSlot *s = active_slot_for_y(slot_y);
        slot_clear(s, clear_rgba);
        return;
    }

    /* Partial fill inside a display buffer -> emit a solid quad */
    if (x < 640) {
        int slot_y = (y >= 240) ? 240 : 0;
        CmdSlot *s = active_slot_for_y(slot_y);
        slot_prepare(s);
        float x0 = (float)x, y0 = (float)(y - slot_y);
        float x1 = x0 + (float)w, y1 = y0 + (float)h;
        uint32_t col = psx_col_to_abgr(p[0], 0xFF);
        PsxVertex v0 = { x0, y0, 0.0f, 1.0f, 0, 0, col };
        PsxVertex v1 = { x1, y0, 0.0f, 1.0f, 0, 0, col };
        PsxVertex v2 = { x0, y1, 0.0f, 1.0f, 0, 0, col };
        PsxVertex v3 = { x1, y1, 0.0f, 1.0f, 0, 0, col };
        PsxVertex t0[3] = { v0, v1, v2 };
        PsxVertex t1[3] = { v1, v2, v3 };
        slot_push_tri(s, t0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, (int16_t)(640 * g_scale), 240, -1);
        slot_push_tri(s, t1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, (int16_t)(640 * g_scale), 240, -1);
    }
}

static void record_env(Gp0State *st, uint32_t w) {
    switch (w >> 24) {
        case 0xE1:
            set_texpage(st, w);
            st->flip_x = (w >> 12) & 1u;
            st->flip_y = (w >> 13) & 1u;
            break;
        case 0xE2:
            st->win = w & 0x3FFu ? w & 0xFFFFFu : 0;    /* (no bit masked: no window) */
            break;
        case 0xE6:
            st->mask_set = w & 1u;
            break;
        case 0xE3:
            st->e3x = (int)(w & 0x3FFu);
            st->e3y = (int)((w >> 10) & 0x1FFu);
            break;
        case 0xE4:
            st->e4x = (int)(w & 0x3FFu);
            st->e4y = (int)((w >> 10) & 0x1FFu);
            break;
        case 0xE5:
            st->offx = sext11(w);
            st->offy = sext11(w >> 11);
            break;
        default:
            break;
    }
}

/* ------------------------------------------------------------------ vkr_* hooks */
int vkr_init(int scale, int ssaa) {
    (void)ssaa;
    if (!g_c3d_inited) {
        if (!c3d_gpu_init()) return 0;
    }
    g_scale = (scale >= 2) ? scale : 2;
    if (g_scale > 2) g_scale = 2;
    g_vk = g_scale;
    g_vk_cpu_off = 1;
    LOGI("c3d: Citro3D PS1 GPU renderer initialized at %dx (CPU raster off)", g_vk);
    return 1;
}

static void vkr_gp0_rec(const uint32_t *p, const VkXform *xf, int nxf, int edge, const VkRep *rep,
                        const float *prec);
void vkr_gp0(const uint32_t *p, const VkXform *xf, int nxf, int edge, const VkRep *rep,
             const float *prec, const int32_t *under) {
    (void)under;
    if (!g_c3d_inited || !p) return;
    vkr_gp0_rec(p, xf, nxf, edge, rep, prec);
}
static void vram_rows_written(int x, int y, int w, int h, int first_page);
static void vkr_gp0_rec(const uint32_t *p, const VkXform *xf, int nxf, int edge, const VkRep *rep,
                        const float *prec) {
    Gp0State *st = &g_st[g_cur_target];
    uint32_t op = p[0] >> 24;

    switch (op >> 5) {
        case 0:
            if (op == 0x02) {
                record_fill(p);
                if (g_cur_target == 0)      /* its VRAM rows, for the texture pieces */
                    vram_rows_written((int)(p[1] & 0x3F0u), (int)((p[1] >> 16) & 0x1FFu),
                                      (int)(((p[2] & 0x3FFu) + 15) & ~15u), (int)((p[2] >> 16) & 0x1FFu), 10);
            }
            break;
        case 4:                             /* VRAM to VRAM copy: its rows (as the fill's) */
            /* (two pixels onto themselves: the game only waits for the GPU with it, every frame) */
            if (g_cur_target == 0 && ((p[1] ^ p[2]) & 0x01FF03FFu || st->mask_set)) {
                int w = (int)(p[3] & 0x3FFu), h = (int)((p[3] >> 16) & 0x1FFu);
                vram_rows_written((int)(p[2] & 0x3FFu), (int)((p[2] >> 16) & 0x1FFu), w ? w : 1024, h ? h : 512, 0);
            }
            break;
        case 1:
            record_polygon(st, p, nxf ? xf : NULL, edge, rep, prec);
            break;
        case 2: {
            int abe = (op >> 1) & 1;
            float x0 = (float)sext11(p[1]), y0 = (float)sext11(p[1] >> 16);
            uint32_t c0 = p[0] & 0xFFFFFFu;
            float x1, y1; uint32_t c1;
            if (op & 0x10) {
                c1 = p[2] & 0xFFFFFFu;
                x1 = (float)sext11(p[3]); y1 = (float)sext11(p[3] >> 16);
            } else {
                c1 = c0;
                x1 = (float)sext11(p[2]); y1 = (float)sext11(p[2] >> 16);
            }
            record_line(st, x0, y0, c0, x1, y1, c1, abe, nxf ? xf : NULL);
            if (op & 0x08) {
                st->pl_gouraud = (op >> 4) & 1;
                st->pl_abe = abe;
                st->pl_count = 0;
                st->pl_x = x1; st->pl_y = y1; st->pl_col = c1;
            }
            break;
        }
        case 3:
            record_rect(st, p, xf, nxf, rep);
            break;
        case 7:
            record_env(st, p[0]);
            break;
        default:
            break;
    }
}

void vkr_polyline(uint32_t w) {
    if (!g_c3d_inited) return;
    Gp0State *st = &g_st[g_cur_target];
    if (st->pl_count == 0 && (w & 0xF000F000u) == 0x50005000u) return;
    st->pl_words[st->pl_count++] = w;
    if (st->pl_count < (st->pl_gouraud ? 2 : 1)) return;
    st->pl_count = 0;
    uint32_t c1 = st->pl_gouraud ? (st->pl_words[0] & 0xFFFFFFu) : st->pl_col;
    uint32_t xy = st->pl_gouraud ? st->pl_words[1] : st->pl_words[0];
    float x1 = (float)sext11(xy), y1 = (float)sext11(xy >> 16);
    record_line(st, st->pl_x, st->pl_y, st->pl_col, x1, y1, c1, st->pl_abe, NULL);
    st->pl_x = x1; st->pl_y = y1; st->pl_col = c1;
}

/* a fill or a VRAM copy wrote these rows: the texture cache converts only the 32x32 pieces
 * whose rows were written since (tex_cache_get), so the rows a fill or a copy wrote are noted as
 * an upload's are, and the pages' generation too, from the page column first_page on: the game moves
 * its water with copies alone (each frame the river's, the waterfall's and the sea's image onto itself, a
 * few rows on).  A fill counts only right of the frame buffers, x >= 640, where the textures are; the game
 * clears the others each frame and nothing is drawn with them. */
static void vram_rows_written(int x, int y, int w, int h, int first_page) {
    if (w <= 0 || h <= 0) return;
    int x0 = x & 1023, y0 = y & 511;
    int columns = ((x0 & 63) + w + 63) / 64;
    if (columns > 16) columns = 16;
    if (++g_vram_gen == 0) {
        memset(g_vram_page_gen, 0, sizeof g_vram_page_gen);
        memset(g_vram_clut_gen, 0, sizeof g_vram_clut_gen);
        for (int i = 0; i < g_tex_nslots; i++) g_tex_cache[i].used = false;
        memset(g_tex_bucket, 0, sizeof g_tex_bucket);
        g_vram_gen = 1;
    }
    for (int col = 0; col < columns; col++) {
        int c = ((x0 >> 6) + col) & 15;
        if (c >= first_page) {
            g_vram_page_gen[c][y0 >= 256] = g_vram_gen;
            if ((y0 & 255) + h > 256) g_vram_page_gen[c][y0 < 256] = g_vram_gen;
        }
        for (int i = 0; i < h && i < 512; i++)
            g_vram_clut_gen[(y0 + i) & 511][c] = g_vram_gen;
    }
}

void vkr_upload(int x, int y, int w, int h, const uint16_t *vram) {
    (void)vram;
    if (w <= 0 || h <= 0) return;

    /* Target 1 is the frame-interpolation replay copy: its VRAM is a snapshot of the
     * main VRAM that was already uploaded; do NOT invalidate the texture cache here! */
    if (g_cur_target == 1) return;

    /* Mark touched texpage columns and CLUT row segments dirty. */
    int x0 = x & 1023, y0 = y & 511;
    int columns = ((x0 & 63) + w + 63) / 64;
    if (columns > 16) columns = 16;
    int row0 = y0 >= 256 ? 1 : 0;
    bool crosses_page_row = (y0 & 255) + h > 256;

    if (++g_vram_gen == 0) {
        memset(g_vram_page_gen, 0, sizeof g_vram_page_gen);
        memset(g_vram_clut_gen, 0, sizeof g_vram_clut_gen);
        for (int i = 0; i < g_tex_nslots; i++) g_tex_cache[i].used = false;
        memset(g_tex_bucket, 0, sizeof g_tex_bucket);
        g_vram_gen = 1;
    }
    for (int col = 0; col < columns; col++) {
        int c = ((x0 >> 6) + col) & 15;
        g_vram_page_gen[c][row0] = g_vram_gen;
        if (crosses_page_row) g_vram_page_gen[c][row0 ^ 1] = g_vram_gen;
        for (int i = 0; i < h && i < 512; i++)
            g_vram_clut_gen[(y0 + i) & 511][c] = g_vram_gen;
    }

    /* If the game uploads directly into a display buffer (e.g. splash screens, loading screens),
     * record a 15bpp VRAM textured quad into that slot so it displays! */
    if (x0 < 320) hw_changes += 1000;
    if (x0 < 320 && w >= 16 && h >= 16) {
        int slot_y = (y0 >= 240) ? 240 : 0;
        CmdSlot *s = active_slot_for_y(slot_y);
        slot_prepare(s);
        int rem_w = w;
        int cur_x = x0;
        while (rem_w > 0) {
            int cw = rem_w > 256 ? 256 : rem_w;
            int ch = h > 256 ? 256 : h;
            uint16_t tp_x = (uint16_t)(cur_x & ~63);
            uint16_t tp_y = (uint16_t)(slot_y >= 240 ? 256 : 0);
            float u0 = (float)(cur_x - tp_x) / 256.0f;
            float u1 = (float)(cur_x - tp_x + cw) / 256.0f;
            float v0 = 1.0f - ((float)(y0 - tp_y) / 256.0f);
            float v1 = 1.0f - ((float)(y0 - tp_y + ch) / 256.0f);
            if (y0 < tp_y) { tp_y = 0; v0 = 1.0f - ((float)y0 / 256.0f); v1 = 1.0f - ((float)(y0 + ch) / 256.0f); }
            float dx0 = (float)cur_x, dy0 = (float)(y0 - slot_y);
            float dx1 = dx0 + (float)cw, dy1 = dy0 + (float)ch;
            PsxVertex p0 = { dx0, dy0, 0, 1, u0, v0, 0xFFFFFFFFu };
            PsxVertex p1 = { dx1, dy0, 0, 1, u1, v0, 0xFFFFFFFFu };
            PsxVertex p2 = { dx0, dy1, 0, 1, u0, v1, 0xFFFFFFFFu };
            PsxVertex p3 = { dx1, dy1, 0, 1, u1, v1, 0xFFFFFFFFu };
            PsxVertex t0[3] = { p0, p1, p2 };
            PsxVertex t1[3] = { p1, p2, p3 };
            slot_push_tri(s, t0, 1, 1, 0, 0, 2, tp_x, tp_y, 0, 0, 0, 0, (int16_t)(640 * g_scale), 240, -1);
            slot_push_tri(s, t1, 1, 1, 0, 0, 2, tp_x, tp_y, 0, 0, 0, 0, (int16_t)(640 * g_scale), 240, -1);
            cur_x += cw;
            rem_w -= cw;
        }
    }
}

void vkr_download(int x, int y, int w, int h, uint16_t *vram) { (void)x; (void)y; (void)w; (void)h; (void)vram; }
void vkr_sync(int x, int y, int w, int h, uint16_t *vram) { (void)x; (void)y; (void)w; (void)h; (void)vram; }
static void c3d_replay_wait(void);
void vkr_display(uint32_t *out, int *w, int *h, int x, int y, int dw, int dh) {
    (void)out; (void)x; (void)y;
    if (w) *w = dw * g_scale;
    if (h) *h = dh * g_scale;
    if (g_cur_target == 1) c3d_replay_wait();
    if (g_cur_target == 1 && g_interp_ready) {
        g_use_interp_slot = 1;
        g_interp_ready = 0;
    }
}

void vkr_vblank(int shown, int x, int y, int dw, int dh) {
    g_disp_shown = shown;
    g_disp_x = x;
    g_disp_y = y;
    g_disp_w = dw > 0 ? dw : 320;
    g_disp_h = dh > 0 ? dh : 240;
    g_present_slot = (y >= 240) ? 1 : 0;
    g_use_interp_slot = 0;
}

void vkr_kick(int x, int y, int dw, int dh) {
    (void)x; (void)y; (void)dw; (void)dh;
    if (g_cur_target == 1) {
        g_interp_ready = 1;
    }
}

int  vkr_window(int win, int kind, void *a, void *b) { (void)win; (void)kind; (void)a; (void)b; return 1; }
void vkr_window_size(int win, int w, int h) { (void)win; (void)w; (void)h; }
void vkr_vsync(int win, int on) { (void)win; (void)on; }
void vkr_want_pixels(int want) { (void)want; }
int  vkr_keep(int slot) { (void)slot; return 1; }
void vkr_present(int win, int slot, const uint32_t *px, int w, int h, double aspect, int scaling) {
    (void)win; (void)slot; (void)px; (void)w; (void)h; (void)aspect; (void)scaling;
}
void vkr_overlay(int win, const VkHdPiece *p, int n) {
    if (win != 0) return;
    if (!p || n <= 0) { g_hd_overlay_n = 0; return; }
    if (n > MAX_HD_OVERLAY) n = MAX_HD_OVERLAY;
    memcpy(g_hd_overlay, p, (size_t)n * sizeof(VkHdPiece));
    g_hd_overlay_n = n;
}
void vkr_crt(int mode, const float *params, int n, int smooth) { (void)mode; (void)params; (void)n; (void)smooth; }
void vkr_paused_frame(void) {}
void vkr_target(int k) { g_cur_target = (k & 1); }
int  vkr_enter(int set) { (void)set; int o = g_cur_target; g_cur_target = 0; return o; }

/* ------------------------------------------------------------------ Citro3D init / shutdown */
#define DISPLAY_TRANSFER_FLAGS \
    (GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) | \
     GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) | \
     GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO))
#define BOTTOM_TRANSFER_FLAGS \
    (GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB565))

bool c3d_gpu_init(void) {
    if (g_c3d_inited) return true;
    init_morton_lut();
    LightLock_Init(&g_rep_lock);
    svcGetThreadPriority(&g_main_prio, CUR_THREAD_HANDLE);

    C3D_Init(C3D_DEFAULT_CMDBUF_SIZE * 2);

    g_top_target = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
    C3D_RenderTargetSetOutput(g_top_target, GFX_TOP, GFX_LEFT, DISPLAY_TRANSFER_FLAGS);

    if (!g_top_target) return false;
    g_bot_target = C3D_RenderTargetCreate(240, 320, GPU_RB_RGBA8, -1);
    if (g_bot_target) C3D_RenderTargetSetOutput(g_bot_target, GFX_BOTTOM, GFX_LEFT, BOTTOM_TRANSFER_FLAGS);
    if (C3D_TexInitVRAM(&g_hold_tex, 256, 512, GPU_RGBA8)) {
        C3D_TexSetFilter(&g_hold_tex, GPU_NEAREST, GPU_NEAREST);
        g_hold_target = C3D_RenderTargetCreateFromTex(&g_hold_tex, GPU_TEXFACE_2D, 0, GPU_RB_DEPTH24_STENCIL8);
    }

    g_dvlb = DVLB_ParseFile((u32 *)psx_shbin, psx_shbin_size);
    shaderProgramInit(&g_prog);
    shaderProgramSetVsh(&g_prog, &g_dvlb->DVLE[0]);
    g_uloc_proj = shaderInstanceGetUniformLocation(g_prog.vertexShader, "projection");

    AttrInfo_Init(&g_attr);
    AttrInfo_AddLoader(&g_attr, 0, GPU_FLOAT, 4);         /* v0: x, y, z, w */
    AttrInfo_AddLoader(&g_attr, 1, GPU_FLOAT, 2);         /* v1: u, v */
    AttrInfo_AddLoader(&g_attr, 2, GPU_UNSIGNED_BYTE, 4); /* v2: r, g, b, a */

    for (int i = 0; i < NUM_VBUF; i++) {
        g_vbuf[i] = (PsxVertex *)linearAlloc(MAX_VERTS * sizeof(PsxVertex));
        if (!g_vbuf[i]) return false;
    }
    for (int i = 0; i < NUM_SLOTS; i++) {
        memset(&g_slots[i], 0, sizeof(CmdSlot));
        g_slots[i].verts = g_vbuf[i];
        g_slots[i].base_y = (i == 1) ? 240 : 0;
        g_slots[i].clear_color = 0x000000FFu;
    }
    g_pres_top.verts = g_vbuf[NUM_SLOTS];
    memset(&g_title_bot_slot, 0, sizeof(CmdSlot));
    g_title_bot_slot.verts = (PsxVertex *)linearAlloc(MAX_VERTS * sizeof(PsxVertex));
    g_title_bot_slot.clear_color = 0x000000FFu;
    g_pres_title.verts = (PsxVertex *)linearAlloc(MAX_VERTS * sizeof(PsxVertex));
    if (!g_title_bot_slot.verts || !g_pres_title.verts) return false;
    g_ov = (PsxVertex *)linearAlloc(OV_VERTS * sizeof(PsxVertex));
    if (!g_pres_top.verts || !g_ov) return false;

    /* Pre-allocate all 48 PS1 texture cache slots up front before the NATSUME logo
     * so opening the title screen or entering new areas never stalls on linearAlloc(). */
    memset(g_tex_bucket, 0, sizeof g_tex_bucket);
    {
        bool n3ds = false;
        APT_CheckNew3DS(&n3ds);
        g_tex_cap = n3ds ? TEX_CACHE_MAX : TEX_CACHE_MAX_OLD;
    }
    g_tex_nslots = 0;
    for (int i = 0; i < TEX_CACHE_SLOTS; i++) {
        if (!C3D_TexInit(&g_tex_cache[i].tex, 256, 256, GPU_RGBA5551)) break;
        C3D_TexSetFilter(&g_tex_cache[i].tex, GPU_NEAREST, GPU_NEAREST);
        C3D_TexSetWrap(&g_tex_cache[i].tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
        g_tex_cache[i].allocated = true;
        g_tex_nslots = i + 1;
    }
    LOGI("c3d: tex cache %d slots (grows to %d), linear free %u KB", g_tex_nslots, g_tex_cap,
         (unsigned)(linearSpaceFree() / 1024));

    memset(g_st, 0, sizeof g_st);
    for (int i = 0; i < 2; i++) {
        g_st[i].e4x = 319;
        g_st[i].e4y = 239;
    }

    g_c3d_inited = true;
    return true;
}

void c3d_reset_state(void) {
    c3d_sync();   /* it clears g_slots[2], which the presentation thread may be writing */
    g_rt_deferred = NULL;
    if (g_rt_on) LightEvent_Signal(&g_rt_replay);   /* no replay is to run now */
    for (int i = 0; i < NUM_SLOTS; i++) {
        g_slots[i].nverts = 0;
        g_slots[i].nbatches = 0;
        depth_start(&g_slots[i]);
        g_slots[i].clear_color = 0x000000FFu;
        g_slots[i].has_draw = false;
        g_slots[i].dirty_reset = false;
    }
    g_hd_overlay_n = 0;
}

static void rt_stop(void);
void c3d_gpu_shutdown(void) {
    if (!g_c3d_inited) return;
    rt_stop();
    for (int i = 0; i < g_tex_nslots; i++) {
        if (g_tex_cache[i].allocated) {
            C3D_TexDelete(&g_tex_cache[i].tex);
            g_tex_cache[i].allocated = false;
            g_tex_cache[i].used = false;
        }
    }
    for (int i = 0; i < REP_CACHE_SLOTS; i++) {
        if (g_rep_cache[i].used) {
            C3D_TexDelete(&g_rep_cache[i].tex);
            g_rep_cache[i].used = false;
        }
    }
    for (int i = 0; i < NUM_SLOTS; i++) g_slots[i].verts = NULL;
    for (int i = 0; i < NUM_VBUF; i++) {
        if (g_vbuf[i]) linearFree(g_vbuf[i]);
        g_vbuf[i] = NULL;
    }
    linearFree(g_ov);
    g_ov = NULL;
    g_pres_top.verts = NULL;
    if (g_title_bot_slot.verts) linearFree(g_title_bot_slot.verts);
    if (g_pres_title.verts) linearFree(g_pres_title.verts);
    g_title_bot_slot.verts = g_pres_title.verts = NULL;
    shaderProgramFree(&g_prog);
    DVLB_Free(g_dvlb);
    t3_target = -1;            /* gfx's own two buffers again */
    t3_held = -1;
    t3_front = NULL;
    if (!port_closing) {      /* (they wait for the chip, which the HOME menu may hold: the process's end frees them) */
        C3D_Fini();
    }
    g_c3d_inited = false;
}

/* ------------------------------------------------------------------ Top Screen Execution */
static void configure_blend(uint8_t abe, uint8_t abr, uint8_t textured) {
    if (textured == 2 && !abe) {
        /* Smooth RGBA8 replacement texture (portraits/texpack): standard alpha blend */
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                       GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                       GPU_ONE, GPU_ZERO);
        return;
    }
    if (!abe) {
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                       GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
        return;
    }
    switch (abr & 3u) {
        case 0: /* 0.5*B + 0.5*F */
            C3D_BlendingColor(0x80808080u);
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                           GPU_CONSTANT_ALPHA, GPU_ONE_MINUS_CONSTANT_ALPHA,
                           GPU_ONE, GPU_ZERO);
            break;
        case 1: /* B + F */
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                           GPU_ONE, GPU_ONE, GPU_ONE, GPU_ZERO);
            break;
        case 2: /* B - F */
            C3D_AlphaBlend(GPU_BLEND_REVERSE_SUBTRACT, GPU_BLEND_ADD,
                           GPU_ONE, GPU_ONE, GPU_ONE, GPU_ZERO);
            break;
        case 3: /* B + 0.25*F */
            C3D_BlendingColor(0x40404040u);
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                           GPU_CONSTANT_ALPHA, GPU_ONE, GPU_ONE, GPU_ZERO);
            break;
    }
}

static void configure_tev(uint8_t textured, uint8_t raw) {
    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    if (textured == 0) {
        C3D_TexEnvSrc(env, C3D_Both, GPU_PRIMARY_COLOR, 0, 0);
        C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
    } else if (raw) {
        C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, 0, 0);
        C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
    } else {
        /* PS1 texture color modulation: tex * color * 2.0 */
        C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
        C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
        C3D_TexEnvScale(env, C3D_RGB, GPU_TEVSCALE_2);
    }
    /* Clear stage 1..5 */
    for (int i = 1; i < 6; i++)
        C3D_TexEnvInit(C3D_GetTexEnv(i));
}

/* (After the dusklight-3ds port's retained draws.) C3D_DrawArrays is C3Di_UpdateContext and
 * then eleven GPUCMD_Add calls of one word each, the same eleven every time but for the primitive,
 * the count and the first vertex, and it marks the frame as having drawn (citro3d 1.7: bit 1 of the
 * context's flags, the word at byte 32 of __C3D_Context). draw_arrays writes those 22 words itself
 * after C3Di_UpdateContext and sets that bit. It learns them from citro3d: the first draw of the
 * session goes through C3D_DrawArrays and its words and the bit are compared with ours; any
 * difference keeps citro3d for the session. With no room left in the command buffer, citro3d
 * draws (and splits it). */
void C3Di_UpdateContext(void);
extern u32 __C3D_Context[];
static const u32 g_draw_words[22] = {
    0, 0x0002025e, 1, 0x000f025f, 0x80000000u, 0x000f0227, 0, 0x000f0228, 0, 0x000f022a,
    1, 0x00010253, 0, 0x00010245, 1, 0x000f022e, 1, 0x00010245, 0, 0x00010253, 1, 0x000f0231,
};
static int g_draw_fast = -1;        /* -1 not learned yet, 0 citro3d, 1 ours */
static void draw_arrays(GPU_Primitive_t prim, int first, int count) {
    if (g_draw_fast == 1) {
        C3Di_UpdateContext();
        u32 at = gpuCmdBufOffset;
        if (gpuCmdBuf && at + 22 <= gpuCmdBufSize) {
            u32 *c = gpuCmdBuf + at;
            memcpy(c, g_draw_words, sizeof g_draw_words);
            c[0] = (u32)prim;
            c[6] = (u32)count;
            c[8] = (u32)first;
            gpuCmdBufOffset = at + 22;
            __C3D_Context[8] |= 2u;
            return;
        }
        C3D_DrawArrays(prim, first, count);
        return;
    }
    if (g_draw_fast == 0) {
        C3D_DrawArrays(prim, first, count);
        return;
    }
    C3Di_UpdateContext();
    u32 *buf = gpuCmdBuf;
    u32 at = gpuCmdBufOffset;
    u32 flags0 = __C3D_Context[8];
    __C3D_Context[8] = flags0 & ~2u;
    C3D_DrawArrays(prim, first, count);
    u32 flags1 = __C3D_Context[8];
    __C3D_Context[8] |= flags0 & 2u;
    u32 c[22];
    memcpy(c, g_draw_words, sizeof c);
    c[0] = (u32)prim;
    c[6] = (u32)count;
    c[8] = (u32)first;
    g_draw_fast = (buf && gpuCmdBuf == buf && gpuCmdBufOffset == at + 22 && !memcmp(buf + at, c, sizeof c) &&
                   flags1 == ((flags0 & ~2u) | 2u)) ? 1 : 0;
    LOGI("c3d: draws %s", g_draw_fast ? "written here (the words match citro3d's)" : "through citro3d (its words differ)");
}

/* ------------------------------------------------------------------ Presentation
 * A frame is shown in two steps. prepare_frame runs on the game's thread when the frame is handed
 * over: it copies the recorded slot into the presented copy,
 * puts the textures they draw with into the caches, and settles everything else drawing reads. It
 * runs only while the 3DS GPU is idle and the presentation thread waits, so a texture is never
 * rewritten under a draw. render_frame then draws that copy: on the presentation thread (another
 * core of the New 3DS), while the game goes on with the next frame, or right away on the game's
 * thread when there is no such thread. */

/* the textures a frame's batches resolve, by page and palette: the area's ~1100 batches
 * draw from a few dozen, and a batch whose pieces were all resolved for its page and palette
 * already in this frame takes the same slot without the lookup (tex_cache_get would find that slot,
 * its pieces valid -- the VRAM does not change while a frame is prepared -- and change nothing). A
 * lookup that missed (a slot taken for another page) empties the table, as it may move any slot. */
#define TQ_N 64
typedef struct { uint64_t need; uint32_t ext; uint16_t tp_x, tp_y, clut_x, clut_y; int16_t slot; uint8_t mode, used; } TexQuick;
static TexQuick g_tq[TQ_N];

static int tex_quick_get(uint8_t mode, uint16_t tp_x, uint16_t tp_y, uint16_t clut_x, uint16_t clut_y,
                         uint32_t ext, uint64_t need) {
    uint16_t kx = mode >= 2 ? 0 : clut_x, ky = mode >= 2 ? 0 : clut_y;   /* (15bpp: no palette, as tex_hash) */
    TexQuick *q = &g_tq[((uint32_t)tp_x >> 6 ^ (uint32_t)tp_y >> 4 ^ (uint32_t)mode << 4 ^
                          (uint32_t)kx >> 4 ^ (uint32_t)ky * 5u ^ ext >> 17 ^ ext) & (TQ_N - 1)];
    bool same = q->used && q->mode == mode && q->tp_x == tp_x && q->tp_y == tp_y &&
                q->clut_x == kx && q->clut_y == ky && q->ext == ext;
    if (same && !(need & ~q->need)) {
        return q->slot;
    }
    unsigned miss0 = g_tex_miss;
    int slot = tex_cache_get(mode, tp_x, tp_y, clut_x, clut_y, ext, need);
    if (g_tex_miss != miss0) {
        memset(g_tq, 0, sizeof g_tq);
        same = false;
    }
    if (slot < 0) return slot;
    q->need = same ? q->need | need : need;
    q->mode = mode; q->tp_x = tp_x; q->tp_y = tp_y; q->clut_x = kx; q->clut_y = ky;
    q->ext = ext;
    q->slot = (int16_t)slot;
    q->used = 1;
    return slot;
}

/* the kinds of texels a palette gives: 1 opaque ones, 2 those that blend; kept for the frame */
static struct { uint16_t x, y; uint8_t mode, has; } g_kinds[64];
static int clut_kinds(uint8_t mode, uint16_t x, uint16_t y) {
    if (mode >= 2) return 3;            /* (no palette: any) */
    int i = ((x >> 4) ^ y * 5 ^ mode << 5) & 63, n = mode ? 256 : 16, has = 0;
    if (g_kinds[i].has && g_kinds[i].x == x && g_kinds[i].y == y && g_kinds[i].mode == mode) return g_kinds[i].has;
    const uint16_t *row = gpu_vram() + ((uint32_t)(y & 511) << 10);
    for (int k = 0; k < n && has != 3; k++) {
        uint16_t c = row[(x + k) & 1023];
        if (c) has |= c >> 15 ? 2 : 1;
    }
    if (!has) has = 1;
    g_kinds[i].x = x; g_kinds[i].y = y; g_kinds[i].mode = mode; g_kinds[i].has = (uint8_t)has;
    return has;
}

/* copy a recorded slot into the presented one, resolving every batch's texture */
static void pres_copy(PresSlot *d, const CmdSlot *src) {
    d->nverts = 0;
    d->nbatches = 0;
    if (!d->verts || !src->verts) return;
    if (d == &g_pres_top) d->verts = src->verts;   /* shared (slot_unshare) */
    else memcpy(d->verts, src->verts, src->nverts * sizeof(PsxVertex));   /* (the title's: recorded into again at once) */
    d->nverts = src->nverts;
    if (d == &g_pres_top) {
        memset(g_tq, 0, sizeof g_tq);      /* a new frame's textures */
        memset(g_kinds, 0, sizeof g_kinds);
    }
    for (uint32_t i = 0; i < src->nbatches; i++) {
        DrawBatch b = src->batches[i];
        if (b.vert_count == 0) continue;
        if (b.textured == 1) {
            const float *bx = src->uvbox[i];
            const uint64_t need = b.ext ? ~0ull : tex_box_pieces(bx[0], bx[1], bx[2], bx[3]);
            if (b.abe) {
                int has = clut_kinds(b.tex_mode, b.clut_x, b.clut_y);
                if (has == 1) b.abe = 0;
                else if (has == 3 && d->nbatches + 1 < MAX_BATCHES) {   /* those that blend, then the opaque ones */
                    DrawBatch t = b;
                    t.ext |= V_STP << 20;
                    t.tslot = (int16_t)tex_quick_get(t.tex_mode, t.tp_x, t.tp_y, t.clut_x, t.clut_y, t.ext, need);
                    if (t.tslot >= 0) d->batches[d->nbatches++] = t;
                    b.ext |= V_OPAQUE << 20;
                    b.abe = 0;
                }
            }
            if (d->nbatches >= MAX_BATCHES) break;
            b.tslot = (int16_t)tex_quick_get(b.tex_mode, b.tp_x, b.tp_y, b.clut_x, b.clut_y, b.ext, need);
            if (b.tslot < 0) continue;
        } else if (b.textured == 2) {
            b.tslot = (int16_t)rep_handle_slot(b.rep_slot);
            if (b.tslot < 0) continue;
        } else {
            b.tslot = -1;
        }
        if (d->nbatches < MAX_BATCHES) d->batches[d->nbatches++] = b;
    }
}

/* ---- the pause and the game's own menus on the bottom screen (gpu_thread_view) */
static int view_dark;
static bool view_hold, view_hold_new, view_below;
const char *volatile pause_text = "";
const char *volatile below_button;  /* a button in the corner of the game's picture below (ui.c) */

/* the frames from here on; called while no frame is being handed over */
void c3d_view(int dark, bool hold, bool below) {
    hold = hold && g_hold_target && g_bot_target;
    if (hold && !view_hold) view_hold_new = true;
    view_dark = dark;
    view_hold = hold;
    view_below = below && hold;
}

bool c3d_is_title_screen(void) { return g_title_active; }
bool c3d_title_shown(void) { return g_pres.title_draw; }

/* the bottom screen's picture of the frame (after the top's: its textures stay in the cache) */
static void title_prepare(PresFrame *f, bool again) {
    /* The memory card screens (loading, and saving from a game): the bottom shows the wallpaper while
     * the frame shown on top holds it; the title's art only with a frame of it on top: when the top
     * goes black (leaving the title, or between its pictures) the bottom does too, not frames later */
    if (!again) g_card_active = !g_title_active && f->top_draw && g_card_has[g_present_slot];
    bool title_now = g_title_active && g_frame_seq - g_title_bot_seq <= 2;     /* (the title runs at 30 frames a second) */
    g_title_dark = title_now ? g_title_dark_acc : 255;
    f->title_draw = (title_now || g_card_active) && !f->below && !g_c3d_title_hide && g_title_bot_slot.nverts > 0;
    if (f->title_draw) pres_copy(&g_pres_title, &g_title_bot_slot);
}

/* again: the picture shown last once more (the pause) */
static void prepare_frame(int wide, int sync_draw, bool again) {
    PresFrame *f = &g_pres;
    static CmdSlot *last;
    f->wide = wide;
    f->sync_draw = sync_draw;
    g_frame_seq++;
    if (!again) {
        g_title_active = g_c3d_title_ttl > 0;
        if (g_c3d_title_ttl > 0) g_c3d_title_ttl--;
    }

    CmdSlot *slot = &g_slots[g_present_slot];
    if (again && last) slot = last;
    else if (g_use_interp_slot && g_slots[2].has_draw && g_slots[2].nverts > 0) slot = &g_slots[2];
    if (!again) {
        g_use_interp_slot = 0;
        last = slot;
        if (slot == &g_slots[2]) { mid_frames++; mid_draws += slot->nbatches; }
    }

    f->clear_color = g_disp_shown ? slot->clear_color : 0x000000FFu;
    f->disp_x = g_disp_x;
    f->disp_y = g_disp_y;
    f->disp_w = g_disp_w;
    f->disp_h = g_disp_h;
    f->scale = g_scale;
    f->dark = view_dark;
    f->hold = view_hold;
    f->hold_new = view_hold_new;
    f->below = view_below;
    view_hold_new = false;
    f->label = -1;
    if (f->dark >= 16 || f->below) f->label = tex_cache_get(0, 896, 0, 896, 254, V_ALL, 0x0F0F0F0Full);     /* the game's letters */
    f->top_draw = g_disp_shown && slot->has_draw && slot->nverts > 0;
    f->hd_n = 0;

    if (!f->top_draw) {
        g_stat_draws = g_stat_verts = 0;
        title_prepare(f, again);
        return;
    }
    pres_copy(&g_pres_top, slot);
    g_stat_draws = (int)slot->nbatches;
    g_stat_verts = (int)slot->nverts;
    hw_draws += slot->nbatches;

    /* HD overlay pieces (redrawn portraits) on top at full resolution */
    for (int i = 0; i < g_hd_overlay_n && f->hd_n < MAX_HD_OVERLAY; i++) {
        const VkHdPiece *hp = &g_hd_overlay[i];
        int rs = rep_cache_get(hp->key, hp->w, hp->h, hp->px, NULL, NULL, hp->c8);
        if (rs < 0) continue;
        RepCacheEntry *re = &g_rep_cache[rs];
        float sx0 = hp->x0 / (float)g_scale + (float)g_disp_x;
        float sy0 = hp->y0 / (float)g_scale;
        float sx1 = hp->x1 / (float)g_scale + (float)g_disp_x;
        float sy1 = hp->y1 / (float)g_scale;
        float u0 = hp->u0 / (float)re->tex_w;
        float v0 = 1.0f - (hp->v0 / (float)re->tex_h);
        float u1 = hp->u1 / (float)re->tex_w;
        float v1 = 1.0f - (hp->v1 / (float)re->tex_h);
        PsxVertex q[6] = {
            { sx0, sy0, 0, 1, u0, v0, 0xFFFFFFFFu },
            { sx1, sy0, 0, 1, u1, v0, 0xFFFFFFFFu },
            { sx0, sy1, 0, 1, u0, v1, 0xFFFFFFFFu },
            { sx1, sy0, 0, 1, u1, v0, 0xFFFFFFFFu },
            { sx0, sy1, 0, 1, u0, v1, 0xFFFFFFFFu },
            { sx1, sy1, 0, 1, u1, v1, 0xFFFFFFFFu },
        };
        memcpy(&f->hd_q[f->hd_n * 6], q, sizeof q);
        f->hd_slot[f->hd_n++] = rs;
    }
    if (!again) slot->dirty_reset = true;
    title_prepare(f, again);
}

static void use_verts(const PsxVertex *v) {
    BufInfo_Init(&g_buf);
    BufInfo_Add(&g_buf, v, sizeof(PsxVertex), 3, 0x210);
    C3D_SetBufInfo(&g_buf);
}

/* onto a screen sw dots wide: its columns vp_x..vp_x+vp_w show left..right of the picture's columns.
 * The screens are turned: a picture's x goes up the target's y, its y down the target's x
 * (Mtx_OrthoTilt); the viewport and the scissor are in the target's own terms. */
static void onto(C3D_RenderTarget *rt, int vp_x, int vp_w, float left, float right, float top, float bottom) {
    C3D_Mtx proj;
    C3D_FrameDrawOn(rt);
    C3D_SetViewport(0, (u32)vp_x, 240, (u32)vp_w);
    C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 240, 400);
    C3D_BindProgram(&g_prog);
    C3D_SetAttrInfo(&g_attr);
    Mtx_OrthoTilt(&proj, left, right, bottom, top, -1.0f, 1.0f, true);
    /* the depth as recorded (0 .. -1): all of the chip's few digits for it */
    proj.r[2].x = proj.r[2].y = proj.r[2].w = 0.0f;
    proj.r[2].z = 1.0f;
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_uloc_proj, &proj);
    C3D_CullFace(GPU_CULL_NONE);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
}

/* the prepared frame's picture onto rt, the columns left..left+width of it */
static void draw_scene(C3D_RenderTarget *rt, int sw, int vp_x, int vp_w, int left, int width) {
    const PresFrame *f = &g_pres;
    const PresSlot *slot = &g_pres_top;
    int local_y = f->disp_y >= 240 ? f->disp_y - 240 : f->disp_y;

    C3D_RenderTargetClear(rt, C3D_CLEAR_ALL, f->clear_color, 0);
    onto(rt, vp_x, vp_w, (float)left, (float)(left + width), (float)local_y, (float)(local_y + f->disp_h));
    if (!f->top_draw || slot->nverts == 0) return;
    use_verts(slot->verts);
    C3D_AlphaTest(true, GPU_GREATER, 0);

    int last_tex = -2;
    int last_rep = -2;
    int last_textured = -1, last_raw = -1, last_abe = -1, last_abr = -1;
    int16_t last_cx0 = -1, last_cy0 = -1, last_cx1 = -1, last_cy1 = -1;
    int last_depth = D_OFF;

    for (uint32_t i = 0; i < slot->nbatches; i++) {
        const DrawBatch *b = &slot->batches[i];

        /* the drawing area, and the columns a menu tile's copy may draw to */
        if (b->clip_x0 != last_cx0 || b->clip_y0 != last_cy0 ||
            b->clip_x1 != last_cx1 || b->clip_y1 != last_cy1) {
            int32_t left_s = left * f->scale;
            int32_t width_s = width * f->scale;
            int sy0 = sw - (vp_x + (int)(((int32_t)(b->clip_x1 - left_s) * vp_w + width_s / 2) / width_s));
            int sy1 = sw - (vp_x + (int)(((int32_t)(b->clip_x0 - left_s) * vp_w + width_s / 2) / width_s));
            int sx0 = 240 - (int)(((int32_t)(b->clip_y1 - local_y) * 240) / f->disp_h);
            int sx1 = 240 - (int)(((int32_t)(b->clip_y0 - local_y) * 240) / f->disp_h);
            int y_min = sw - (vp_x + vp_w);
            int y_max = sw - vp_x;
            if (sx0 < 0) sx0 = 0;
            if (sx1 > 240) sx1 = 240;
            if (sy0 < y_min) sy0 = y_min;
            if (sy1 > y_max) sy1 = y_max;
            if (sx1 <= sx0 || sy1 <= sy0) continue;
            C3D_SetScissor(GPU_SCISSOR_NORMAL, (u32)sx0, (u32)sy0, (u32)sx1, (u32)sy1);
            last_cx0 = b->clip_x0; last_cy0 = b->clip_y0;
            last_cx1 = b->clip_x1; last_cy1 = b->clip_y1;
        }

        if (b->textured == 1) {
            if (b->tslot != last_tex || last_textured != 1) {
                C3D_TexBind(0, &g_tex_cache[b->tslot].tex);
                last_tex = b->tslot;
                last_rep = -2;
            }
        } else if (b->textured == 2) {
            if (b->tslot != last_rep || last_textured != 2) {
                C3D_TexBind(0, &g_rep_cache[b->tslot].tex);
                last_rep = b->tslot;
                last_tex = -2;
            }
        }

        if (b->textured != last_textured || b->raw != last_raw) {
            configure_tev(b->textured, b->raw);
            last_raw = b->raw;
        }
        if (b->abe != last_abe || (b->abe && b->abr != last_abr) ||
            ((b->textured == 2) != (last_textured == 2))) {
            configure_blend(b->abe, b->abr, b->textured);
            last_abe = b->abe;
            last_abr = b->abr;
        }
        last_textured = b->textured;
        const int depth = b->abe || rt == g_bot_target ? D_OFF : b->depth;      /* (the bottom one has no depth buffer) */
        if (depth != last_depth) {
            if (b->depth == D_WIPE && depth == D_OFF) continue;
            C3D_DepthTest(depth != D_OFF, depth == D_SOLID ? GPU_GEQUAL : GPU_ALWAYS,
                          depth == D_OFF ? GPU_WRITE_COLOR : depth == D_WIPE ? GPU_WRITE_DEPTH : GPU_WRITE_ALL);
            C3D_AlphaTest(depth != D_WIPE, depth == D_WIPE ? GPU_ALWAYS : GPU_GREATER, 0);
            last_depth = depth;
        }

        draw_arrays(GPU_TRIANGLES, (int)b->first_vert, (int)b->vert_count);
    }

    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);

    /* HD overlay pieces (redrawn portraits) on top at full resolution */
    if (f->hd_n > 0 && g_ov_n + f->hd_n * 6 <= OV_VERTS) {
        PsxVertex *q = g_ov + g_ov_n;
        memcpy(q, f->hd_q, (size_t)f->hd_n * 6 * sizeof(PsxVertex));
        GSPGPU_FlushDataCache(q, (u32)f->hd_n * 6 * sizeof(PsxVertex));
        C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 240, 400);
        use_verts(g_ov);
        configure_tev(2, 1);
        configure_blend(0, 0, 2);
        for (int i = 0; i < f->hd_n; i++) {
            C3D_TexBind(0, &g_rep_cache[f->hd_slot[i]].tex);
            C3D_DrawArrays(GPU_TRIANGLES, g_ov_n + i * 6, 6);
        }
        g_ov_n += f->hd_n * 6;
    }
}

/* the title's art or the memory card's wallpaper on the bottom screen, 1:1 (prepare_frame) */
static void draw_title_animals(void);
static void render_bottom_title(void) {
    const PresSlot *slot = &g_pres_title;
    C3D_RenderTargetClear(g_bot_target, C3D_CLEAR_ALL, 0x000000FFu, 0);
    onto(g_bot_target, 0, 320, 0.0f, 320.0f, 0.0f, 240.0f);
    GSPGPU_FlushDataCache(slot->verts, slot->nverts * sizeof(PsxVertex));
    use_verts(slot->verts);
    C3D_AlphaTest(true, GPU_GREATER, 0);
    int last_tex = -2, last_rep = -2, last_textured = -1, last_raw = -1, last_abe = -1, last_abr = -1;
    for (uint32_t i = 0; i < slot->nbatches; i++) {
        const DrawBatch *b = &slot->batches[i];
        if (b->textured == 1) {
            if (b->tslot != last_tex || last_textured != 1) {
                /* (its own pictures drawn 1:1: nearest, a smoothed 4-bit page pulls in its neighbours' texels) */
                C3D_TexSetFilter(&g_tex_cache[b->tslot].tex, GPU_NEAREST, GPU_NEAREST);
                C3D_TexBind(0, &g_tex_cache[b->tslot].tex);
                last_tex = b->tslot;
                last_rep = -2;
            }
        } else if (b->textured == 2) {
            if (b->tslot != last_rep || last_textured != 2) {
                C3D_TexBind(0, &g_rep_cache[b->tslot].tex);
                last_rep = b->tslot;
                last_tex = -2;
            }
        }
        if (b->textured != last_textured || b->raw != last_raw) {
            configure_tev(b->textured, b->raw);
            last_raw = b->raw;
        }
        if (b->abe != last_abe || (b->abe && b->abr != last_abr) ||
            ((b->textured == 2) != (last_textured == 2))) {
            configure_blend(b->abe, b->abr, b->textured);
            last_abe = b->abe;
            last_abr = b->abr;
        }
        last_textured = b->textured;
        draw_arrays(GPU_TRIANGLES, (int)b->first_vert, (int)b->vert_count);
    }
    if (g_title_active) draw_title_animals();
}

/* ---- over the pictures, in the screen's own dots */
static void ov_quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, u32 ctop, u32 cbottom) {
    if (g_ov_n + 6 > OV_VERTS) return;
    PsxVertex a = { x0, y0, 0, 1, u0, v0, ctop }, b = { x1, y0, 0, 1, u1, v0, ctop };
    PsxVertex c = { x0, y1, 0, 1, u0, v1, cbottom }, d = { x1, y1, 0, 1, u1, v1, cbottom };
    PsxVertex *q = g_ov + g_ov_n;
    q[0] = a; q[1] = b; q[2] = c; q[3] = b; q[4] = c; q[5] = d;
    g_ov_n += 6;
}
static void ov_draw(int from) {
    if (g_ov_n == from) return;
    GSPGPU_FlushDataCache(g_ov + from, (u32)(g_ov_n - from) * sizeof(PsxVertex));
    use_verts(g_ov);
    C3D_DrawArrays(GPU_TRIANGLES, from, g_ov_n - from);
}

/* ---- the cow and the chicken on the title's meadow (bottom screen)
 * The farm's own 4-bit sprites, read from the player's disc (A_FILE.BIN, the same offsets on the
 * NTSC-U and Portuguese discs): the adult cow's poses 3/57/58/59 (stand, graze; turned right), the
 * hen's 0/31/32/33 (stand, peck). They darken with the title's fades instead of going at once. */
enum {
    TITLE_COW, TITLE_CHICKEN, TITLE_ANIMAL_COUNT,
    TITLE_ANIMAL_FRAMES = 4,
    TITLE_ATLAS_W = 128, TITLE_ATLAS_H = 128,
    TITLE_COW_FRAME_H = 48, TITLE_CHICKEN_ROW = 2 * TITLE_COW_FRAME_H
};
typedef struct { uint32_t block_offset; int8_t x, y; } TitleAnimalFrame;   /* x, y: from the animal's ground point */
typedef struct { uint32_t palette_offset; TitleAnimalFrame frames[TITLE_ANIMAL_FRAMES]; bool flip_x; } TitleAnimal;
typedef struct { uint32_t size_flags; uint16_t vram_x, vram_y, width_words, height; } TitleAnimalBlock;
static const TitleAnimal g_title_animals[TITLE_ANIMAL_COUNT] = {
    [TITLE_COW] = { 0x381F78C, {
        { 0x38208AC, -22, -38 }, { 0x3822010, -22, -38 },
        { 0x38223C0, -22, -38 }, { 0x3822760, -22, -38 },
    }, true },
    [TITLE_CHICKEN] = { 0x380C504, {
        { 0x380C960, -11, -20 }, { 0x380D400, -11, -20 },
        { 0x380D4F4, -11, -22 }, { 0x380D5EC, -11, -23 },
    }, false },
};
static C3D_Tex g_animals_tex;
static struct { int w, h; float u0, v0, u1, v1; } g_animals_sub[TITLE_ANIMAL_COUNT][TITLE_ANIMAL_FRAMES];
static bool g_animals_tried, g_animals_ready;

static bool animal_read(uint32_t lba, uint32_t file_size, uint32_t offset, void *dest, size_t size) {
    if (offset > file_size || size > file_size - offset) return false;
    uint8_t *out = dest, sector[2352];
    while (size) {
        size_t start = offset % 2048, count = 2048 - start;
        if (count > size) count = size;
        if (!cdrom_read_sector_raw(lba + offset / 2048, sector)) return false;
        memcpy(out, sector + 24 + start, count);
        offset += count; out += count; size -= count;
    }
    return true;
}
static bool animal_unpack(const uint8_t *src, size_t size, uint8_t *out, size_t length) {
    size_t written = 0;
    while (size && written < length) {
        unsigned code = *src++;
        size--;
        bool literal = code >= 128;
        size_t count = literal ? 256 - code : code, consumed = literal ? count : 1;
        if (!count || consumed > size || count > length - written) return false;
        if (literal) memcpy(out + written, src, count);
        else memset(out + written, *src, count);
        src += consumed; size -= consumed; written += count;
    }
    return written == length && size == 0;
}
static bool animal_load(uint32_t lba, uint32_t file_size, int animal) {
    const TitleAnimal *a = &g_title_animals[animal];
    TitleAnimalBlock block;
    uint16_t clut[16];
    uint32_t palette[16];
    if (!animal_read(lba, file_size, a->palette_offset, &block, sizeof block) ||
        block.size_flags != 0x06000020u || block.width_words != 16 || block.height != 1 ||
        !animal_read(lba, file_size, a->palette_offset + sizeof block, clut, sizeof clut)) return false;
    for (int i = 0; i < 16; i++) {
        uint16_t c = clut[i];
        palette[i] = c ? ((c & 31) * 255 / 31) << 24 | (((c >> 5) & 31) * 255 / 31) << 16 |
                         (((c >> 10) & 31) * 255 / 31) << 8 | 255u : 0;
    }
    int cell_w = animal == TITLE_COW ? 64 : 32;
    int cell_h = animal == TITLE_COW ? TITLE_COW_FRAME_H : TITLE_ATLAS_H - TITLE_CHICKEN_ROW;
    uint32_t *dst = g_animals_tex.data;
    for (int i = 0; i < TITLE_ANIMAL_FRAMES; i++) {
        uint8_t packed[64 * TITLE_COW_FRAME_H], px[64 * TITLE_COW_FRAME_H / 2];
        uint32_t off = a->frames[i].block_offset;
        if (!animal_read(lba, file_size, off, &block, sizeof block)) return false;
        int w = block.width_words * 4, h = block.height;
        if (w == 0 || w > cell_w || h == 0 || h > cell_h || block.size_flags > sizeof packed ||
            !animal_read(lba, file_size, off + sizeof block, packed, block.size_flags) ||
            !animal_unpack(packed, block.size_flags, px, (size_t)(w * h / 2))) return false;
        int ox = (i % (TITLE_ATLAS_W / cell_w)) * cell_w;
        int oy = (i / (TITLE_ATLAS_W / cell_w)) * cell_h + (animal == TITLE_COW ? 0 : TITLE_CHICKEN_ROW);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                int sx = a->flip_x ? w - 1 - x : x, tx = ox + x, ty = oy + y;
                int index = (px[(y * w + sx) / 2] >> (4 * (sx & 1))) & 15;
                dst[((ty >> 3) * (TITLE_ATLAS_W >> 3) + (tx >> 3)) * 64 + g_morton_lut[ty & 7][tx & 7]] = palette[index];
            }
        g_animals_sub[animal][i].w = w;
        g_animals_sub[animal][i].h = h;
        g_animals_sub[animal][i].u0 = (float)ox / TITLE_ATLAS_W;
        g_animals_sub[animal][i].u1 = (float)(ox + w) / TITLE_ATLAS_W;
        g_animals_sub[animal][i].v0 = 1.0f - (float)oy / TITLE_ATLAS_H;
        g_animals_sub[animal][i].v1 = 1.0f - (float)(oy + h) / TITLE_ATLAS_H;
    }
    return true;
}
static void animals_init(void) {
    uint32_t lba, size;
    g_animals_tried = true;
    if (!iso_find_file("A_FILE.BIN", &lba, &size) ||
        !C3D_TexInit(&g_animals_tex, TITLE_ATLAS_W, TITLE_ATLAS_H, GPU_RGBA8)) return;
    C3D_TexSetFilter(&g_animals_tex, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetWrap(&g_animals_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    memset(g_animals_tex.data, 0, TITLE_ATLAS_W * TITLE_ATLAS_H * 4);
    if (!animal_load(lba, size, TITLE_COW) || !animal_load(lba, size, TITLE_CHICKEN)) {
        LOGW("c3d: the title's animals could not be read from the disc");
        C3D_TexDelete(&g_animals_tex);
        return;
    }
    C3D_TexFlush(&g_animals_tex);
    g_animals_ready = true;
}
/* on the bottom target, after the title's art (render_bottom_title) */
static void draw_title_animals(void) {
    if (!g_animals_tried) animals_init();      /* (at the title: the disc is open by then) */
    if (!g_animals_ready || g_title_dark >= 250) return;
    static const uint8_t eating[] = { 1, 2, 3, 2 };
    uint32_t cow_tick = g_frame_seq % 210, hen_tick = (g_frame_seq + 37) % 145;
    int pose[2] = { cow_tick < 114 ? 0 : eating[(cow_tick - 114) / 8 % 4],
                    hen_tick < 85 ? 0 : eating[(hen_tick - 85) / 5 % 4] };
    static const int at[2][2] = { { 52, 190 }, { 278, 183 } };
    uint32_t k = (uint32_t)(0x80 * (255 - g_title_dark) / 255);        /* (tex * colour * 2: 0x80 is as it is) */
    uint32_t col = 0xFF000000u | k << 16 | k << 8 | k;
    int from = g_ov_n;
    for (int a = 0; a < TITLE_ANIMAL_COUNT; a++) {
        const TitleAnimalFrame *fr = &g_title_animals[a].frames[pose[a]];
        float x = (float)(at[a][0] + fr->x), y = (float)(at[a][1] + fr->y);
        const __typeof__(g_animals_sub[0][0]) *sb = &g_animals_sub[a][pose[a]];
        ov_quad(x, y, x + (float)sb->w, y + (float)sb->h, sb->u0, sb->v0, sb->u1, sb->v1, col, col);
    }
    C3D_TexBind(0, &g_animals_tex);
    configure_tev(1, 0);
    configure_blend(0, 0, 0);
    C3D_AlphaTest(true, GPU_GREATER, 0);
    ov_draw(from);
}

/* the window the game draws its texts in, and its own letters (size points wide and half again as high;
 * a to z and A to Z only) */
#define OV_RGB(r, g, b) (0xFF000000u | (u32)(b) << 16 | (u32)(g) << 8 | (u32)(r))
static void window(float x, float y, float w, float h) {
    const u32 side[3] = { OV_RGB(0xBA, 0x8B, 0x47), OV_RGB(0xFD, 0xEC, 0xD2), OV_RGB(0xBA, 0x8B, 0x47) };
    int from = g_ov_n;
    for (int i = 0; i < 3; i++) ov_quad(x + (float)i, y + (float)i, x + w - (float)i, y + h - (float)i, 0, 0, 0, 0, side[i], side[i]);
    ov_quad(x + 3, y + 3, x + w - 3, y + h - 3, 0, 0, 0, 0, OV_RGB(0xF4, 0xDF, 0xBD), OV_RGB(0xF9, 0xCF, 0x8F));
    configure_tev(0, 0);
    configure_blend(0, 0, 0);
    ov_draw(from);
}
static void letters(const char *s, float x, float y, float size) {
    int from = g_ov_n;
    if (g_pres.label < 0) return;
    for (; *s; s++, x += size) {
        int g = *s >= 'a' ? 0x20 + *s - 'a' : *s - 'A';
        float u = (float)((g & 15) * 8), v = (float)((g >> 4) * 12);
        ov_quad(x, y, x + size, y + size * 1.5f, u / 256, 1 - v / 256, (u + 8) / 256, 1 - (v + 12) / 256, 0xFF808080u, 0xFF808080u);
    }
    C3D_TexBind(0, &g_tex_cache[g_pres.label].tex);
    C3D_AlphaTest(true, GPU_GREATER, 0);
    configure_tev(1, 0);
    configure_blend(0, 0, 1);
    ov_draw(from);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
}

/* no tearing on a late frame. A finished frame is shown at the next VBlank; until then the
 * screen still scans out the one before it. With two buffers that one is the buffer the next frame is
 * copied to: frames start at least a VBlank apart (rt_main), but when one starts late and is done
 * after the VBlank, the next, begun just after it, was copied over the picture being scanned out -- a
 * cut across the top screen whenever the game catches up after a slow frame. So the top screen has a
 * third buffer, and a frame is copied to the one that is neither on the screen nor waiting to be
 * (waiting for the VBlank instead cost up to 5 ms a frame and some fps). libctru's gfx knows two: its
 * two calls that name a buffer (where citro3d copies to, what the GSP shows) are wrapped (Makefile).
 */
static u8 *t3_fb[3];                    /* the top screen's buffers */
static volatile int t3_scan, t3_last, t3_target = -1;   /* on the screen; presented last; being drawn (-1: off) */
static const void *t3_front;            /* what gfx presented last on the top screen, before t3 is on */
u8 *__real_gfxGetFramebuffer(gfxScreen_t scr, gfx3dSide_t side, u16 *w, u16 *h);
u8 *__wrap_gfxGetFramebuffer(gfxScreen_t scr, gfx3dSide_t side, u16 *w, u16 *h) {
    u8 *fb = __real_gfxGetFramebuffer(scr, side, w, h);
    return scr == GFX_TOP && t3_target >= 0 ? t3_fb[t3_target] : fb;
}
bool __real_gspPresentBuffer(unsigned scr, unsigned swap, const void *a, const void *b, u32 stride, u32 mode);
/* Each frame has its turn on the screen. After a late frame the game catches up, and the next one could be
 * done before the VBlank the late one was waiting for: it would take its place, and the late one never be
 * seen (a small jump, two steps at once). It is held instead (t3_held) and presented from the VBlank that
 * shows the one before. At most one is held; the drawing waits for a buffer only if all three are taken.
 * Not while running fast (sync_draw 0): there the newest one is shown. */
static LightLock t3_lock;               /* the GSP event thread presents, the presentation thread picks */
static volatile int t3_held = -1;       /* done, to be presented at the next VBlank (-1: none) */
static unsigned t3_swap[3];             /* gfx's swap flag for the frame in each buffer */
static u32 t3_stride, t3_mode;
static ThreadFunc t3_vb_cb;             /* citro3d's own VBlank callback */
static void t3_show(int i) {            /* (t3_lock held) */
    if (!gspIsPresentPending(GSP_SCREEN_TOP)) t3_scan = t3_last;    /* (else that one is never shown) */
    t3_last = i;
    __real_gspPresentBuffer(GSP_SCREEN_TOP, t3_swap[i], t3_fb[i], t3_fb[i], t3_stride, t3_mode);
}
bool __wrap_gspPresentBuffer(unsigned scr, unsigned swap, const void *a, const void *b, u32 stride, u32 mode) {
    if (scr != GSP_SCREEN_TOP) return __real_gspPresentBuffer(scr, swap, a, b, stride, mode);
    if (t3_target < 0) {
        t3_front = a;
        return __real_gspPresentBuffer(scr, swap, a, b, stride, mode);
    }
    LightLock_Lock(&t3_lock);
    t3_stride = stride;
    t3_mode = mode;
    t3_swap[t3_target] = swap;
    if (g_pres.sync_draw && t3_held < 0 && gspIsPresentPending(GSP_SCREEN_TOP)) t3_held = t3_target;
    else {
        t3_held = -1;
        t3_show(t3_target);
    }
    LightLock_Unlock(&t3_lock);
    return true;
}
/* (the GSP event thread, at each VBlank of the top screen) */
static void t3_vblank(void *arg) {
    if (t3_target >= 0) {
        LightLock_Lock(&t3_lock);
        if (!gspIsPresentPending(GSP_SCREEN_TOP)) {
            t3_scan = t3_last;
            if (t3_held >= 0) { int i = t3_held; t3_held = -1; t3_show(i); }
        }
        LightLock_Unlock(&t3_lock);
    }
    if (t3_vb_cb) t3_vb_cb(arg);
}
void __real_gspSetEventCallback(GSPGPU_Event id, ThreadFunc cb, void *data, bool one);
void __wrap_gspSetEventCallback(GSPGPU_Event id, ThreadFunc cb, void *data, bool one) {
    if (id == GSPGPU_EVENT_VBlank0 && cb && !one) {
        if (!t3_vb_cb) LightLock_Init(&t3_lock);
        t3_vb_cb = cb;
        cb = t3_vblank;
    }
    __real_gspSetEventCallback(id, cb, data, one);
}
static void t3_start(void) {
    if (t3_target >= 0) return;
    u8 *back = __real_gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL);
    if (!t3_front || !back || back == t3_front) return;
    if (!t3_fb[2]) t3_fb[2] = (u8 *)linearAlloc(400 * 240 * 3);     /* kept to the end: it may be on the screen */
    if (!t3_fb[2]) return;                                          /* (two buffers then, as before) */
    memset(t3_fb[2], 0, 400 * 240 * 3);
    GSPGPU_FlushDataCache(t3_fb[2], 400 * 240 * 3);
    t3_fb[0] = (u8 *)t3_front;
    t3_fb[1] = back;
    t3_scan = t3_last = 0;
    t3_held = -1;
    t3_target = 1;
}
/* the buffer for the frame about to be handed to the GPU (the one before is done and presented) */
static void t3_pick(void) {
    if (t3_target < 0) return;
    /* one held besides the one on the screen and the one waiting: the next VBlank frees a buffer */
    for (int n = 0; t3_held >= 0 && n < 100 && !port_closing; n++) svcSleepThread(500000);      /* (50 ms at most) */
    LightLock_Lock(&t3_lock);
    t3_held = -1;                       /* (never still there: no VBlank came) */
    if (!gspIsPresentPending(GSP_SCREEN_TOP)) t3_scan = t3_last;
    int i = 0;
    while (i == t3_scan || i == t3_last) i++;
    t3_target = i;
    LightLock_Unlock(&t3_lock);
}

/* draws the prepared frame; the frame has begun (C3D_FrameBegin) */
static void render_frame(void) {
    const PresFrame *f = &g_pres;
    const int vp_w = f->wide ? 400 : 320, vp_x = (400 - vp_w) / 2;
    u32 t = (u32)svcGetSystemTick();
    t3_start();
    g_ov_n = 0;
    if (f->top_draw) GSPGPU_FlushDataCache(g_pres_top.verts, g_pres_top.nverts * sizeof(PsxVertex));

    if (f->hold_new) draw_scene(g_hold_target, 400, vp_x, vp_w, f->disp_x, f->disp_w);
    if (!f->hold) draw_scene(g_top_target, 400, vp_x, vp_w, f->disp_x, f->disp_w);
    if (f->hold || f->dark) {
        if (f->hold) C3D_RenderTargetClear(g_top_target, C3D_CLEAR_ALL, 0x000000FFu, 0);
        onto(g_top_target, 0, 400, 0, 400, 0, 240);
        C3D_AlphaTest(false, GPU_ALWAYS, 0);
    }
    if (f->hold) {                      /* (a target's column 0 is the screen's last line, its row 0 the last column) */
        int from = g_ov_n;
        if (g_ov_n + 6 <= OV_VERTS) {
            PsxVertex a = { 0, 0, 0, 1, 240 / 256.0f, 400 / 512.0f, 0xFFFFFFFFu }, b = { 400, 0, 0, 1, 240 / 256.0f, 0, 0xFFFFFFFFu };
            PsxVertex c = { 0, 240, 0, 1, 0, 400 / 512.0f, 0xFFFFFFFFu }, d = { 400, 240, 0, 1, 0, 0, 0xFFFFFFFFu };
            PsxVertex *q = g_ov + g_ov_n;
            q[0] = a; q[1] = b; q[2] = c; q[3] = b; q[4] = c; q[5] = d;
            g_ov_n += 6;
        }
        C3D_TexBind(0, &g_hold_tex);
        configure_tev(1, 1);
        configure_blend(0, 0, 0);
        ov_draw(from);
    }
    if (f->dark) {
        int from = g_ov_n, a = f->dark * 10;
        ov_quad(0, 0, 400, 240, 0, 0, 0, 0, (u32)a << 24, (u32)a << 24);
        configure_tev(0, 0);
        configure_blend(0, 0, 2);       /* (by its alpha) */
        ov_draw(from);
        if (f->dark >= 16) {
            const char *s = pause_text;
            float n = (float)strlen(s), x = 200 - n * 8, y = 108;
            window(x - 18, y - 10, n * 16 + 36, 44);
            letters(s, x, y, 16);
        }
    }
    if (f->title_draw && g_bot_target) render_bottom_title();
    if (f->below) {                     /* the game's own menu: the middle 320 of a wide picture's 400 columns */
        const char *s = below_button;
        if (f->wide) draw_scene(g_bot_target, 320, 0, 320, f->disp_x + f->disp_w / 10, f->disp_w - f->disp_w / 5);
        else draw_scene(g_bot_target, 320, 0, 320, f->disp_x, f->disp_w);
        if (s) {
            onto(g_bot_target, 0, 320, 0, 320, 0, 240);
            C3D_AlphaTest(false, GPU_ALWAYS, 0);
            window(216, 4, 98, 30);
            letters(s, 265 - (float)strlen(s) * 6, 10, 12);
        }
    }
    t3_pick();
    C3D_FrameEnd(0);
    shown_frames++;
    tick_present += (u32)svcGetSystemTick() - t;
}

/* testing: the picture on the top screen (24 bits), and the bottom one's while the game's menu is there;
 * after c3d_sync */
const u8 *c3d_top_pixels(void) {
    const u8 *p = t3_target >= 0 ? t3_fb[t3_held >= 0 ? t3_held : t3_last] : (const u8 *)t3_front;
    if (p) GSPGPU_InvalidateDataCache(p, 400 * 240 * 3);
    return p;
}
const u16 *c3d_bottom_pixels(void) {
    if (!g_pres.below && !g_pres.title_draw) return NULL;
    const u8 *p = __real_gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    GSPGPU_InvalidateDataCache(p, 320 * 240 * 2);
    return (const u16 *)(const void *)p;
}

/* ------------------------------------------------------------------ presentation thread */
int c3d_present_core = 3;          /* the New 3DS's fourth core, or its third when that one runs nothing of ours */
static Thread g_rt;
static LightEvent g_rt_work, g_rt_idle;
static volatile bool g_rt_quit;
static bool g_rt_tried;
/* signalled while no replay handed to the presentation thread (c3d_defer) is still to run.
 * Whether the in-between picture is shown (vkr_display) waits for it: on another core than the
 * one that hands it over, the replay may not have run yet where, on the same core, its higher
 * priority had always run it first. */

/* Work to run on the presentation thread after it has drawn the frame it was given (the
 * interpolated frame's replay, gpu.c), or at once on the caller's thread when there is none. */
void c3d_defer(void (*fn)(void)) {
    if (!g_rt_on) {
        fn();
        return;
    }
    LightEvent_Clear(&g_rt_replay);
    g_rt_deferred = fn;
}

/* the second half of the in-between picture (gpu.c interp_vk_replay). g_half_open: 0 none, or
 * somebody's already; 1 to be taken. Who takes it runs it to the end and waits for nobody, so the
 * presentation thread's wait for the worker (split_join) always ends. */
int g_interp_split = 1;             /* the in-between picture is drawn in two halves, on two cores */
static void (*g_split_fn)(void);
static int g_half_open;
static bool g_half_done;                /* the worker has recorded it */
static LightEvent g_split_done;
void c3d_replay_split(void (*fn)(void)) {
    if (!g_rt_on) return;
    if (!g_half.verts) {
        g_half.verts = (PsxVertex *)malloc(MAX_VERTS * sizeof(PsxVertex));
        if (!g_half.verts) return;
        LightEvent_Init(&g_split_done, RESET_ONESHOT);
    }
    g_split_fn = fn;
    g_half_done = false;
    __atomic_store_n(&g_half_open, 1, __ATOMIC_RELEASE);
}
int c3d_replay_split_take(void) {
    int one = 1;
    /* (0 with none offered: c3d_replay_split could not, so the caller does it all) */
    if (!g_half.verts || !g_rt_on) return 1;
    return __atomic_compare_exchange_n(&g_half_open, &one, 0, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}
static void split_help(void) {
    if (!__atomic_load_n(&g_half_open, __ATOMIC_ACQUIRE) || !c3d_replay_split_take()) return;
    int o = g_cur_target;
    g_cur_target = 2;
    g_half.nverts = g_half.nbatches = 0;
    depth_start(&g_half);
    g_half_clear = false;
    g_split_fn();
    g_cur_target = o;
    __atomic_store_n(&g_half_done, true, __ATOMIC_RELEASE);
    LightEvent_Signal(&g_split_done);
}
void c3d_replay_split_join(void) {
    while (!__atomic_load_n(&g_half_done, __ATOMIC_ACQUIRE) && !port_closing) LightEvent_WaitTimeout(&g_split_done, 1000000);
    if (!g_half_done) return;
    CmdSlot *s = &g_slots[2];
    if (g_half_clear) slot_clear(s, g_half.clear_color);
    else if (g_half.nbatches) slot_prepare(s);
    if (!s->verts || !g_half.nbatches) return;
    uint32_t nv = g_half.nverts, i = 0;
    if (s->nverts + nv > MAX_VERTS) nv = (MAX_VERTS - s->nverts) / 3 * 3;
    memcpy(&s->verts[s->nverts], g_half.verts, nv * sizeof(PsxVertex));
    if (g_half.d_any && s->d_any) {     /* its depths go on from the first half's: the layers, and later wins */
        const float k = 1.0f + (float)s->d_seq * D_STEP;
        PsxVertex *v = &s->verts[s->nverts];
        for (uint32_t j = 0; j < nv; j++) {
            if (v[j].z >= 0.0f) continue;
            float t = v[j].z * -(float)D_LAYERS;
            int l = (int)t;
            float q = (t - (float)l) * k;
            l += s->d_layer;
            v[j].z = -((float)(l < D_LAYERS ? l : D_LAYERS - 1) + (q > 0.999f ? 0.999f : q)) / D_LAYERS;
        }
    }
    if (s->nbatches > 0) {      /* the first goes on from the last one of the first half (slot_push_tri) */
        DrawBatch *b = &s->batches[s->nbatches - 1];
        const DrawBatch *h = &g_half.batches[0];
        if (b->textured == h->textured && b->raw == h->raw && b->depth == (h->depth == D_OFF && s->d_any ? D_FLAT : h->depth) && b->ext == h->ext && b->abe == h->abe && (!h->abe || b->abr == h->abr) &&
            b->clip_x0 == h->clip_x0 && b->clip_y0 == h->clip_y0 && b->clip_x1 == h->clip_x1 && b->clip_y1 == h->clip_y1 &&
            (h->textured == 0 ||
             (h->textured == 1 && b->tex_mode == h->tex_mode && b->tp_x == h->tp_x && b->tp_y == h->tp_y &&
              (h->tex_mode >= 2 || (b->clut_x == h->clut_x && b->clut_y == h->clut_y))) ||
             (h->textured == 2 && b->rep_slot == h->rep_slot))) {
            float *bx = s->uvbox[s->nbatches - 1];
            const float *hx = g_half.uvbox[0];
            b->vert_count += h->vert_count;
            if (hx[0] < bx[0]) bx[0] = hx[0];
            if (hx[1] > bx[1]) bx[1] = hx[1];
            if (hx[2] < bx[2]) bx[2] = hx[2];
            if (hx[3] > bx[3]) bx[3] = hx[3];
            i = 1;
        }
    }
    for (; i < g_half.nbatches && s->nbatches < MAX_BATCHES; i++) {
        DrawBatch *b = &s->batches[s->nbatches];
        *b = g_half.batches[i];
        if (b->depth == D_OFF && s->d_any) b->depth = D_FLAT;
        if (b->first_vert + b->vert_count > nv) break;
        b->first_vert += s->nverts;
        memcpy(s->uvbox[s->nbatches++], g_half.uvbox[i], sizeof s->uvbox[0]);
    }
    s->nverts += nv;
}
static void c3d_replay_wait(void) {
    if (!g_rt_on || threadGetCurrent() == g_rt || port_closing) return;
    split_help();
    if (LightEvent_TryWait(&g_rt_replay)) return;
    LightEvent_Wait(&g_rt_replay);
}

/* the replay handed over before is done (it runs once its frame, already given to the
 * presentation thread, is drawn). gpu_interp_prepare waits for it before it writes the next one: only
 * one is kept, so a second one handed over before the first had started took its place, and the frame
 * record lent to the first (gpu.c's lent) never came back -- from there on the PS1 GPU's worker waited
 * 0.1 s at nearly every command it recorded there: the "freeze" seen as a cutscene run fast with START
 * went back to normal speed (console, 2026-12-22: 0.3 fps, gpuw 3.7 s). */
void c3d_replay_finish(void) {
    c3d_replay_wait();
}

static void rt_main(void *arg) {
    (void)arg;
    for (;;) {
        /* waits for the GPU to finish the frame before: from here the caches may change */
        C3D_FrameBegin(0);
        hw_gpu_ms = C3D_GetDrawingTime();
        LightEvent_Signal(&g_rt_idle);
        LightEvent_Wait(&g_rt_work);
        if (g_rt_quit || port_closing) {
            if (!port_closing) C3D_FrameEnd(0);   /* (closing: the chip may be the HOME menu's) */
            break;
        }
        /* If the emulated frame already crossed a display refresh, show it at once instead of
         * waiting for a second VBlank */
        if (g_pres.sync_draw && C3D_FrameCounter(0) == g_present_vblank) C3D_FrameSync();
        g_present_vblank = C3D_FrameCounter(0);
        render_frame();
        if (g_rt_deferred) {   /* the interp replay of the frame just drawn (gpu.c) */
            void (*fn)(void) = g_rt_deferred;
            g_rt_deferred = NULL;
            fn();
            LightEvent_Signal(&g_rt_replay);
        }
    }
}

/* does a thread made on this core run beside the caller? libctru calls core 3 closed to
 * applications, yet consoles run threads there (the dusklight-3ds port's probe). A thread one step
 * below the caller's priority sets a flag while the caller spins without yielding: on the caller's
 * own core it could not run before the caller stops, so the flag proves another core runs it. */
static volatile int g_probe_ran;
static void core_probe_main(void *arg) { (void)arg; g_probe_ran = 1; }
static bool core_runs_beside(int core) {
    s32 own = 0x30;
    if (R_FAILED(svcGetThreadPriority(&own, CUR_THREAD_HANDLE))) own = 0x30;
    g_probe_ran = 0;
    __sync_synchronize();
    Thread t = threadCreate(core_probe_main, NULL, 4096, own + 1 <= 0x3F ? own + 1 : 0x3F, core, false);
    if (!t) return false;
    const u64 deadline = svcGetSystemTick() + SYSCLOCK_ARM11 / 50;     /* 20 ms */
    while (!g_probe_ran && svcGetSystemTick() < deadline) {}
    bool ran = g_probe_ran != 0;
    if (svcWaitSynchronization(threadGetHandle(t), 100000000LL) == 0) threadFree(t);
    else threadDetach(t);
    return ran;
}

/* for a thread that may wait its turn: the New 3DS's fourth core, or the third */
int c3d_free_core(void) {
    static int core;
    bool new_3ds = false;
    if (core) return core;
    APT_CheckNew3DS(&new_3ds);
    return core = new_3ds && core_runs_beside(3) ? 3 : 2;
}

static void rt_start(void) {
    g_rt_tried = true;
    if (c3d_present_core == -1) return;
    if (c3d_present_core == 3) {      /* the New 3DS's fourth core, when it runs our threads */
        bool new_3ds = false;
        APT_CheckNew3DS(&new_3ds);
        if (!new_3ds) return;
        if (c3d_free_core() != 3) {
            LOGW("c3d: core 3 runs no thread of ours: core 2 instead");
            c3d_present_core = 2;
        }
    }
    if (c3d_present_core == 2) {
        bool new_3ds = false;
        APT_CheckNew3DS(&new_3ds);
        if (!new_3ds) return;       /* the Old 3DS has no free core */
    }
    s32 prio = g_main_prio;   /* (the first frame may be shown from the GPU worker) */
    LightEvent_Init(&g_rt_work, RESET_ONESHOT);
    LightEvent_Init(&g_rt_idle, RESET_ONESHOT);
    LightEvent_Init(&g_rt_replay, RESET_STICKY);
    LightEvent_Signal(&g_rt_replay);
    g_rt_quit = false;
    g_rt = threadCreate(rt_main, NULL, 64 * 1024, prio > 0x18 ? prio - 1 : prio, c3d_present_core, false);
    g_rt_on = g_rt != NULL;
    if (g_rt_on) LOGI("c3d: frames shown by a thread on core %d", c3d_present_core);
    else LOGW("c3d: no presentation thread on core %d, frames shown in turn", c3d_present_core);
}

/* waits until the presentation thread is idle (and the GPU done); it stays so */
static void rt_sync(void) {
    if (!g_rt_on || port_closing) return;
    LightEvent_Wait(&g_rt_idle);
    LightEvent_Signal(&g_rt_idle);
}

void c3d_wake_for_close(void) {
    if (!g_rt_on) return;
    LightEvent_Signal(&g_rt_work);
    LightEvent_Signal(&g_rt_idle);
    LightEvent_Signal(&g_rt_replay);
}

static void rt_stop(void) {
    if (!g_rt_on) return;
    if (!port_closing) LightEvent_Wait(&g_rt_idle);
    g_rt_quit = true;
    LightEvent_Signal(&g_rt_work);
    threadJoin(g_rt, U64_MAX);
    threadFree(g_rt);
    g_rt = NULL;
    g_rt_on = false;
}

void c3d_present_frame(int wide, int sync_draw, bool again) {
    if (!g_c3d_inited) return;
    if (!g_rt_tried) rt_start();

    u64 t0 = svcGetSystemTick();
    if (g_rt_on) {
        LightEvent_Wait(&g_rt_idle);
        if (port_closing) return;
        u64 t1 = svcGetSystemTick();
        prepare_frame(wide, sync_draw, again);
        hw_wait += (u32)(t1 - t0);
        LightEvent_Signal(&g_rt_work);
        return;
    }

    /* If the emulated frame already crossed a display refresh, use it instead
     * of waiting for a second VBlank before sending the finished work. */
    u8 flags = sync_draw && C3D_FrameCounter(0) == g_present_vblank ? C3D_FRAME_SYNCDRAW : 0;
    if (!C3D_FrameBegin(flags)) return;
    hw_gpu_ms = C3D_GetDrawingTime();
    hw_wait += (u32)(svcGetSystemTick() - t0);
    g_present_vblank = C3D_FrameCounter(0);
    prepare_frame(wide, sync_draw, again);
    render_frame();
}

/* the presentation thread done with the frame it was given (before the app is suspended, the
 * state reset, or anything else that must not run beside it) */
void c3d_sync(void) {
    if (!g_c3d_inited || port_closing) return;
    if (g_rt_on) rt_sync();
    else if (C3D_FrameBegin(0)) C3D_FrameEnd(0);    /* (the chip done with the last frame) */
}

/* citro3d's C3D_UpdateUniforms runs on every draw (C3D_DrawArrays and C3Di_UpdateContext)
 * and goes through its 96 float-uniform dirty bytes one by one even when nothing changed, which is
 * nearly always here (the projection is set once a frame). This front checks them four at a time
 * and skips the call when nothing is dirty. That skip leaves out nothing the real one would send:
 * the shader's own constants are only marked for sending together with the bool uniforms
 * (C3Di_DirtyUniforms and C3Di_LoadShaderUniforms set both, and only C3D_UpdateUniforms clears
 * them), so a clean bool flag means those are clean too. (Makefile: --wrap=C3D_UpdateUniforms) */
void __real_C3D_UpdateUniforms(GPU_SHADER_TYPE type);
void __wrap_C3D_UpdateUniforms(GPU_SHADER_TYPE type) {
    if (!C3D_BoolUnifsDirty[type]) {
        const uint8_t *d = (const uint8_t *)C3D_FVUnifDirty[type];
        uint32_t any = 0;
        for (int i = 0; i < C3D_FVUNIF_COUNT; i += 16) {
            uint32_t a, b, c, e;
            memcpy(&a, d + i, 4); memcpy(&b, d + i + 4, 4);
            memcpy(&c, d + i + 8, 4); memcpy(&e, d + i + 12, 4);
            any |= a | b | c | e;
        }
        for (int i = 0; i < C3D_IVUNIF_COUNT; i++) any |= C3D_IVUnifDirty[type][i];
        if (!any) return;
    }
    __real_C3D_UpdateUniforms(type);
}
