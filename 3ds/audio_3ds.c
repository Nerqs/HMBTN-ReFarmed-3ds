/* Sound output through the DSP (needs sdmc:/3ds/dspfirm.cdc, like every homebrew with sound). */
#include "port.h"

#define BLOCK 512                                   /* stereo frames, 11.6 ms */
#define BLOCKS 24
#define START 8                                     /* blocks of silence to queue before starting */

const char *audio_state = T(sound_off);
u32 audio_gaps;
static int16_t *mem;
static ndspWaveBuf wave[BLOCKS];
static int cur, fill;
static bool ok;

void audio_start(void) {
    Result r = ndspInit();
    if (R_FAILED(r)) {
        audio_state = T(sound_no_dsp);
        LOGW("no sound: ndspInit failed (%08lX)", (unsigned long)r);
        return;
    }
    mem = linearAlloc(BLOCK * BLOCKS * 4);
    if (!mem) { ndspExit(); audio_state = T(sound_no_memory); return; }
    memset(mem, 0, BLOCK * BLOCKS * 4);
    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    ndspChnReset(0);
    ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
    ndspChnSetRate(0, 44100);
    ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
    for (int i = 0; i < BLOCKS; i++) {
        wave[i].data_pcm16 = mem + i * BLOCK * 2;
        wave[i].nsamples = BLOCK;
        wave[i].status = NDSP_WBUF_DONE;
    }
    ok = true;
    audio_state = T(sound_on);
}

void audio_stop(void) {
    if (!ok) return;
    ok = false;
    ndspChnWaveBufClear(0);
    ndspExit();
}

/* The game makes sound at its own speed.  When it runs slower than the console the reserve shrinks:
 * play a little slower then, instead of running dry over and over. */
static float rate = 1.0f;
static void follow_speed(int queued) {
    float want = queued >= START - 1 || opt_soundfill ? 1.0f : 0.8f + 0.2f * (float)queued / (START - 1);
    if (queued > BLOCKS - 6) want = 1.02f;
    want *= platform_pace();                        /* (the game at the screen's pace makes that much more) */
    rate += (want - rate) * 0.08f;
    ndspChnSetRate(0, 44100.0f * rate);
}

static bool busy(int i) { return wave[i].status == NDSP_WBUF_QUEUED || wave[i].status == NDSP_WBUF_PLAYING; }

/* how much sound waits to be heard, in stereo frames (-1: no sound) */
int audio_queued(void) {
    if (!ok) return -1;
    int n = 0;
    for (int i = 0; i < BLOCKS; i++) n += busy(i);
    return n * BLOCK + fill;
}

static volatile u32 flush_bad;                      /* the flushes that failed, and the last one's answer */
static volatile Result flush_last;
static void submit(void) {
    Result r = DSP_FlushDataCache(wave[cur].data_pcm16, BLOCK * 4);
    if (R_FAILED(r)) { flush_last = r; flush_bad++; }
    ndspChnWaveBufAdd(0, &wave[cur]);
    cur = (cur + 1) % BLOCKS;
}

static bool rested, heard;                          /* heard: some sound has been played */
void audio_pause(void) { rested = true; }

/* A wait that runs at full speed (loading, the memory card, a scene skipped) makes more sound than there
 * is time for, with the music standing on its last notes: it is faded out, and back in afterwards. */
#define FADE 2048                                   /* samples: 46 ms out, a quarter of it in */
static int level = FADE;

/* Louder (soundboost): the game mixes well below the top, quiet on the console's speakers. Each sample is
 * multiplied, and what would pass KNEE is bent towards the top instead of cut off (no crackle). */
#define KNEE 20000
static inline int16_t louder(int v, int boost) {
    v *= boost;
    int a = v < 0 ? -v : v;
    if (a <= KNEE) return (int16_t)v;
    a -= KNEE;
    a = KNEE + a * (32767 - KNEE) / (a + 32767 - KNEE);
    return (int16_t)(v < 0 ? -a : a);
}

void audio_push(const int16_t *stereo, int frames, bool hurried) {
    if (opt_hash) {                                 /* testing: a checksum for each second of sound */
        static FILE *f;
        static u32 h = 2166136261u, n, sec;
        if (!f) f = fopen(DATA_DIR "hash_snd.csv", "w");
        for (int i = 0; i < frames; i++) {
            h = (h ^ ((u16)stereo[i * 2] | (u32)(u16)stereo[i * 2 + 1] << 16)) * 16777619u;
            if (++n == 44100) { n = 0; sec++; if (f) { fprintf(f, "%lu,%08lX\n", (unsigned long)sec, (unsigned long)h); fflush(f); } }
        }
    }
    if (!ok) return;
    if (hurried && !level && !fill) return;
    while (frames > 0) {
        if (busy(cur)) return;                      /* ahead of the sound hardware: drop */
        int n = BLOCK - fill < frames ? BLOCK - fill : frames;
        int16_t *to = wave[cur].data_pcm16 + fill * 2;
        int boost = g_cfg.soundboost < 1 ? 1 : g_cfg.soundboost > 4 ? 4 : g_cfg.soundboost;
        if (!hurried && level == FADE && boost == 1) memcpy(to, stereo, (size_t)n * 4);
        else if (!hurried && level == FADE) for (int i = 0; i < n * 2; i++) to[i] = louder(stereo[i], boost);
        else for (int i = 0; i < n; i++) {
            if (hurried) { if (level) level--; }
            else if ((level += 4) > FADE) level = FADE;
            to[i * 2] = louder(stereo[i * 2] * level / FADE, boost);
            to[i * 2 + 1] = louder(stereo[i * 2 + 1] * level / FADE, boost);
        }
        fill += n;
        stereo += n * 2;
        frames -= n;
        if (fill < BLOCK) return;
        fill = 0;
        if (!busy((cur + BLOCKS - 1) % BLOCKS)) {   /* ran dry: build up a small reserve first */
            static int16_t keep[BLOCK * 2];
            memcpy(keep, wave[cur].data_pcm16, sizeof keep);
            for (int i = 0; i < START; i++) { memset(wave[cur].data_pcm16, 0, BLOCK * 4); submit(); }
            memcpy(wave[cur].data_pcm16, keep, sizeof keep);
            if (!rested && heard) audio_gaps++;
            rested = false;
        }
        if (!heard)                                 /* (the silence while the game starts can have no gap) */
            for (int i = 0; i < BLOCK * 2 && !heard; i++) heard = wave[cur].data_pcm16[i] != 0;
        submit();
        if (hurried && !level) { rested = true; rate = 1.0f; ndspChnSetRate(0, 44100.0f); return; }      /* silent: the reserve is built anew after it */
        int queued = 0;
        for (int i = 0; i < BLOCKS; i++) queued += busy(i);
        follow_speed(queued);
    }
}

/* The sound chip's own account, in the log: once a minute, and after a state is loaded.  Twice the whole
 * console's sound was left crackling after a load, with nothing wrong on the game's side: this tells whether
 * the chip still makes its 204.6 frames a second and drops none. */
static u64 told_at;
static u32 told_frames, told_dropped;
static int loaded_ago = -1;                         /* game frames since a load */
static void tell(const char *when) {
    u64 now = svcGetSystemTick();
    u32 frames = ndspGetFrameCount(), dropped = ndspGetDroppedFrames();
    double sec = (double)(now - told_at) / SYSCLOCK_ARM11;
    if (frames < told_frames) told_frames = 0;      /* (back from HOME or sleep it counts from 0) */
    if (told_at && sec > 0.05)
        LOGI("sound chip, %s: %.1f frames a second, %lu dropped (%lu in all), %d samples queued, rate %.3f, gaps %lu, bad flushes %lu (%08lX)", when,
             (double)(frames - told_frames) / sec, (unsigned long)(dropped - told_dropped), (unsigned long)dropped, audio_queued(), (double)rate,
             (unsigned long)audio_gaps, (unsigned long)flush_bad, (unsigned long)flush_last);
    told_at = now; told_frames = frames; told_dropped = dropped;
}
void audio_event(const char *what) { if (ok) tell(what); }
void audio_loaded(void) { if (ok) { tell("up to the load"); loaded_ago = 0; } }
void audio_frame(void) {                            /* once a game frame, from the game's thread */
    if (!ok) return;
    if (loaded_ago >= 0) {
        loaded_ago++;
        if (loaded_ago == 60) tell("1 s after the load");
        else if (loaded_ago == 300) tell("5 s after the load");
        else if (loaded_ago == 1200) { tell("20 s after the load"); loaded_ago = -1; }
    } else if (!told_at || svcGetSystemTick() - told_at > 60ull * SYSCLOCK_ARM11) tell("the last minute");
}
