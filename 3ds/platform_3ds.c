/* Nintendo 3DS frontend: the counterpart of runtime/platform_sdl.c.
 *
 * Top screen:    the game, 400x240, or 320x240 centred (gpu_thread.c, c3d_renderer.c).
 * Bottom screen: the clock, the rucksack, the map and the other pages; pausing (ui.c).
 *
 * Every second a line is added to sdmc:/3ds/hmbtn/perf.csv.  The time spent in the sound and disc
 * code is measured with the linker's --wrap option (see 3ds/Makefile). */
#include <ctype.h>
#include "port.h"
#include "disc_patch.h"
#include "ui.h"
#include "c3d_renderer.h"

u32 __stacksize__ = 4 * 1024 * 1024;      /* the recompiled code nests as deeply as the game does */

uint16_t g_pad_buttons[2];
bool g_pad_connected[2];

static int ready;
static const char *volatile main_stage = "start";
static FILE *perf;
extern uint32_t g_interp_no[6];                       /* gpu.c: in-between pictures not made, and why (in all) */
extern volatile u64 c3d_vblank_tick;                  /* c3d_renderer.c */
extern volatile u32 c3d_repeats;
extern int g_interp_after;                            /* gpu.c */

/* vpace (vpace=0: off): the game made 59.29 pictures a second and the screen shows 59.83, so every 1.85 s one stayed twice as
 * long, a small hitch even with nothing late.  The game keeps the screen's pace instead (0.9 % faster, the sound with it), and
 * its frames start just after a VBlank.  The screen's clock is the processor's: a refresh is this many ticks exactly. */
#define SCREEN_PERIOD 4481136ull
static int opt_vpace = 1;
static volatile bool paced;
bool platform_paced(void) { return paced; }
float platform_pace(void) { return paced ? (float)(SYSCLOCK_ARM11 / 59.2898 / (double)SCREEN_PERIOD) : 1.0f; }
static bool new_3ds;
static aptHookCookie apt_cookie;

/* ------------------------------------------------------------------ time accounting */
static u64 t_spu, t_cd, t_wait, t_work, t_work_max;
static u64 work_start, next_frame, sec_start;
static int sec_frames;

static double ms(u64 ticks) { return (double)ticks * 1000.0 / SYSCLOCK_ARM11; }

/* the scheduler bringing the sound up to date (with the sound thread: queueing it) */
void __real_spu_catch_up(void);
void __wrap_spu_catch_up(void) {
    u64 t = svcGetSystemTick();
    __real_spu_catch_up();
    t_spu += svcGetSystemTick() - t;
}

void __real_cdrom_read_event(void);
void __wrap_cdrom_read_event(void) {
    u64 t = svcGetSystemTick();
    __real_cdrom_read_event();
    t_cd += svcGetSystemTick() - t;
}

/* The data cache written back before the chip reads memory.  With ownflush=1 it is asked of the kernel
 * itself: GSP's GSPGPU_FlushDataCache is a request to another process, which then makes this same call.
 * Off until the sound that broke on the whole console (2DS, 2026-12-23) is understood: up to 8.16 only
 * GSP's was used. */
static int opt_ownflush;
Result __real_GSPGPU_FlushDataCache(const void *adr, u32 size);
Result __wrap_GSPGPU_FlushDataCache(const void *adr, u32 size) {
    if (!opt_ownflush) return __real_GSPGPU_FlushDataCache(adr, size);
    Result r = svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)adr, size);
    return R_SUCCEEDED(r) ? r : __real_GSPGPU_FlushDataCache(adr, size);
}

#ifdef GPU_PROFILE      /* make EXTRA=-DGPU_PROFILE: where the time goes, in prof.csv */
extern uint32_t prof_px[4], prof_tri, prof_fill, prof_copy, prof_upload, prof_blend;
static u32 prof_gte, prof_gte_n, prof_io;
void __real_gte_command(uint32_t op);
void __wrap_gte_command(uint32_t op) {
    u32 t = (u32)svcGetSystemTick();
    __real_gte_command(op);
    prof_gte += (u32)svcGetSystemTick() - t;
    prof_gte_n++;
}
uint32_t __real_mem_read32_slow(uint32_t a);
uint32_t __wrap_mem_read32_slow(uint32_t a) { prof_io++; return __real_mem_read32_slow(a); }
static void profile(int frame, double n) {
    static FILE *f;
    if (!f && (f = fopen(DATA_DIR "prof.csv", "w")))
        fprintf(f, "frame,raw_px,flat_px,gouraud_px,other_px,triangles,gte_ms,gte_calls,slow_reads,fill_px,copy_px,upload_px,blend_px,tmode\n");
    if (!f) return;
    fprintf(f, "%d,%.0f,%.0f,%.0f,%.0f,%.0f,%.2f,%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%lu\n", frame, prof_px[0] / n, prof_px[1] / n, prof_px[2] / n,
            prof_px[3] / n, prof_tri / n, ms(prof_gte) / n, prof_gte_n / n, prof_io / n,
            prof_fill / n, prof_copy / n, prof_upload / n, prof_blend / n, (unsigned long)(gpu_read_status() >> 7 & 3));
    fflush(f);
    memset(prof_px, 0, sizeof prof_px);
    prof_tri = prof_gte = prof_gte_n = prof_io = prof_fill = prof_copy = prof_upload = prof_blend = 0;
}
#endif

/* ------------------------------------------------------------------ input */
static const struct { const char *name; uint16_t pad; u32 key; } buttons[14] = {
    /* by position: B is the bottom button like Cross, A the right one like Circle, ... */
    { "up", PAD_UP, KEY_UP }, { "down", PAD_DOWN, KEY_DOWN },        /* D-pad or Circle Pad */
    { "left", PAD_LEFT, KEY_LEFT }, { "right", PAD_RIGHT, KEY_RIGHT },
    { "cross", PAD_CROSS, KEY_B }, { "circle", PAD_CIRCLE, KEY_A },
    { "square", PAD_SQUARE, KEY_Y }, { "triangle", PAD_TRIANGLE, KEY_X },
    { "l1", PAD_L1, KEY_L }, { "r1", PAD_R1, KEY_R }, { "l2", PAD_L2, KEY_ZL }, { "r2", PAD_R2, KEY_ZR },
    { "start", PAD_START, KEY_START }, { "select", PAD_SELECT, KEY_SELECT },
};

/* testing, set in hmbtn.ini:
 *   input = frame:button[:duration],...    scripted buttons
 *   auto = N                               from frame N: press Cross/Start and walk around
 *   shots = N, hash = N                    every N frames: save a BMP / log VRAM and RAM checksums
 *   gputhread = 0                          draw on the main core */
static struct { int start, len; uint16_t pad; } script[256];
static int nscript, autoplay;

static void parse_script(const char *s) {
    while (*s && nscript < 256) {
        char name[16] = "";
        int frame, len = 4, n = 0;
        if (sscanf(s, "%d:%15[a-z0-9]%n", &frame, name, &n) < 2) break;
        s += n;
        if (*s == ':') { len = atoi(++s); while (isdigit((unsigned char)*s)) s++; }
        for (int i = 0; i < 14; i++)
            if (!strcmp(name, buttons[i].name)) {
                script[nscript].start = frame;
                script[nscript].len = len;
                script[nscript++].pad = buttons[i].pad;
            }
        if (*s == ',') s++;
    }
}

static int close_at;                       /* testing, quit = frame: as if closed from the HOME menu */
static int defaults_done;                  /* the DEFAULTS hmbtn.ini has had */
bool port_defaults_new;

bool platform_set_binding(const char *key, const char *val) {
    if (!strcmp(key, "defaults")) { defaults_done = atoi(val); return true; }
    if (!strcmp(key, "quit")) { close_at = atoi(val); return true; }
    if (!strcmp(key, "statetest")) { sscanf(val, "%d:%d", &g_cfg.state_test_at, &g_cfg.state_test_frames); opt_soundfill = 0; return true; }   /* save, run, load, compare (the sound exact) */
    if (!strcmp(key, "loadstate")) { g_cfg.load_state = atoi(val); return true; }
    if (!strcmp(key, "input")) { parse_script(val); return true; }
    if (!strcmp(key, "auto")) { autoplay = atoi(val); return true; }
    if (!strcmp(key, "shots")) { opt_shots = atoi(val); return true; }
    if (!strcmp(key, "burst")) { opt_burst = atoi(val); return true; }       /* shots only in the 24 frames from here */
    if (!strcmp(key, "hash")) { opt_hash = atoi(val); return true; }
    if (!strcmp(key, "pica") || !strcmp(key, "wide")) return true;      /* (always, now) */
    if (!strcmp(key, "sndthread")) { opt_sndthread = atoi(val); return true; }
    if (!strcmp(key, "soundfill")) { opt_soundfill = atoi(val); return true; }      /* 0: exact sound, for tests */
    if (!strcmp(key, "core3")) { if (atoi(val)) c3d_present_core = 3; return true; }     /* the fourth core used (c3d_renderer.c) */
    if (!strcmp(key, "showcore")) { int c = atoi(val); if (c == 0 || c == 2 || c == 3) c3d_present_core = c; return true; }     /* where the pictures are shown from; 0: the game's own core, before it */
    if (!strcmp(key, "fine")) { c3d_fine = atoi(val); return true; }
    if (!strcmp(key, "steady")) { c3d_steady = atoi(val); return true; }
    if (!strcmp(key, "sndcore")) { int c = atoi(val); if (c >= 1 && c <= 3) opt_sndcore = c; return true; }     /* the sound's core (snd_thread.c) */
    if (!strcmp(key, "racewide")) { g_race_wide = atoi(val); return true; }
    if (!strcmp(key, "vpace")) { opt_vpace = atoi(val); return true; }
    if (!strcmp(key, "latemid")) { g_interp_after = atoi(val); return true; }    /* gpu.c */
    if (!strcmp(key, "ownflush")) { opt_ownflush = atoi(val); return true; }
    if (!strcmp(key, "gputhread")) { opt_thread = atoi(val); return true; }
    return ui_script(key, val);
}

static uint16_t read_buttons(int frame) {
    uint16_t b = 0;
    hidScanInput();
    u32 held = hidKeysHeld();
    if (g_cfg.abswap) held = (held & ~(u32)(KEY_A | KEY_B)) | (held & KEY_A ? KEY_B : 0) | (held & KEY_B ? KEY_A : 0);
    for (int i = 0; i < 14; i++) if (held & buttons[i].key) b |= buttons[i].pad;
    for (int i = 0; i < nscript; i++)
        if (frame >= script[i].start && frame < script[i].start + script[i].len) b |= script[i].pad;
    b |= tour_pad(frame);
    if (autoplay && frame >= autoplay) {
        static const uint16_t way[4] = { PAD_DOWN, PAD_RIGHT, PAD_UP, PAD_LEFT };
        int t = frame - autoplay;
        if (t % 80 < 6) b |= PAD_CROSS;
        else if (t % 80 >= 40 && t % 80 < 46) b |= PAD_START;
        else if (t > 2400) b |= way[t / 150 % 4];
    }
    return b;
}

/* ------------------------------------------------------------------ init / exit */
static void on_apt(APT_HookType hook, void *arg) {
    (void)arg;
    if (hook == APTHOOK_ONSUSPEND || hook == APTHOOK_ONSLEEP) gpu_thread_sync();   /* leave the screen alone */
    if (hook == APTHOOK_ONSUSPEND) audio_event("up to the HOME menu");
    else if (hook == APTHOOK_ONSLEEP) audio_event("up to the sleep");
    else if (hook == APTHOOK_ONRESTORE) audio_event("away in the HOME menu");
    else if (hook == APTHOOK_ONWAKEUP) audio_event("asleep");
}

/* The program stopped moving (no frame for 5 seconds): what each part is doing goes to freeze.log, for
 * whoever looks for the reason.  Once, and not while the HOME menu is open. */
static volatile bool watching = true, paused;
static Thread watcher;
static LightEvent watch_end;
static uintptr_t main_sp;
static void game_clock(FILE *f) {                   /* does the game's own time go on? */
    fprintf(f, "clock %llu, next event %llu, scale %lu, interrupts %lX of %lX, status %08lX, in one %d; events", (unsigned long long)g_cpu.cycles, (unsigned long long)g_cpu.next_event,
            (unsigned long)g_cycle_scale, (unsigned long)g_istat, (unsigned long)g_imask, (unsigned long)g_cpu.sr, (int)g_in_exception);
    for (int i = 0; i < EV_COUNT; i++) fprintf(f, " %lld", (long long)sched_when(i));
    fprintf(f, "\n");
}
/* one line in the log for each time the game stood still: when, for how long, and who waited for the SD card.  What was so is
 * taken down before any file is touched: that would wait for the card too */
static int stall_text(char *t, size_t size, u32 frame) {
    static const char *const who[SDW_COUNT] = { "disc (game)", "disc (ahead)", "log", "save state", "memory card" };
    const u32 now_ms = (u32)osGetTime();
    int n = snprintf(t, size, PORT_VERSION " frame %lu, %s, drawing %s, game at %08lX; waiting for the SD card:", (unsigned long)frame, main_stage, gpu_stage, (unsigned long)g_cpu.cur_func);
    for (int i = 0; i < SDW_COUNT && n < (int)size - 40; i++) {
        const u32 since = sd_since[i];
        if (since) n += snprintf(t + n, size - (size_t)n, " %s %lu ms;", who[i], (unsigned long)(now_ms - since));
    }
    return n < (int)size ? n : (int)size - 1;
}
static void watchdog(void *arg) {
    (void)arg;
    u32 last = 0;
    int still = 0;
    bool told = false;
    static char text[400];
    int stalls = 0, reports = 0;
    u32 began = 0;                                  /* (text holds a stall not over yet) */
    while (watching) {
        LightEvent_WaitTimeout(&watch_end, 250000000);
        if (!watching) break;
        u32 n = (u32)frame_count();
        still = n == last && n > 2 && !paused && aptIsActive() ? still + 1 : 0;
        last = n;
        if (still == 8 && !began && stalls < 40) { began = (u32)osGetTime() - 2000; stall_text(text, sizeof text, n); }
        if (!still && began) {                      /* it goes on */
            stalls++;
            LOGW("stood still %lu ms: %s", (unsigned long)((u32)osGetTime() - began), text);
            began = 0;
            told = false;
        }
        if (still < 20 || told || reports >= 5) continue;
        told = true;
        FILE *f = fopen(DATA_DIR "freeze.log", reports++ ? "a" : "w");       /* (every long one, the first with the memory) */
        if (!f) continue;
        fprintf(f, "version " PORT_VERSION ", no new frame after %lu; game at %08lX, ra %08lX, sp %08lX, area %d\n", (unsigned long)n, (unsigned long)g_cpu.cur_func,
                (unsigned long)g_cpu.r[31], (unsigned long)g_cpu.r[29], *(uint16_t *)(g_ram + 0x71AFE));
        if (began) fprintf(f, "%s\n", text);
        fprintf(f, "better3d %d interp %d abswap %d, main thread: %s\n", g_cfg.better3d, g_cfg.interp, g_cfg.abswap, main_stage);
        for (int i = 0; i < 3; i++) { fprintf(f, "%08lX %08lX  ", (unsigned long)g_cpu.cur_func, (unsigned long)g_cpu.r[31]); game_clock(f); svcSleepThread(50000000); }
        fflush(f);
        snd_thread_report(f);
        fprintf(f, "stack %08lX, port_close %08lX\n", (unsigned long)main_sp, (unsigned long)port_close);
        gpu_thread_report(f);
        fclose(f);
        sd_flush();
        if (reports > 1) continue;
        FILE *d = fopen(DATA_DIR "freeze_stack.bin", "wb");
        if (d) { fwrite((void *)(main_sp - 0x20000), 1, 0x21000, d); fclose(d); }
        d = fopen(DATA_DIR "freeze_ram.bin", "wb");
        if (d) { fwrite(g_ram, 1, 2 << 20, d); fclose(d); }
    }
}

static void close_step(const char *what) {
    static u64 start;
    if (!start) start = svcGetSystemTick();
    static long at;                                 /* (written over in place: sd_thread.c) */
    FILE *f = at ? sd_open_over(DATA_DIR "close.log") : sd_open_log(DATA_DIR "close.log", 1024);
    if (f) { fseek(f, at, SEEK_SET); at += fprintf(f, "%6.0f ms  %s\n", ms(svcGetSystemTick() - start), what); fclose(f); }
}

/* It ends before the program does: asleep on its own while exit() gave the memory back, it woke up now and then
 * without its stack (the console's error screen, after all was saved). */
static void watch_stop(void) {
    if (!watcher) return;
    watching = false;
    LightEvent_Signal(&watch_end);
    if (R_FAILED(threadJoin(watcher, 1000000000))) { port_left_running = true; return; }
    threadFree(watcher);
    watcher = NULL;
}

volatile bool port_closing;
volatile bool port_left_running;                    /* a thread did not end in its time: the memory must stay */
static volatile bool closed, closer_done;
static void closer(void *arg) {
    (void)arg;
    watch_stop(); close_step("watch");
    ui_stop(); close_step("bottom screen");
    sd_state_stop(); close_step("save state");
    disc_ahead_stop(); close_step("disc");
    snd_thread_stop(); close_step("sound thread");
    audio_stop(); close_step("sound");
    gpu_thread_stop(); close_step("graphics");
    gfxExit(); close_step("screens");
    sd_stop(); close_step("log");
    closed = !port_left_running;
    closer_done = true;
}
static void on_exit_(void) { if (!closer_done) closer(NULL); }

/* The HOME menu's "close".  The screens and the graphics chip may not be the program's then, and a
 * thread that waits for either would wait for ever: the parts are stopped by a thread of their own,
 * with a time limit.  Then the program ends as libctru ends one: the files closed first, the HOME menu
 * told last, the memory given back (telling the menu and then using the SD card once more, and
 * svcExitProcess with everything still open, restarted the console).  close.log says how far it came. */
void platform_shutdown(void);
void port_close(void) {
    watching = false;
    port_closing = true;
    close_step("asked to close");
    audio_event("up to the end");
    memcard_flush();
    gpu_thread_summary();
    platform_shutdown();
    close_step("save and log written");
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    Thread t = threadCreate(closer, NULL, 32 * 1024, prio - 1, 0, false);
    for (int i = 0; t && !closer_done && i < 250; i++) svcSleepThread(10000000);
    aptUnhook(&apt_cookie);
    osSetSpeedupEnable(false);
    if (closed) {
        threadJoin(t, U64_MAX);
        threadFree(t);
        close_step("all stopped: normal end");
        exit(0);
    }
    close_step("not all stopped: leaving anyway");       /* (a thread still runs: its memory stays) */
    fflush(NULL);
    archiveUnmountAll();
    fsExit();
    hidExit();
    aptExit();
    srvExit();
    svcExitProcess();
}

int platform_init(void) {
    int here;
    main_sp = (uintptr_t)&here & ~7u;
    osSetSpeedupEnable(true);                        /* New 3DS: 804 MHz + L2 cache */
    gfxInit(GSP_BGR8_OES, GSP_RGB565_OES, false);
    gfxSetDoubleBuffering(GFX_BOTTOM, false);
    APT_CheckNew3DS(&new_3ds);
    atexit(on_exit_);
    aptHook(&apt_cookie, on_apt, NULL);
    sd_start();
    LOGI("version " PORT_VERSION);
    audio_start();
    snd_thread_start();
    gpu_thread_start();
    ui_start();
    rename(DATA_DIR "perf.old", DATA_DIR "perf.new");  /* the last session's stays, in the room of the one before */
    rename(DATA_DIR "perf.csv", DATA_DIR "perf.old");
    rename(DATA_DIR "perf.new", DATA_DIR "perf.csv");
    LightEvent_Init(&watch_end, RESET_ONESHOT);
    watcher = threadCreate(watchdog, NULL, 32 * 1024, 0x2D, gpu_core >= 0 ? 2 : 0, false);
    perf = sd_open_log(DATA_DIR "perf.csv", 512 << 10);
    if (perf) fprintf(perf, "snd_ms,pica_ms,draws,decodes,readbacks,pica_wait_ms,better3d,mids,frame,fps,work_ms,work_max_ms,game_ms,spu_ms,cd_ms,wait_ms,gpu_ms,present_ms,shown,gaps,func,filled,no_menu,no_pace,no_cut,no_draw,no_cam,no_two,repeats,area,x,z\n");
    sd_file(SD_PERF, perf);
    ready = 1;
    work_start = next_frame = sec_start = svcGetSystemTick();
    return 0;
}

void platform_shutdown(void) {
    if (perf) { perf = NULL; sd_file(SD_PERF, NULL); }        /* (written and closed) */
    sd_flush();
}

void platform_error_box(const char *title, const char *msg) {
    (void)title;
    if (!ready) return;
    platform_shutdown();
    gpu_thread_sync();
    ui_stop();
    consoleInit(GFX_BOTTOM, NULL);
    printf("\x1b[31m" T(error) "\x1b[0m\n%s\n\n" T(error_start), msg);
    while (aptMainLoop()) {
        hidScanInput();
        if (hidKeysDown() & KEY_START) break;
        gfxFlushBuffers();
        gspWaitForVBlank();
    }
}

/* ------------------------------------------------------------------ speed meter */
static void update_stats(int frame) {
    static u32 last_gpu, last_present, last_shown;
    u64 now = svcGetSystemTick();
    sec_frames++;
    if (now - sec_start < SYSCLOCK_ARM11) return;
    double n = sec_frames, sec = ms(now - sec_start) / 1000.0, fps = n / sec;
    u32 g = tick_gpu, p = tick_present, sh = shown_frames;
    double work = ms(t_work) / n, spu = ms(t_spu) / n, cd = ms(t_cd) / n, wait = ms(t_wait) / n;
    double gpu = ms(g - last_gpu) / n, pre = ms(p - last_present) / n, shown = (sh - last_shown) / sec;
    double game = work - spu - cd - wait - (gpu_core < 0 ? gpu + pre : 0);
    last_gpu = g; last_present = p; last_shown = sh;

    static u32 ld, lc, lr, lw, last_snd, last_mid;
    u32 a = hw_draws, b = hw_decodes, r = hw_readbacks, w = hw_wait, sn = tick_snd;
    static char row[480];
    int len = 0;
    if (perf) len = snprintf(row, sizeof row, "%.2f,%.2f,%.0f,%.1f,%lu,%.2f,%d,%lu,", ms(sn - last_snd) / n, (double)hw_gpu_ms, (double)(a - ld) / n, (double)(b - lc) / n, (unsigned long)(r - lr), ms(w - lw) / n, g_pgxp, (unsigned long)(mid_frames - last_mid));
    last_mid = mid_frames;
    char m[6][48];
    snprintf(m[0], 48, T(meter_speed), fps / 59.29 * 100, fps);
    snprintf(m[1], 48, T(meter_game), work - wait);
    snprintf(m[2], 48, T(meter_gpu), (double)hw_gpu_ms, T(meter_on));
    snprintf(m[3], 48, T(meter_sound), ms(sn - last_snd) / n, audio_state, (unsigned long)audio_gaps);
    snprintf(m[4], 48, T(meter_frames), shown);
    snprintf(m[5], 48, T(meter_version), PORT_VERSION, new_3ds ? "New" : "Old");
    ui_meter(m);
    ld = a; lc = b; lr = r; lw = w; last_snd = sn;
    if (perf) {
        len += snprintf(row + len, sizeof row - (size_t)len, "%d,%.1f,%.2f,%.1f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.1f,%lu,%08lX,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%d,%d,%d\n", frame, fps, work, ms(t_work_max),
                game, spu, cd, wait, gpu, pre, shown, (unsigned long)audio_gaps, (unsigned long)g_cpu.cur_func, (unsigned long)snd_filled,
                (unsigned long)g_interp_no[0], (unsigned long)g_interp_no[1], (unsigned long)g_interp_no[2], (unsigned long)g_interp_no[3],
                (unsigned long)g_interp_no[4], (unsigned long)g_interp_no[5], (unsigned long)c3d_repeats, (int)(int16_t)MEM_R16(0x800A0466u),
                (int)(int32_t)MEM_R32(0x80061EC8u), (int)(int32_t)MEM_R32(0x80061ED0u));      /* the kind of area, the camera's place */
        if (len < (int)sizeof row) sd_line(SD_PERF, row, len);
    }
    extern u32 disc_sectors_read, disc_missed, disc_missed_lba;
    static u32 last_sectors, last_missed;
    if (cd > 4 && platform_3d_scene())              /* the world stood still for the disc: what was it? */
        LOGI("disc: %.1f ms a frame at frame %d, %lu sectors, %lu pieces asked for late, the last at %lu", cd, frame,
             (unsigned long)(disc_sectors_read - last_sectors), (unsigned long)(disc_missed - last_missed), (unsigned long)disc_missed_lba);
    last_sectors = disc_sectors_read; last_missed = disc_missed;
#ifdef GPU_PROFILE
    profile(frame, n);
#endif
    t_spu = t_cd = t_wait = t_work = t_work_max = 0;
    sec_frames = 0;
    sec_start = svcGetSystemTick();
}

/* fastload: "Now Loading", and the black pauses between places: after the fade nothing but a few
 * rectangles is drawn (ui_played: not before the player has been in control, films look the same) */
static bool loading(void) {
    static u32 last;
    static int quiet;
    u32 n = hw_changes;
    quiet = n - last <= 24 ? quiet + 1 : 0;
    last = n;
    bool now = quick_loading(quiet > 6 && ui_played() && !platform_3d_scene());
    quick_hold_music(now);
    return now;
}

/* ------------------------------------------------------------------ once per PS1 frame */
void platform_frame(void) {
    int frame = (int)frame_count();
    u64 t0 = svcGetSystemTick();
    main_stage = "drawing thread";
    gpu_thread_frame(frame);
    gpu_thread_options();
    main_stage = "sound thread";
    snd_thread_frame();
    main_stage = "frame";
    u64 t1 = svcGetSystemTick();
    if (gpu_core >= 0) t_wait += t1 - t0;
    u64 w = t1 - work_start;
    t_work += w;
    if (w > t_work_max) t_work_max = w;

    if (opt_hash && frame % opt_hash == 0) {
        static FILE *f;
        if (!f) f = fopen(DATA_DIR "hash_ram.csv", "w");
        if (f) { fprintf(f, "%d,%08lX\n", frame, (unsigned long)hash_words(g_ram, sizeof g_ram)); fflush(f); }
    }
    update_stats(frame);
    audio_frame();

    /* wait until the frame is due (59.29 Hz); short delays are caught up, long ones are not */
    const bool pace = opt_vpace && new_3ds && c3d_vblank_tick;
    const u64 period = pace ? SCREEN_PERIOD : (u64)(SYSCLOCK_ARM11 / 59.2898);
    next_frame += period;
    if (pace) {                                      /* towards 1 ms after a VBlank, a quarter of a ms a frame at most */
        s64 off = (s64)(next_frame - (c3d_vblank_tick + SYSCLOCK_ARM11 / 1000)) % (s64)SCREEN_PERIOD;
        const s64 half = (s64)SCREEN_PERIOD / 2, most = SYSCLOCK_ARM11 / 4000;
        if (off > half) off -= (s64)SCREEN_PERIOD;
        if (off < -half) off += (s64)SCREEN_PERIOD;
        next_frame -= (u64)(off > most ? most : off < -most ? -most : off);
    }
    u64 now = svcGetSystemTick();
    bool hurry = memcard_busy() | loading() | quick_skipping();     /* fastcard, skipscenes: as fast as it goes */
    static int calm = 3;
    calm = hurry ? 0 : calm + (calm < 3);
    paced = pace && !hurry;
    snd_hurried = calm < 3;                          /* (a frame or two at the normal pace in between stay silent too) */
    if (hurry || now > next_frame + 3 * period) next_frame = now;
    else if (now < next_frame) svcSleepThread((s64)((double)(next_frame - now) * 1e9 / SYSCLOCK_ARM11));

    if (!aptMainLoop() || (close_at && frame >= close_at)) port_close();
    uint16_t pad = read_buttons(frame);
    touchPosition t;
    hidTouchRead(&t);
    ui_frame(frame, (hidKeysHeld() & KEY_TOUCH) != 0, t.px, t.py);
    u64 before = svcGetSystemTick();
    paused = true; main_stage = "pause";
    snd_quiet = true;
    pad = ui_buttons(pad);
    snd_quiet = false;
    paused = false;
    u64 after = svcGetSystemTick();
    if (after - before > SYSCLOCK_ARM11 / 20) { next_frame = after; sec_start += after - before; }   /* paused */
    g_pad_buttons[0] = quick_skip(pad);
    main_stage = "game";
    work_start = svcGetSystemTick();
}

/* ------------------------------------------------------------------ the rest of what the runtime asks for */
/* 200 as ReFarmed's: at the console's own speed the game takes about a frame to make a picture where a lot is going on (the
 * farm's upper part), and drops some.  (The Old 3DS keeps 100: it has no time for more pictures.) */
#ifndef OVERCLOCK_DEFAULT
#define OVERCLOCK_DEFAULT 200
#endif
/* What ReFarmed changes when hmbtn.ini says nothing: what saves waiting and effort is on, what
 * changes the rules of the game is off (the bottom screen switches all of it). */
void port_defaults(void) {
    g_cfg.better3d = 1;                              /* (59 fps on the New 2DS) */
    g_cfg.abswap = g_cfg.interp = 0;
    g_cfg.autoslot = g_cfg.artfix = g_cfg.spritechair = g_cfg.shipreach = 0;
    g_cfg.staminabar = g_cfg.clock24 = g_cfg.birthdays = g_cfg.friendpage = 0;
    g_cfg.animalmarks = g_cfg.mailmark = g_cfg.tvmark = g_cfg.eggmarks = 0;
    g_cfg.mapext = 0;
    g_cfg.fastcard = g_cfg.fastload = g_cfg.quickui = g_cfg.skipscenes = 1;
    g_cfg.fast_cd = 8;
    g_cfg.emptybag = g_cfg.doorreach = g_cfg.eggreach = g_cfg.giftback = 1;
    g_cfg.textspeed = 2;
    g_cfg.soundboost = 2;
    bool n3ds = false;
    APT_CheckNew3DS(&n3ds);
    g_cfg.interp = g_cfg.edgefill = g_cfg.sharp = n3ds;          /* (59.8 fps with all three on the New 2DS; sharp halves the chip's work) */
    g_cfg.overclock = n3ds ? OVERCLOCK_DEFAULT : 100;            /* the PS1's processor, in percent (hmbtn.ini: overclock) */
    g_cfg.dualshock = 0;
    g_cfg.draw_threads = 0;
}
/* An hmbtn.ini written by an earlier version keeps what was the default then: the options that
 * became the default are switched on once ("defaults" says it was done), the rest is respected. */

void port_loaded(void) {
    /* the picture is always drawn by the graphics chip, 400 wide, through ReFarmed's hooks for the PC's */
    g_cfg.renderer_vk = 1;
    g_cfg.upscale = 2;
    g_cfg.ws_w = 5; g_cfg.ws_h = 3;
    g_cfg.pgxp = g_cfg.perspective = 1;              /* (better3d switches them: gpu_thread_options) */
    g_cfg.smoothshading = g_cfg.depthtest = g_cfg.crackfix = g_cfg.ssaa = 0;
    g_cfg.sprite_depth = 0;                          /* people and objects keep one size, as up to 8.16 */
    if (defaults_done < 9) g_cfg.interp = 0;         /* (8.7 and before had it removed: an old hmbtn.ini may still ask for it) */
    if (defaults_done >= DEFAULTS) return;
    Config keep = g_cfg;                             /* (with what is always so, above) */
    port_defaults();
    keep.better3d = g_cfg.better3d;
    keep.interp = g_cfg.interp; keep.edgefill = g_cfg.edgefill; keep.sharp = g_cfg.sharp;       /* (since 8.17) */
    if (defaults_done < 6) keep.giftback = g_cfg.giftback;
    if (defaults_done < 8 && keep.soundboost < 1) keep.soundboost = g_cfg.soundboost;
    if (defaults_done >= 5) { g_cfg = keep; port_defaults_new = true; return; }     /* (had all the others) */
    keep.fastcard = g_cfg.fastcard; keep.fastload = g_cfg.fastload; keep.quickui = g_cfg.quickui;
    keep.skipscenes = g_cfg.skipscenes; keep.emptybag = g_cfg.emptybag; keep.doorreach = g_cfg.doorreach;
    keep.eggreach = g_cfg.eggreach; if (keep.textspeed < g_cfg.textspeed) keep.textspeed = g_cfg.textspeed;
    g_cfg = keep;
    port_defaults_new = true;
}
void platform_first_binding(int pad, int i, char *out, size_t n) { (void)pad; snprintf(out, n, "%s", i < 14 ? buttons[i].name : ""); }
int platform_poll_quit(void) { return g_quit; }
void platform_state_sync(void) {
    sd_state_snap(true);
    gpu_thread_sync();
    snd_thread_hold(true);
    snd_thread_sync();
    audio_pause();                          /* the wait for it is no gap in the sound */
}

void platform_state_done(void) { snd_thread_hold(false); sd_state_snap(false); }

void platform_state_loaded(void) {
    snd_thread_hold(false);
    snd_thread_loaded();
    audio_loaded();
    gpu_thread_state(true);
}
void platform_crt(int mode) { (void)mode; }
void platform_vulkan(void) {}
