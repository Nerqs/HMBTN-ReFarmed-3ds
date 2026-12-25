/* Between the port and the PS1 GPU: the frame's end, the wide picture, pausing, save states, tests.
 *
 *   gpu_queue.c     the GPU (runtime/gpu.c) on a second CPU core, a frame behind the game
 *   c3d_renderer.c  its picture, drawn by the graphics chip, from a thread of its own
 *
 * The wide picture (400x240, 5:3) is ReFarmed's widescreen: the game's projection is squeezed
 * (gte_set_widescreen), so more of the world fits into its 320 columns; the chip draws them 400 wide, and
 * gpu.c keeps the shape of what is flat (gpu_sprite_anchor and the other hooks). */
#include "port.h"
#include "gpu_queue.h"
#include "c3d_renderer.h"
#include "gte.h"

int opt_thread = 1, opt_shots, opt_burst, opt_hash;
int gpu_core = -1;
volatile u32 tick_gpu, tick_present, shown_frames, mid_frames, mid_draws;
const char *volatile gpu_stage = "start";
static bool hw;                                       /* the graphics chip is ours */
static int last_wide;                                 /* how the picture shown last was drawn */

/* ------------------------------------------------------------------ a 3D scene? */
static u32 proj_mark, picture_frame;
static int hold_3d;
void platform_picture_drawn(void) { picture_frame = (u32)frame_count() + 1; }
static bool picture_shown(void) { return picture_frame && (u32)frame_count() + 1 - picture_frame < 4; }

/* 32 or more points projected since the last frame, or in one of the 10 before */
int platform_3d_scene_now(void) { return (gte_projections() - proj_mark >= 32 || hold_3d > 0) && !picture_shown(); }
/* gpu.c asks as it draws: on the worker, as it was when the commands were queued */
int platform_3d_scene(void) { return gpuw_in_worker() ? g_gpuw_scene : platform_3d_scene_now(); }

/* The width of a frame's picture in two parts: the game's (what it projected, on its core at the frame's
 * end) and the GPU's (what it displays, on the thread that shows the frame). */
static void display_hold(int *pic, int *hold) {
    /* wide only after a second frame of 3D close to the first: the loading screen's last frame already
     * projects the next place while it still shows the cow and "Now Loading" */
    static int since3d = 99, wide_hold;               /* (the game draws every other frame) */
    u32 n = gte_projections();
    if (n - proj_mark >= 32) {
        hold_3d = 10;
        if (since3d <= 3) wide_hold = 10;
        since3d = 0;
    } else {
        if (since3d < 99) since3d++;
        if (hold_3d > 0) hold_3d--;
        if (wide_hold > 0) wide_hold--;
    }
    proj_mark = n;
    *pic = picture_shown();
    *hold = wide_hold;
}
/* The horse and the dog race (GF_MG1, GF_MG4) are flat pictures made for 320 columns, without 3D: not
 * stretched over the 400 as the world before them, but with 40 more columns at each side (racewide), or as they are */
bool flat_race(void) { const uint8_t scene = g_ram[0x5E39C]; return scene == 3 || scene == 11; }

static int display_wide(int pic, int hold) {
    static int was;                                   /* 1 the world, 2 a menu */
    GpuDisplay d;
    gpu_get_display(&d);
    if (pic == 2) {                                   /* a race; a menu over it is wide like any other */
        if (!d.is_24bit && !gpu_display_menu()) { was = 0; return 2; }
        pic = 0;
    }
    if (d.is_24bit || pic) was = 0;
    else if (gpu_display_menu()) was = 2;
    else if (hold > 0) was = 1;
    else if (was != 1) was = 0;
    return was != 0;                                  /* (2: c3d_present_frame) */
}

/* ------------------------------------------------------------------ the frame's end */
/* testing: the 400x240 picture as a BMP */
static void save_shot(const void *pixels, int frame, bool c24) {
    const u16 *fb = pixels;
    const u8 *fb24 = pixels;
    static uint8_t row[400 * 3];
    char path[80];
    snprintf(path, sizeof path, DATA_DIR "shot_%06d.bmp", frame);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    uint8_t hdr[54] = { 'B', 'M' };
    uint32_t v[] = { 54 + 400 * 240 * 3, 0, 54, 40, 400, 240, 1 | 24 << 16 };
    memcpy(hdr + 2, v, sizeof v);
    fwrite(hdr, 1, 54, f);
    for (int y = 239; y >= 0; y--) {
        for (int x = 0; x < 400; x++) {
            if (c24) { memcpy(row + x * 3, fb24 + (x * 240 + 239 - y) * 3, 3); continue; }
            u16 p = fb[x * 240 + 239 - y];
            row[x * 3 + 0] = (uint8_t)((p & 31) << 3);
            row[x * 3 + 1] = (uint8_t)(((p >> 5) & 63) << 2);
            row[x * 3 + 2] = (uint8_t)((p >> 11) << 3);
        }
        fwrite(row, 1, sizeof row, f);
    }
    fclose(f);
}

void gpu_thread_shot(int frame) {                      /* (with the worker idle, or on it) */
    c3d_sync();
    const void *p = c3d_top_pixels();
    if (p) save_shot(p, frame, true);
    p = c3d_bottom_pixels();
    if (p) save_shot(p, frame + 500000, false);
}

uint32_t hash_words(const void *p, size_t bytes) {
    const uint32_t *w = p;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < bytes / 4; i++) h = (h ^ w[i]) * 16777619u;
    return h;
}

static bool shot_due(int frame) { return opt_shots && frame % opt_shots == 0 && (!opt_burst || (unsigned)(frame - opt_burst) < 24); }

/* a frame, in its turn among the commands: m = what gpu_thread_frame saw */
void gpu_frame_present(const uint32_t *m) {
    const int frame = (int)m[4];
    const bool skip = m[2], hurried = m[3];
    if (opt_hash && frame % opt_hash == 0) {
        static FILE *f;
        if (!f) f = fopen(DATA_DIR "hash_vram.csv", "w");
        if (f) { fprintf(f, "%d,%08lX\n", frame, (unsigned long)hash_words(gpu_vram(), 1 << 20)); fflush(f); }
    }
    last_wide = display_wide((int)m[0], (int)m[1]);
    if (hurried) gpu_interp_late();                    /* (nothing in between is owed after it) */
    if (skip || !hw) return;
    if (g_interp && !hurried) {                       /* in-between pictures: this one, and the next one's redraw */
        int w = 0, h = 0;
        gpu_render_interp(NULL, &w, &h);
        gpu_interp_prepare();
    }
    gpu_stage = "showing the picture";
    c3d_present_frame(last_wide, !hurried, false);
    if (shot_due(frame)) gpu_thread_shot(frame);
}

void gpu_thread_frame(int frame) {
    static u32 hurried_n;
    int pic, hold;
    display_hold(&pic, &hold);
    /* the pictures before and after the race have nothing at the sides but what lies beside them in VRAM: black there */
    if (!pic && flat_race()) pic = g_race_wide && g_race_ground > 0 ? 2 : 1;
    if (g_race_ground > 0) g_race_ground--;
    /* run at full speed (loading, a scene skipped): one picture in 8 is enough */
    const bool skip = snd_hurried && (++hurried_n & 7) && !shot_due(frame);
    const uint32_t m[5] = { (uint32_t)pic, (uint32_t)hold, skip, snd_hurried, (uint32_t)frame };
    if (!gpuw_on()) { gpu_frame_present(m); return; }
    gpuw_publish();
    gpuw_frames_wait();                               /* the worker is a frame behind at most */
    gpuw_frame(m, 5);
}

/* better3d and interp may be switched as the game runs */
void gpu_thread_options(void) {
    static bool made;
    static int last = -1;
    const int want = g_cfg.better3d ? 1 | (g_cfg.interp ? 2 : 0) : 0;
    if (want == last) return;
    gpu_thread_sync();                                /* (the worker reads them) */
    if (want & 2 && !made) {
        g_pgxp = 1;
        gpu_interp_enable();                          /* (its records, only once asked for) */
        made = g_interp;
        if (!made) LOGW("no memory for the in-between pictures");
    }
    g_pgxp = want & 1;
    g_pgxp_persp = g_pgxp;
    g_interp = made && want & 2;
    gte_set_precise_cull(g_pgxp);
    last = want;
}

/* ------------------------------------------------------------------ pausing, save states */
void gpu_thread_sync(void) {
    gpuw_drain();
    c3d_sync();
}

/* the picture once more, darker; or it stays, and the game's own menu goes to the bottom screen */
void gpu_thread_view(int dark, bool hold, bool below) {
    if (!hw) return;
    gpuw_drain();
    c3d_view(dark, hold, below);
    c3d_present_frame(last_wide, 1, true);
}

void gpu_thread_state(bool loaded) {
    gpu_thread_sync();
    if (!loaded) return;
    gpuw_stream_reset();
    c3d_reset_state();
}

/* ------------------------------------------------------------------ start, stop */
void gpu_thread_report(FILE *f) {
    if (gpuw_on()) gpuw_report(f);
    fprintf(f, "pictures shown %lu, in between %lu\n", (unsigned long)shown_frames, (unsigned long)mid_frames);
    fflush(f);
}

void gpu_thread_summary(void) { gpuw_summary(); }

void gpu_thread_start(void) {
    hw = c3d_gpu_init();
    if (!hw) LOGE("the graphics chip could not be set up");
    gpuw_apply();
}

void gpu_thread_stop(void) {
    if (port_closing) c3d_wake_for_close();
    gpuw_stop();
    c3d_gpu_shutdown();
    hw = false;
}
