/* The wide picture (400x240, 5:3).  The game's projection is squeezed (gte_set_widescreen), so more
 * of the world fits into its 320 columns; the chip draws them 400 wide.  What is flat must keep its
 * shape: ReFarmed's hooks say what a sprite belongs to, and every word of the display list that
 * holds a position carries that along (a code per word) to the thread that draws.
 *
 *   world polygons, fades      x * 5/4
 *   a figure in the world      x + (anchor / 4): its own size, where its point is in the wide view
 *   windows, text, menus       x + 40: the middle;  the clock: x + 80, the right edge
 *   a menu's background tile   x + 40, and again at the sides */
#include <stdlib.h>
#include "port.h"
#include "wide.h"
#include "gte.h"

enum { NONE, HUD, HUD_R, PICTURE, SOLID = W_SOLID, ANCHOR = W_ANCHOR, TILE = W_TILE };       /* codes: ANCHOR + 1024 + x, TILE + period */
bool wide_on;

/* ------------------------------------------------------------------ the game's thread: tags */
int g_sprite_tags, g_sprite_on, g_sprite_depth, g_hud_call, g_held_call, g_item_call, g_menu_tile;
int g_above_call, g_shadow_call, g_shadow_x, g_shadow_y;
float g_sprite_ws = 1.0f;
typedef struct { u16 code, check; } Tag;
Prec *wide_prec;
static Tag *tags;                                       /* one per word of the game's memory */
static struct { s16 x, y, cx, cy; u32 gen; float z; } anchors[1024];
static GpuCam cam;
static u32 gen = 2, player_gen;
static int player_cx, player_cy, code_now, cy_now;
static float z_now;

static inline u16 check_of(u32 v) { return (u16)(v ^ v >> 16 ^ 0x5A5A); }
static inline u32 slot_of(int x, int y) { return ((u32)(x * 73856093) ^ (u32)(y * 19349663)) & 1023u; }
static int anchor_code(int cx) { return ANCHOR + 1024 + (cx < -1024 ? -1024 : cx > 1023 ? 1023 : cx); }
static void anchor_set(int x, int y, int cx, int cy, float z) {
    u32 i = slot_of(x, y);
    anchors[i].x = (s16)x; anchors[i].y = (s16)y; anchors[i].cx = (s16)cx; anchors[i].cy = (s16)cy; anchors[i].gen = gen; anchors[i].z = z;
}
void gpu_sprite_anchor(int x, int y, float dx, float dy, float s, float z, int player) {
    (void)s;
    if ((player == 1 || player == 2) && player_gen != gen) {
        player_cx = x; player_cy = y; player_gen = gen;
        if (g_interp) {                                 /* (gpu_set_camera has just been called) */
            cam.px = (float)x + dx; cam.py = (float)y + dy; cam.pcx = x; cam.pcy = y;
            gpu_thread_camera(&cam);
        }
    }
    anchor_set(x, y, x, y, z);
}
void gpu_set_camera(const int16_t r[9], int32_t tx, int32_t ty, int32_t tz, uint32_t h, int32_t ofx, int32_t ofy) {
    for (int k = 0; k < 9; k++) cam.r[k] = (float)r[k] / 4096.0f;
    cam.t[0] = (float)tx; cam.t[1] = (float)ty; cam.t[2] = (float)tz;
    cam.h = (float)h; cam.ofx = (float)ofx / 65536.0f; cam.ofy = (float)ofy / 65536.0f;
}
void gpu_sprite_begin(int x, int y) {
    for (int d = 0; d <= (g_above_call ? 64 : 0); d++) {
        u32 i = slot_of(x, y + d);
        if (anchors[i].gen + 1 >= gen && anchors[i].x == x && anchors[i].y == y + d) { g_sprite_on = 1; code_now = anchor_code(anchors[i].cx); z_now = anchors[i].z; cy_now = anchors[i].cy; return; }
    }
    g_sprite_on = 0;
}
void gpu_held_begin(int on) { g_sprite_on = on && player_gen + 1 >= gen; code_now = anchor_code(player_cx); z_now = 0; cy_now = player_cy; }
void gpu_menu_begin(int period) { g_sprite_on = 1; code_now = period > 0 ? TILE + period : PICTURE; }
void gpu_hud_begin(int on) { g_sprite_on = on != 0; code_now = on == 2 ? HUD_R : HUD; }
void gpu_sprite_alias(int ax, int ay, int bx, int by) {
    u32 i = slot_of(ax, ay);
    if ((ax != bx || ay != by) && anchors[i].gen + 1 >= gen && anchors[i].x == ax && anchors[i].y == ay) anchor_set(bx, by, anchors[i].cx, anchors[i].cy, anchors[i].z);
}
void gpu_sprite_tag(uint32_t addr, uint32_t value) {
    if (!tags) return;
    Tag *t = &tags[(addr & 0x1FFFFCu) >> 2];
    t->code = (u16)(g_sprite_on ? code_now : NONE);
    t->check = check_of(value);
    if (g_pgxp && t->code >= ANCHOR && t->code < TILE) wide_prec[(addr & 0x1FFFFCu) >> 2] = (Prec){ 0, (s16)cy_now, z_now };
}
/* a corner the GTE projected, stored in the display list */
void gpu_pgxp_store(uint32_t addr, uint32_t value, int ok, float x, float y, float w) {
    u32 i = (addr & 0x1FFFFCu) >> 2;
    if (!tags) return;
    ok = ok && w > 0;
    tags[i].code = ok ? SOLID : NONE;
    tags[i].check = check_of(value);
    if (ok) wide_prec[i] = (Prec){ (s16)((x - (float)(s16)value) * 256.0f), (s16)((y - (float)(s16)(value >> 16)) * 256.0f), w };
}
u16 wide_tag(u32 addr, u32 value) {
    if (!tags || addr == 0xFFFFFFFFu) return 0;
    const Tag *t = &tags[(addr & 0x1FFFFCu) >> 2];
    return t->code && t->check == check_of(value) ? t->code : 0;
}

/* a 3D scene: 32 or more points projected since the last frame, or in one of the 10 before */
static u32 proj_mark;
static int hold_3d, picture;
int platform_3d_scene(void) { return (gte_projections() - proj_mark >= 32 || hold_3d > 0) && !picture; }
void platform_picture_drawn(void) { picture = 4; }
void wide_frame(void) {
    u32 n = gte_projections();
    gen++;
    if (n - proj_mark >= 32) hold_3d = 10;
    else if (hold_3d > 0) hold_3d--;
    if (picture) picture--;
    proj_mark = n;
}
void wide_start(void) {
    if (!wide_on) return;
    tags = calloc(512 * 1024, sizeof *tags);
    wide_prec = calloc(512 * 1024, sizeof *wide_prec);
    if (!tags || !wide_prec) { free(tags); tags = NULL; wide_on = false; return; }
    g_sprite_tags = 1;
    g_sprite_ws = 0.8f;
    g_cfg.ws_w = 5;
    g_cfg.ws_h = 3;
    g_scene_3d = platform_3d_scene;
    gte_set_widescreen(4, 5);
}

/* ------------------------------------------------------------------ the drawing thread */
static bool scene, hud_after;
static u32 drawn_gen = 1, menu_gen[2];
bool buf_wide[2];                                       /* how each of the two pictures was last drawn */
void wide_scene(int on) { scene = on; }
void wide_vblank(void) { drawn_gen++; hud_after = false; }
u32 wide_gen(void) { return drawn_gen; }
bool wide_menu(int buf) { return menu_gen[buf] == drawn_gen || !scene; }

/* where a primitive at native columns x0..x1 goes; returns the number of copies */
int wide_map(u16 code, int x0, int x1, int buf, int offs, WideMap *m) {
    if (code == PICTURE || code >= TILE) { menu_gen[buf] = drawn_gen; hud_after = true; }
    bool menu = menu_gen[buf] == drawn_gen, w = scene || menu;
    buf_wide[buf] = w;
    m[0] = (WideMap){ 1, 40, 0, 400 };
    if (!w) return 1;
    if (code >= TILE) {
        int p = code - TILE, n = 1;
        m[0].c0 = 40; m[0].c1 = 360;
        for (int k = 1; (k - 1) * p < 40; k++) {
            if (x1 > 0 && x0 < p && n < MAX_COPIES)
                m[n++] = (WideMap){ 1, (float)(40 - k * p), (s16)(40 - k * p < 0 ? 0 : 40 - k * p), (s16)(40 - (k - 1) * p) };
            if (x1 > 320 - p && x0 < 320 && n < MAX_COPIES)
                m[n++] = (WideMap){ 1, (float)(40 + k * p), (s16)(360 + (k - 1) * p), (s16)(360 + k * p > 400 ? 400 : 360 + k * p) };
        }
        return n;
    }
    if (code == HUD || code == HUD_R || code == PICTURE) { hud_after = true; if (code == HUD_R) m[0].add = 80; return 1; }
    if (code >= ANCHOR) { m[0].add = (float)((code - ANCHOR - 1024 + 2) >> 2); return 1; }   /* (whole dots: half ones show the texture's neighbours) */
    if (hud_after && code != SOLID && !(x0 <= 0 && x1 >= 320)) return 1;
    m[0].mul = 1.25f;
    m[0].add = 0;
    return 1;
}
