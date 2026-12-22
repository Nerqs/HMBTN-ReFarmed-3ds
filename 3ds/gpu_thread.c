/* Runs the PS1 GPU (runtime/gpu.c) and the top screen on a second CPU core.
 *
 * The linker's --wrap option redirects the runtime's gpu_* calls here.  GP0/GP1 writes are put
 * into a ring buffer in order and executed by the worker, so the result is the same as when they
 * run at once.  The game only has to wait when it reads the picture back, or when the worker is
 * more than one frame behind.  GPUSTAT is answered from a shadow copy of the display state. */
#include "port.h"
#include "wide.h"


int opt_thread = 1, opt_shots, opt_burst, opt_hash;
int gpu_core = -1;
volatile u32 tick_gpu, tick_present, shown_frames, mid_frames;

const char *volatile gpu_stage = "start";

void     __real_gpu_write_gp0(uint32_t v);
void     __real_gpu_write_gp1(uint32_t v);
void     __real_gpu_dma_write(const uint32_t *src, int words);
uint32_t __real_gpu_read_data(void);
void     __real_gpu_dma_read(uint32_t *dst, int words);
uint32_t __real_gpu_read_status(void);
void     __real_gpu_vblank(void);
void     __real_dma_write(uint32_t off, uint32_t v);

/* ------------------------------------------------------------------ top screen */
static volatile u32 vblanks;
static u32 swap_vblank;
static bool hw;                                       /* the graphics chip draws */
static void on_vblank0(void *arg) { (void)arg; vblanks++; }

static inline u16 rgb5a1(u32 c) { return (u16)((c & 0x1F) << 11 | (c & 0x3E0) << 1 | ((c >> 9) & 0x3E) | 1); }

static void draw_picture(u16 *fb, const GpuDisplay *d, int lines, int top) {
    const uint16_t *vram = gpu_vram();
    if (d->width == 320 && d->height <= 240 && !d->is_24bit && d->vram_x + 320 <= 1024 && d->vram_y + lines <= 512) {
        /* the framebuffer is stored in columns: turn 16x16 blocks, which fit the cache */
        const uint16_t *src = vram + (d->vram_y << 10) + d->vram_x;
        for (int y0 = 0; y0 < lines; y0 += 16) {
            int y1 = y0 + 16 < lines ? y0 + 16 : lines;
            for (int x0 = 0; x0 < 320; x0 += 16)
                for (int y = y0; y < y1; y++) {
                    const uint16_t *p = src + (y << 10) + x0;
                    u16 *o = fb + (x0 + 40) * 240 + 239 - top - y;
                    for (int x = 0; x < 16; x++, o += 240) *o = rgb5a1(*p++);
                }
        }
        return;
    }
    for (int x = 0; x < 320; x++) {                          /* other modes are scaled to 320x240 */
        int sx = x * d->width / 320;
        u16 *o = fb + (x + 40) * 240 + 239 - top;
        for (int y = 0; y < lines; y++) {
            int sy = d->height > 240 ? y * d->height / 240 : y;
            const uint16_t *row = vram + (((d->vram_y + sy) & 511) << 10);
            if (d->is_24bit) {
                const uint8_t *b = (const uint8_t *)row;
                int at = d->vram_x * 2 + sx * 3;
                *o-- = (u16)((b[at & 2047] >> 3) << 11 | (b[(at + 1) & 2047] >> 3) << 6 | (b[(at + 2) & 2047] >> 3) << 1 | 1);
            } else *o-- = rgb5a1(row[(d->vram_x + sx) & 1023]);
        }
    }
}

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
            row[x * 3 + 0] = (uint8_t)(((p >> 1) & 31) << 3);
            row[x * 3 + 1] = (uint8_t)(((p >> 6) & 31) << 3);
            row[x * 3 + 2] = (uint8_t)((p >> 11) << 3);
        }
        fwrite(row, 1, sizeof row, f);
    }
    fclose(f);
}

void gpu_thread_shot(int frame) { bool c24; const u16 *p = gpu_pica_top(&c24); if (p) save_shot(p, frame, c24); p = gpu_pica_low(); if (p) save_shot(p, frame + 500000, false); }

static void present(int frame, int drawn) {
    static GpuDisplay last;
    static int waiting, clear = 2;
    GpuDisplay d;
    gpu_get_display(&d);
    bool flipped = memcmp(&d, &last, sizeof d) != 0;
    bool shot = opt_shots && frame % opt_shots == 0 && (!opt_burst || (unsigned)(frame - opt_burst) < 24);
    /* a picture stays for two VBlanks: at the second one, the next picture (drawn already) with the
     * camera half a step back, where that can be (gpu_pica.c).  When the game is late it stays */
    static int since;
    static bool mid;
    if (d.vram_y != last.vram_y) { since = 1; mid = false; gpu_pica_flip(&d); } else since++;
    if (hw && !flipped && since == 2) {
        u32 t = (u32)svcGetSystemTick();
        mid = gpu_pica_mid(&d);
        if (mid) {
            tick_present += (u32)svcGetSystemTick() - t;
            swap_vblank = vblanks;
            waiting = 0;
            shown_frames++; mid_frames++;
            if (shot) gpu_thread_shot(frame);
            return;
        }
    }
    if (mid && since <= 4) { gpu_pica_frame(&d, false); return; }
    if (drawn) waiting++;
    /* a new picture: the game switched its display buffer, or keeps drawing into the visible one */
    if (!flipped && waiting < 2 && !shot) { if (hw) gpu_pica_frame(&d, false); return; }
    if (d.width != last.width || d.height != last.height || d.enabled != last.enabled) clear = 2;
    last = d;
    waiting = 0;

    /* The previous buffer stays visible until the next VBlank.  Drawing into it earlier shows
     * half-finished pictures. */
    while (!hw && vblanks == swap_vblank) gspWaitForEvent(GSPGPU_EVENT_VBlank0, true);
    if (hw) {
        u32 t = (u32)svcGetSystemTick();
        gpu_pica_frame(&d, true);
        tick_present += (u32)svcGetSystemTick() - t;
        swap_vblank = vblanks;
        shown_frames++;
    }

    u32 t = (u32)svcGetSystemTick();
    u16 w, h;
    u16 *fb = (u16 *)gfxGetFramebuffer(GFX_TOP, GFX_LEFT, &w, &h);
    if (hw) { if (shot) gpu_thread_shot(frame); return; }
    if (clear) { memset(fb, 0, 400 * 240 * 2); clear--; }    /* once per buffer */
    if (d.enabled && d.width > 0 && d.height > 0) {
        int lines = d.height > 240 ? 240 : d.height;
        draw_picture(fb, &d, lines, (240 - lines) / 2);
    }
    GSPGPU_FlushDataCache(fb, 400 * 240 * 2);
    tick_present += (u32)svcGetSystemTick() - t;
    if (shot) save_shot(fb, frame, false);
    swap_vblank = vblanks;
    gfxScreenSwapBuffers(GFX_TOP, false);
    shown_frames++;
}

/* pausing: the picture again, darker; the game's menu on the bottom screen */
static void show_view(uint32_t v) {
    GpuDisplay d;
    if (!hw) return;
    gpu_get_display(&d);
    gpu_pica_view((int)(v & 255), v >> 8 & 1, v >> 9 & 1);
    gpu_pica_frame(&d, true);
}

uint32_t hash_words(const void *p, size_t bytes) {
    const uint32_t *w = p;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < bytes / 4; i++) h = (h ^ w[i]) * 16777619u;
    return h;
}

static void end_frame(int frame, int drawn) {
    if (opt_hash && frame % opt_hash == 0) {
        static FILE *f;
        if (!f) f = fopen(DATA_DIR "hash_vram.csv", "w");
        if (f) { fprintf(f, "%d,%08lX\n", frame, (unsigned long)hash_words(gpu_vram(), 1 << 20)); fflush(f); }
    }
    present(frame, drawn);
}

/* ------------------------------------------------------------------ command ring */
enum { T_GP0 = 1, T_GP1, T_VBLANK, T_FRAME, T_QUIT, T_SCENE, T_VIEW, T_CAMERA, T_STATE };
#define RING 65536u                                   /* words */
#define MASK (RING - 1)
#define MAX_PACKET 1024u
static uint32_t ring[RING];
static Prec ring_prec[RING];                          /* ... and where codes of corners and figures put them exactly */
static u16 ring_code[RING];                           /* what each word's position belongs to (wide_3ds.c) */
static uint32_t r_pos, w_pub;                         /* shared: consumed / published */
static uint32_t w_pos, w_hdr;                         /* producer only */
static bool w_open;
static uint32_t frames_sent, frames_done;
static LightEvent wake, progress;
volatile u32 gpu_loops, gpu_rewoken;      /* (the freeze report) */
volatile u32 gpu_late;                    /* work found by the drawing thread's own 2 ms look, its wake-up lost */
static Thread worker;

static inline uint32_t load(const uint32_t *p) { uint32_t v = *(const volatile uint32_t *)p; __dmb(); return v; }
static inline void store(uint32_t *p, uint32_t v) { __dmb(); *(volatile uint32_t *)p = v; }

static void worker_main(void *arg) {
    (void)arg;
    int drawn = 0;
    uint32_t pos = 0;
    hw = gpu_pica_start();
    LightEvent_Signal(&progress);
    for (;;) {
        gpu_loops++;
        gpu_stage = "idle";
        /* never asleep for good: on the console (20/12) a wake-up was lost about every 5 minutes,
         * the game then stood 100 ms until wait_progress woke it again; now it looks every 2 ms */
        while (pos == load(&w_pub))
            if (LightEvent_WaitTimeout(&wake, 2000000) && pos != load(&w_pub)) gpu_late++;
        gpu_stage = "commands";
        uint32_t hdr = ring[pos & MASK], n = hdr & 0xFFFFFF;
        pos++;
        switch (hdr >> 24) {
        case T_GP0: {
            u32 t = (u32)svcGetSystemTick();
            uint32_t at = pos & MASK, first = n < RING - at ? n : RING - at;
            gp0_codes = ring_code + at; gp0_prec = ring_prec + at;
            __real_gpu_dma_write(ring + at, (int)first);
            gp0_codes = ring_code; gp0_prec = ring_prec;
            if (n > first) __real_gpu_dma_write(ring, (int)(n - first));
            gp0_codes = NULL;
            tick_gpu += (u32)svcGetSystemTick() - t;
            drawn = 1;
            break;
        }
        case T_GP1: __real_gpu_write_gp1(ring[pos & MASK]); break;
        case T_VBLANK: __real_gpu_vblank(); wide_vblank(); break;
        case T_SCENE: wide_scene((int)ring[pos & MASK]); break;
        case T_VIEW: show_view(ring[pos & MASK]); break;
        case T_STATE: if (hw) gpu_pica_state(ring[pos & MASK] != 0); break;
        case T_CAMERA: {
            union { GpuCam c; uint32_t w[sizeof(GpuCam) / 4]; } u;
            for (uint32_t i = 0; i < n; i++) u.w[i] = ring[(pos + i) & MASK];
            gpu_pica_camera(&u.c);
            break;
        }
        case T_FRAME:
            end_frame((int)ring[pos & MASK], drawn);
            drawn = 0;
            store(&frames_done, frames_done + 1);
            break;
        case T_QUIT: gpu_pica_stop(); return;
        }
        pos += n;
        store(&r_pos, pos);
        LightEvent_Signal(&progress);
    }
}

static void publish(void) {
    if (w_open) { ring[w_hdr & MASK] = T_GP0 << 24 | (w_pos - w_hdr - 1); w_open = false; }
    if (w_pub == w_pos) return;
    store(&w_pub, w_pos);
    LightEvent_Signal(&wake);
}

/* The game waits for the drawing thread.  Seen once on the console (20/12, the mine): the thread idle
 * with commands published and the game waiting for ever.  After 100 ms without progress it is woken
 * again; the freeze report counts how often that was needed. */
static void wait_progress(void) {
    static int idle;
    static u32 late_seen;
    if (gpu_late != late_seen) { late_seen = gpu_late; LOGW("drawing thread found its work by itself (%lu)", (unsigned long)late_seen); }
    if (!LightEvent_WaitTimeout(&progress, 1000000)) { idle = 0; return; }
    if (++idle >= 100 && load(&r_pos) != load(&w_pub)) {
        idle = 0;
        gpu_rewoken++;
        LOGW("drawing thread woken again (%lu): read %lu of %lu, %s", (unsigned long)gpu_rewoken, (unsigned long)load(&r_pos), (unsigned long)load(&w_pub), gpu_stage);
        LightEvent_Signal(&wake);
    }
}

static inline void reserve(uint32_t n) {
    while (UNLIKELY(w_pos + n - load(&r_pos) > RING)) {
        if (w_pub != w_pos) publish();
        wait_progress();
    }
}

static inline bool has_prec(u16 code) { return code == W_SOLID || (code >= W_ANCHOR && code < W_TILE); }
static inline void push_gp0(uint32_t v, u16 code, u32 addr) {
    if (w_open && w_pos - w_hdr > MAX_PACKET) publish();
    if (!w_open) { reserve(MAX_PACKET + 2); w_hdr = w_pos++; w_open = true; }
    ring_code[w_pos & MASK] = code;
    if (has_prec(code)) ring_prec[w_pos & MASK] = wide_prec[(addr & 0x1FFFFCu) >> 2];
    ring[w_pos++ & MASK] = v;
}

static void push_cmd(uint32_t type, uint32_t v) {
    publish();
    reserve(2);
    ring[w_pos++ & MASK] = type << 24 | 1;
    ring[w_pos++ & MASK] = v;
    publish();
}

void gpu_thread_camera(const GpuCam *c) {
    if (!worker) { gpu_pica_camera(c); return; }
    uint32_t w[sizeof *c / 4], n = sizeof *c / 4;
    memcpy(w, c, sizeof w);
    publish();
    reserve(n + 1);
    ring[w_pos++ & MASK] = T_CAMERA << 24 | n;
    for (uint32_t i = 0; i < n; i++) ring[w_pos++ & MASK] = w[i];
    publish();
}

void gpu_thread_report(FILE *f) {
    uint32_t r = load(&r_pos);
    fprintf(f, "drawing thread: %s; ring read %lu of %lu (written %lu), frames %lu of %lu, at %08lX\n", gpu_stage, (unsigned long)r, (unsigned long)w_pub, (unsigned long)w_pos,
            (unsigned long)frames_done, (unsigned long)frames_sent, (unsigned long)ring[r & MASK]);
    fprintf(f, "drawing thread woken again %lu times, found its work by itself %lu\n", (unsigned long)gpu_rewoken, (unsigned long)gpu_late);
    fflush(f);
    gpu_pica_report(f);
}

void gpu_thread_sync(void) {
    if (!worker) return;
    publish();
    while (load(&r_pos) != w_pos) wait_progress();
}

void gpu_thread_state(bool loaded) {
    if (!worker) { if (hw) gpu_pica_state(loaded); return; }
    push_cmd(T_STATE, loaded);
    gpu_thread_sync();
}

void gpu_thread_view(int dark, bool hold, bool below) {
    u32 v = (u32)dark | (u32)hold << 8 | (u32)below << 9;
    if (worker) push_cmd(T_VIEW, v); else show_view(v);
}

/* ------------------------------------------------------------------ GPUSTAT shadow */
static uint32_t sh_mode, sh_off = 1, sh_dir, sh_field;
static bool sh_read;                                  /* a VRAM read may be active: ask the real GPU */
static bool in_dma;

static inline void check_read(uint32_t v) { if (v >> 29 == 6) sh_read = true; }   /* GP0(C0h): VRAM -> CPU */

void __wrap_gpu_write_gp0(uint32_t v) {
    u16 code = in_dma && wide_on ? wide_tag(g_gp0_addr, v) : 0;
    if (!worker) { Prec none = { 0 }; gp0_codes = &code; gp0_prec = has_prec(code) ? &wide_prec[(g_gp0_addr & 0x1FFFFCu) >> 2] : &none; __real_gpu_dma_write(&v, 1); gp0_codes = NULL; return; }
    check_read(v);
    push_gp0(v, code, g_gp0_addr);
    if (!in_dma) publish();
}

/* a packet of the display list: gpu_write_gp0 of its n words (255 at most), the first at addr */
void gpu_thread_packet(const uint8_t *ram, uint32_t addr, uint32_t n) {
    if (!worker || !in_dma || addr + n * 4 > 0x200000u) {
        for (uint32_t k = 0; k < n; k++) {
            uint32_t v;
            g_gp0_addr = (addr + k * 4) & 0x1FFFFCu;
            memcpy(&v, ram + g_gp0_addr, 4);
            __wrap_gpu_write_gp0(v);
        }
        return;
    }
    if (w_open && w_pos - w_hdr + n > MAX_PACKET + 1) publish();
    if (!w_open) { reserve(MAX_PACKET + 2); w_hdr = w_pos++; w_open = true; }
    const uint32_t *in = (const uint32_t *)(const void *)(ram + addr);
    const bool tagged = wide_on;
    uint32_t pos = w_pos;
    for (uint32_t k = 0; k < n; k++, addr += 4, pos++) {
        const uint32_t v = in[k], at = pos & MASK;
        const u16 code = tagged ? wide_tag(addr, v) : 0;
        check_read(v);
        ring_code[at] = code;
        if (has_prec(code)) ring_prec[at] = wide_prec[addr >> 2];
        ring[at] = v;
    }
    w_pos = pos;
}

void __wrap_gpu_dma_write(const uint32_t *src, int words) {
    if (!worker) { __real_gpu_dma_write(src, words); return; }
    while (words > 0) {
        publish();
        uint32_t n = words > (int)MAX_PACKET ? MAX_PACKET : (uint32_t)words;
        reserve(n + 1);
        ring[w_pos++ & MASK] = T_GP0 << 24 | n;
        uint32_t at = w_pos & MASK, first = n < RING - at ? n : RING - at;
        memcpy(ring + at, src, first * 4);
        memset(ring_code + at, 0, first * 2);
        memset(ring_code, 0, (n - first) * 2);
        memcpy(ring, src + first, (n - first) * 4);
        w_pos += n;
        src += n;
        words -= (int)n;
    }
    publish();
}

void __wrap_gpu_write_gp1(uint32_t v) {
    if (!worker) { __real_gpu_write_gp1(v); return; }
    switch ((v >> 24) & 0x3F) {
    case 0: sh_mode = sh_dir = sh_field = 0; sh_off = 1; break;
    case 3: sh_off = v & 1; break;
    case 4: sh_dir = v & 3; break;
    case 8: sh_mode = v & 0xFF; if (!(sh_mode & 0x20)) sh_field = 0; break;
    }
    push_cmd(T_GP1, v);
}

uint32_t __wrap_gpu_read_status(void) {
    if (!worker) return __real_gpu_read_status();
    if (sh_read) {
        gpu_thread_sync();
        uint32_t s = __real_gpu_read_status();
        if (!(s & 1u << 27)) sh_read = false;
        return s;
    }
    bool interlaced = sh_mode & 0x20;
    uint32_t s = 1u << 26 | 1u << 28 | sh_dir << 29 | sh_off << 23;
    s |= ((sh_mode >> 6) & 1) << 16 | (sh_mode & 0x3F) << 17;
    if (!interlaced || !sh_field) s |= 1u << 13;
    if (sh_dir == 1 || sh_dir == 2) s |= 1u << 25;
    if (interlaced && sh_field) s |= 1u << 31;
    return s;
}

uint32_t __wrap_gpu_read_data(void) { gpu_thread_sync(); return __real_gpu_read_data(); }
void __wrap_gpu_dma_read(uint32_t *dst, int words) { gpu_thread_sync(); __real_gpu_dma_read(dst, words); }

void __wrap_gpu_vblank(void) {
    wide_frame();
    if (!worker) { __real_gpu_vblank(); wide_vblank(); return; }
    sh_field = sh_mode & 0x20 ? sh_field ^ 1 : 0;
    push_cmd(T_VBLANK, 0);
}

void __wrap_dma_write(uint32_t off, uint32_t v) {
    if (off >> 4 != 2) { __real_dma_write(off, v); return; }
    u32 t = (u32)svcGetSystemTick();
    static int scene = -1;
    int now = platform_3d_scene();
    if (wide_on && now != scene) { scene = now; if (worker) push_cmd(T_SCENE, (u32)now); else wide_scene(now); }
    in_dma = true;
    __real_dma_write(off, v);
    in_dma = false;
    if (worker) publish();
    else tick_gpu += (u32)svcGetSystemTick() - t;
}

void gpu_thread_frame(int frame) {
    if (!worker) { end_frame(frame, 1); return; }
    push_cmd(T_FRAME, (uint32_t)frame);
    frames_sent++;
    while (frames_sent - load(&frames_done) > 1) wait_progress();
}

void gpu_thread_start(void) {
    gspSetEventCallback(GSPGPU_EVENT_VBlank0, on_vblank0, NULL, false);
    swap_vblank = vblanks - 1;
    if (!opt_thread) { hw = gpu_pica_start(); return; }
    LightEvent_Init(&wake, RESET_ONESHOT);
    LightEvent_Init(&progress, RESET_ONESHOT);
    worker = threadCreate(worker_main, NULL, 128 * 1024, 0x2F, 2, false);    /* core 2: New 3DS only */
    if (worker) { gpu_core = 2; LightEvent_Wait(&progress); }
    else { LOGW("no second CPU core available: drawing on the main one"); hw = gpu_pica_start(); }
}

void gpu_thread_stop(void) {
    if (worker) {
        push_cmd(T_QUIT, 0);
        threadJoin(worker, U64_MAX);
        threadFree(worker);
        worker = NULL;
    } else gpu_pica_stop();
    gspSetEventCallback(GSPGPU_EVENT_VBlank0, NULL, NULL, false);
}
