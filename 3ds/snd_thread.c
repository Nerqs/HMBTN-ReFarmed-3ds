/* The PS1 sound unit (runtime/spu.c) on core 2, next to the graphics (New 3DS only).
 *
 * The game's core only queues what happens to it, in order: register writes, memory transfers and
 * "run n samples" with the disc's music for them.  Registers read back are the last values written.
 * The game asks for the 24 voices' envelopes every frame, to find free voices: it gets those of the
 * end of the last frame (always the same ones, however fast the cores are), as waiting for the
 * sound unit would leave nothing gained.  Anything else it changes by itself waits for it. */
#include "port.h"
#include "spu.h"

static const u32 *cd_data;
extern uint32_t spu_exact, spu_total;        /* spu.c */

int opt_sndthread = 1, opt_soundfill = 1;
int opt_sndcore = 2;                         /* 3, 1: testing (away from the drawing) */
bool snd_hurried;
volatile bool snd_quiet;                     /* the game is paused: no sound of its own */
volatile u32 tick_snd;
u32 snd_syncs;

void     __real_spu_run(int samples, int16_t *out);
void     __real_spu_write16(uint32_t off, uint16_t v);
uint16_t __real_spu_read16(uint32_t off);
void     __real_spu_dma_write(const uint32_t *src, int words);
void     __real_spu_dma_read(uint32_t *dst, int words);
int      __real_cdrom_audio_sample(int16_t *l, int16_t *r);

enum { T_WRITE = 1, T_DMA, T_RUN, T_STOP, T_MARK };
#define RING 65536u                          /* words */
#define MASK (RING - 1)
#define CHUNK 4096
static u32 ring[RING];
static volatile u32 w_pos, r_pos;            /* free running */
static LightEvent wake, progress;
#define WAIT_MOST 1000000                    /* 1 ms, then it looks again: on the console a wake-up is lost now and then, and the game waited for ever */
static Thread worker;
static u16 regs[0x200];                      /* last value written */

static u16 env[4][24];                       /* the envelopes at the last marks (one a frame) */
static volatile u32 mark_done;
static u32 mark, key_on[24];                 /* the game's side; key_on: the mark after which */

/* The game makes the sound of each frame as it runs: when it runs late (a heavy place, the SD card)
 * the sound would run dry, and played slower it went out of tune.  Instead the sound unit goes on by
 * itself for the time missing, with the notes that are playing: the tune stays right, a note is only
 * held a little longer.  (The music's score is the game's own code: it can't go on without it.)  Not
 * while the game is paused, hurried (it makes too much sound then) or being saved, and never for
 * more than a moment in a row. */
#define FILL_LOW (4 * 512)                   /* stereo frames queued (46 ms) under which it goes on */
#define FILL_MOST 13230                      /* 0.3 s without the game */
static LightLock fill_lock;
static volatile bool fill_held;
static u32 filled;                           /* since the game's last sound */
u32 snd_filled;                              /* in all (the speed meter) */
static void fill_gap(int16_t *out) {
    if (!opt_soundfill || fill_held || snd_quiet || snd_hurried || filled >= FILL_MOST) return;
    int q = audio_queued();
    if (q < 0 || q >= FILL_LOW) return;
    LightLock_Lock(&fill_lock);
    if (!fill_held) {
        int n = FILL_LOW - q;
        if (n > CHUNK) n = CHUNK;
        cd_data = NULL;
        __real_spu_run(n, out);
        audio_push(out, n, false);
        filled += (u32)n;
        snd_filled += (u32)n;
    }
    LightLock_Unlock(&fill_lock);
}

/* ------------------------------------------------------------------ worker */
int __wrap_cdrom_audio_sample(int16_t *l, int16_t *r) {
    if (!worker) return __real_cdrom_audio_sample(l, r);
    if (!cd_data) { *l = *r = 0; return 0; }
    u32 v = *cd_data++;
    *l = (int16_t)v; *r = (int16_t)(v >> 16);
    return 1;
}

static void copy_out(u32 *dst, u32 pos, u32 n) {
    u32 at = pos & MASK, first = n < RING - at ? n : RING - at;
    memcpy(dst, ring + at, first * 4);
    memcpy(dst + first, ring, (n - first) * 4);
}

static void worker_main(void *arg) {
    static u32 data[CHUNK];
    static int16_t out[CHUNK * 2];
    (void)arg;
    for (;;) {
        u32 r = r_pos;
        if (r == w_pos) {
            fill_gap(out);
            if (r == w_pos) LightEvent_WaitTimeout(&wake, 2000000);       /* 2 ms */
            continue;
        }
        __dmb();
        u32 t = (u32)svcGetSystemTick(), c = ring[r & MASK], op = c >> 28, n = c & 0xFFFF;
        u32 len = 1;
        switch (op) {
        case T_WRITE: __real_spu_write16(c >> 16 & 0xFFF, (uint16_t)c); break;
        case T_DMA:
            copy_out(data, r + 1, n);
            __real_spu_dma_write(data, (int)n);
            len += n;
            break;
        case T_RUN: {
            bool cd = c >> 16 & 1;
            if (cd) { copy_out(data, r + 1, n); len += n; }
            cd_data = cd ? data : NULL;
            __real_spu_run((int)n, out);
            audio_push(out, (int)n, c >> 17 & 1);
            filled = 0;
            break;
        }
        case T_MARK:
            for (u32 i = 0; i < 24; i++) env[n & 3][i] = __real_spu_read16(i << 4 | 0xC);
            __dmb();
            mark_done++;
            break;
        case T_STOP: r_pos = r + 1; return;
        }
        __dmb();
        r_pos = r + len;
        __dmb();                             /* (as in publish) */
        tick_snd += (u32)svcGetSystemTick() - t;
        LightEvent_Signal(&progress);
    }
}

/* ------------------------------------------------------------------ the game's side */
static void reserve(u32 n) {
    while (RING - (w_pos - r_pos) < n) LightEvent_WaitTimeout(&progress, WAIT_MOST);
}
static void publish(u32 pos) {
    __dmb();
    w_pos = pos;
    __dmb();                                 /* out before Signal looks at the event (see gpu_thread.c's publish) */
    LightEvent_Signal(&wake);
}
static void put(u32 c) {
    reserve(1);
    ring[w_pos & MASK] = c;
    publish(w_pos + 1);
}
void snd_thread_sync(void) {
    if (!worker || r_pos == w_pos) return;
    snd_syncs++;
    while (r_pos != w_pos) LightEvent_WaitTimeout(&progress, WAIT_MOST);
    __dmb();
}

void __wrap_spu_write16(uint32_t off, uint16_t v) {
    off &= 0x3FF;
    regs[off >> 1] = v;
    if (off == 0x188 || off == 0x18A)
        for (int i = 0; i < 16; i++) if (v >> i & 1 && (off == 0x188 || i < 8)) key_on[(off == 0x18A ? 16 : 0) + i] = mark + 1;
    if (worker) put((u32)T_WRITE << 28 | off << 16 | v);
    else __real_spu_write16(off, v);
}

static bool own_value(uint32_t off) {        /* what the sound unit changes by itself */
    if (off < 0x180) return (off & 0xF) >= 0xC;
    return off >= 0x200 || off == 0x19C || off == 0x19E || off == 0x1AE || off == 0x1B8 || off == 0x1BA;
}

uint16_t __wrap_spu_read16(uint32_t off) {
    off &= 0x3FE;
    if (worker && !own_value(off)) return regs[off >> 1];
    if (worker && opt_sndthread != 2 && off < 0x180 && (off & 0xF) == 0xC && mark >= 2) {   /* (2: testing, exact) */
        u32 m = mark - 1, i = off >> 4;
        if (key_on[i] > m) return 0x7FFF;    /* started since: not free */
        while ((s32)(mark_done - m) < 0) LightEvent_WaitTimeout(&progress, WAIT_MOST);
        __dmb();
        return env[m & 3][i];
    }
    snd_thread_sync();
    return __real_spu_read16(off);
}

void __wrap_spu_dma_write(const uint32_t *src, int words) {
    if (!worker) { __real_spu_dma_write(src, words); return; }
    while (words > 0) {
        u32 n = words < CHUNK ? (u32)words : CHUNK;
        reserve(n + 1);
        u32 p = w_pos, at = (p + 1) & MASK, first = n < RING - at ? n : RING - at;
        ring[p & MASK] = (u32)T_DMA << 28 | n;
        memcpy(ring + at, src, first * 4);
        memcpy(ring, src + first, (n - first) * 4);
        publish(p + 1 + n);
        src += n;
        words -= (int)n;
    }
}

void __wrap_spu_dma_read(uint32_t *dst, int words) {
    snd_thread_sync();
    __real_spu_dma_read(dst, words);
}

void __wrap_spu_run(int samples, int16_t *out) {
    if (!worker) { __real_spu_run(samples, out); return; }
    reserve((u32)samples + 1);
    u32 p = w_pos, n = 0;
    int16_t l, r;
    if (samples > 0 && __real_cdrom_audio_sample(&l, &r)) {
        for (;;) {
            ring[(p + 1 + n) & MASK] = (u16)l | (u32)(u16)r << 16;
            if (++n == (u32)samples) break;
            if (!__real_cdrom_audio_sample(&l, &r)) l = r = 0;
        }
    }
    ring[p & MASK] = (u32)T_RUN << 28 | (snd_hurried ? 1u << 17 : 0) | (n ? 1u << 16 : 0) | (u32)samples;
    publish(p + 1 + n);
    /* the sound unit's own interrupt must reach the game at the right moment */
    if ((regs[0x1AA >> 1] & 0x8040) == 0x8040) snd_thread_sync();
}

/* called by the scheduler with what spu_run returned */
void platform_audio_push(const int16_t *stereo, int frames) {
    if (!worker) audio_push(stereo, frames, snd_hurried);
}

void snd_thread_frame(void) {
    if (!worker) return;
    put((u32)T_MARK << 28 | (++mark & 0xFFFF));
}

/* the game's side of it: a state made after snd_thread_sync has nothing queued */
void snd_thread_machine(MachineAdd add) {
    add("snd_regs", regs, sizeof regs);
    add("snd_env", env, sizeof env);
    add("snd_key_on", key_on, sizeof key_on);
    add("snd_mark", &mark, sizeof mark);
}

void snd_thread_loaded(void) { mark_done = mark; }

/* a state is made or loaded: the sound unit stays as the game left it meanwhile */
void snd_thread_hold(bool on) {
    if (!worker) return;
    fill_held = on;
    if (on) { LightLock_Lock(&fill_lock); LightLock_Unlock(&fill_lock); }   /* (one going on ends first) */
}

void snd_thread_report(FILE *f) {
    fprintf(f, "sound thread: ring read %lu of %lu, at %08lX, marks %lu of %lu\n", (unsigned long)r_pos, (unsigned long)w_pos, (unsigned long)ring[r_pos & MASK],
            (unsigned long)mark_done, (unsigned long)mark);
    fprintf(f, "sound made sample by sample: %lu of %lu\n", (unsigned long)spu_exact, (unsigned long)spu_total);
}

void snd_thread_start(void) {
    if (!opt_sndthread) return;
    LightEvent_Init(&wake, RESET_ONESHOT);
    LightEvent_Init(&progress, RESET_ONESHOT);
    LightLock_Init(&fill_lock);
    /* before the graphics (2F): a late picture is seen less than a gap is heard */
    if (opt_sndcore == 1) APT_SetAppCpuTimeLimit(80);     /* (the system's core: a share of it) */
    if (opt_sndcore != 2) worker = threadCreate(worker_main, NULL, 32 * 1024, opt_sndcore == 1 ? 0x18 : 0x2E, opt_sndcore, false);
    if (worker) LOGI("sound on core %d", opt_sndcore);
    else worker = threadCreate(worker_main, NULL, 32 * 1024, 0x2E, 2, false);
    if (!worker) LOGW("sound stays on the main core");
}

void snd_thread_stop(void) {
    if (!worker) return;
    put((u32)T_STOP << 28);
    threadJoin(worker, U64_MAX);
    threadFree(worker);
    worker = NULL;
    LOGI("sound made sample by sample: %lu of %lu", (unsigned long)spu_exact, (unsigned long)spu_total);
}
