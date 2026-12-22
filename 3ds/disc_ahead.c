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
static volatile bool asked;                 /* the next piece is wanted */

/* What will be needed soon and all at once (noon_3ds.c), read a little at a time while the disc is quiet. */
#define KEEP 80
static struct { u8 *data; u32 lba, n; volatile u32 there; } kept[2];
static volatile bool keeping;               /* the thread has one of them to finish */
u32 disc_kept_read;
#define QUIET (SYSCLOCK_ARM11 / 66)         /* 15 ms after a piece for the game: a place being loaded asks sooner, a stream (53 ms) later */

static void fill(Piece *p, u32 lba, FILE *f, FILE *patch) {
    p->lba = lba;
    p->n = fseek(f, (long)lba * SECTOR, SEEK_SET) ? 0 : (u32)(fread(p->data, 1, sizeof p->data, f) / SECTOR);
    if (p->n) patch_sectors(patch, lba, p->n, p->data);
}
static inline bool has(const Piece *p, u32 lba) { return lba >= p->lba && lba < p->lba + p->n; }

/* four more sectors: what the game may have to wait for */
static void keep_more(void) {
    for (int i = 0; i < 2; i++) {
        u32 at = kept[i].there, n = kept[i].n - at;
        if (!n) continue;
        if (n > 4) n = 4;
        u8 *to = kept[i].data + at * SECTOR;
        if (fseek(own, (long)(kept[i].lba + at) * SECTOR, SEEK_SET) || fread(to, SECTOR, n, own) != n) { kept[i].n = at; return; }
        patch_sectors(own_patch, kept[i].lba + at, n, to);
        __dmb();
        kept[i].there = at + n;
        return;
    }
    keeping = false;
}

/* the game's side: which is 0 or 1.  Only while the thread has nothing left to do is another one begun */
bool disc_ahead_keep(int which, uint32_t lba, uint32_t n) {
    if (!reader || quit || !n || n > KEEP) return false;
    if (kept[which].lba == lba && kept[which].there) return kept[which].there == kept[which].n;
    if (keeping) return false;
    if (!kept[which].data && !(kept[which].data = malloc(KEEP * SECTOR))) return false;
    kept[which].there = 0;
    kept[which].lba = lba;
    kept[which].n = n;
    __dmb();
    keeping = true;
    LightEvent_Signal(&go);
    return false;
}

static void ask(u32 lba) {
    piece[!now].lba = lba;
    piece[!now].n = 0;
    busy = true;
    __dmb();
    asked = true;
    LightEvent_Signal(&go);
}

static const u8 *in_kept(u32 lba) {
    for (int i = 0; i < 2; i++) {
        u32 at = lba - kept[i].lba;
        if (at >= kept[i].there) continue;
        __dmb();
        u32 end = kept[i].lba + kept[i].n;
        if (i == 1 && busy && LightEvent_TryWait(&done)) busy = false;      /* (what the stream before had asked) */
        if (i == 1 && !busy && !has(&piece[!now], end) && !has(&piece[now], end)) ask(end);        /* a stream: it goes on after it */
        return kept[i].data + at * SECTOR;
    }
    return NULL;
}

static void reader_main(void *arg) {
    (void)arg;
    u64 last = 0;
    for (;;) {
        if (keeping) LightEvent_WaitTimeout(&go, 20000000); else LightEvent_Wait(&go);
        if (quit) return;
        if (asked) {
            asked = false;
            __dmb();
            Piece *p = &piece[!now];
            fill(p, p->lba, own, own_patch);
            last = svcGetSystemTick();
            __dmb();
            LightEvent_Signal(&done);
        } else if (keeping && svcGetSystemTick() - last > QUIET) keep_more();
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

u32 disc_sectors_read;                      /* (for the log, as disc_kept_read) */
static void settle(void) { if (busy) { LightEvent_Wait(&done); busy = false; } }

int disc_ahead_read(FILE *disc, FILE *patch, u32 lba, u8 *buf) {
    const u8 *k = in_kept(lba);
    if (!k && !has(&piece[now], lba)) {
        settle();
        if (has(&piece[!now], lba)) now = !now;
        else fill(&piece[now], lba, disc, patch);
        if (!piece[now].n) return 0;
        if (reader && !quit) ask(piece[now].lba + piece[now].n);        /* the next one */
    }
    if (k) disc_kept_read++;
    memcpy(buf, k ? k : piece[now].data + (lba - piece[now].lba) * SECTOR, SECTOR);
    disc_sectors_read++;
    return 1;
}
