/* Sound output through the DSP (needs sdmc:/3ds/dspfirm.cdc, like every homebrew with sound). */
#include "port.h"

#define BLOCK 512                                   /* stereo frames, 11.6 ms */
#define BLOCKS 24
#define START 8                                     /* blocks of silence to queue before starting */

const char *audio_state = "desligado";
u32 audio_gaps;
static int16_t *mem;
static ndspWaveBuf wave[BLOCKS];
static int cur, fill;
static bool ok;

void audio_start(void) {
    Result r = ndspInit();
    if (R_FAILED(r)) {
        audio_state = "falta dspfirm.cdc";
        LOGW("no sound: ndspInit failed (%08lX)", (unsigned long)r);
        return;
    }
    mem = linearAlloc(BLOCK * BLOCKS * 4);
    if (!mem) { ndspExit(); audio_state = "sem memoria"; return; }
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
    audio_state = "ligado";
}

void audio_stop(void) {
    if (!ok) return;
    ok = false;
    ndspChnWaveBufClear(0);
    ndspExit();
}

/* The game makes sound at its own speed.  When it runs slower than the console the reserve shrinks:
 * play a little slower then, instead of running dry over and over. */
static void follow_speed(int queued) {
    static float rate = 1.0f;
    float want = queued >= START - 1 ? 1.0f : 0.6f + 0.4f * (float)queued / (START - 1);
    if (queued > BLOCKS - 6) want = 1.02f;
    rate += (want - rate) * 0.08f;
    ndspChnSetRate(0, 44100.0f * rate);
}

static bool busy(int i) { return wave[i].status == NDSP_WBUF_QUEUED || wave[i].status == NDSP_WBUF_PLAYING; }

static void submit(void) {
    DSP_FlushDataCache(wave[cur].data_pcm16, BLOCK * 4);
    ndspChnWaveBufAdd(0, &wave[cur]);
    cur = (cur + 1) % BLOCKS;
}

static bool rested;
void audio_pause(void) { rested = true; }

void audio_push(const int16_t *stereo, int frames) {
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
    while (frames > 0) {
        if (busy(cur)) return;                      /* ahead of the sound hardware: drop */
        int n = BLOCK - fill < frames ? BLOCK - fill : frames;
        memcpy(wave[cur].data_pcm16 + fill * 2, stereo, (size_t)n * 4);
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
            if (!rested) audio_gaps++;
            rested = false;
        }
        submit();
        int queued = 0;
        for (int i = 0; i < BLOCKS; i++) queued += busy(i);
        follow_speed(queued);
    }
}
