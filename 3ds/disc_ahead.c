/* The disc image is read by a thread of its own, one piece ahead of the game.  Music that streams from
 * the disc needs a piece every few frames, and the SD card answers in 20 ms: the game waited for it. */
#include "port.h"
#include "psx_recomp.h"
#include "disc_patch.h"

#define SECTOR 2352
#define PIECE 8
typedef struct { u8 data[PIECE * SECTOR]; u32 lba, n; } Piece;
static Piece piece[2];
static int now;                             /* the piece the game reads; the other one is the thread's while busy */
static FILE *own, *own_patch;
static Thread reader;
static LightEvent go, done;
static volatile bool quit;
static bool busy;

static void fill(Piece *p, u32 lba, FILE *f, FILE *patch) {
    p->lba = lba;
    p->n = fseek(f, (long)lba * SECTOR, SEEK_SET) ? 0 : (u32)(fread(p->data, 1, sizeof p->data, f) / SECTOR);
    if (p->n) patch_sectors(patch, lba, p->n, p->data);
}
static inline bool has(const Piece *p, u32 lba) { return lba >= p->lba && lba < p->lba + p->n; }

static void reader_main(void *arg) {
    (void)arg;
    for (;;) {
        LightEvent_Wait(&go);
        if (quit) return;
        Piece *p = &piece[!now];
        fill(p, p->lba, own, own_patch);
        LightEvent_Signal(&done);
    }
}

void disc_ahead_start(const char *path) {
    if (reader || !(own = fopen(path, "rb"))) return;
    setvbuf(own, NULL, _IONBF, 0);          /* a piece in one go, not in small ones */
    own_patch = patch_open();
    LightEvent_Init(&go, RESET_ONESHOT);
    LightEvent_Init(&done, RESET_ONESHOT);
    reader = threadCreate(reader_main, NULL, 32 * 1024, 0x2E, 2, false);        /* core 2: New 3DS only */
    if (!reader) LOGW("the disc is read on the main core");
}

/* (the game doesn't run any more) */
void disc_ahead_stop(void) {
    if (!reader) return;
    quit = true;
    LightEvent_Signal(&go);
    if (R_SUCCEEDED(threadJoin(reader, 2000000000))) threadFree(reader);
    reader = NULL;
}

static void settle(void) { if (busy) { LightEvent_Wait(&done); busy = false; } }

int disc_ahead_read(FILE *disc, FILE *patch, u32 lba, u8 *buf) {
    if (!has(&piece[now], lba)) {
        settle();
        if (has(&piece[!now], lba)) now = !now;
        else fill(&piece[now], lba, disc, patch);
        if (!piece[now].n) return 0;
        if (reader && !quit) {              /* the next one */
            piece[!now].lba = piece[now].lba + piece[now].n;
            piece[!now].n = 0;
            busy = true;
            LightEvent_Signal(&go);
        }
    }
    memcpy(buf, piece[now].data + (lba - piece[now].lba) * SECTOR, SECTOR);
    return 1;
}
