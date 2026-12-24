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
static u32 asks;                            /* the pieces asked for */
static volatile u32 answers;                /* ... and read: the reader's; equal, there is nothing to wait for */
static volatile bool asked;                 /* the next piece is wanted */

/* What will be needed soon and all at once (noon_3ds.c), read a little at a time while the disc is quiet. */
#define KEEP 80
static struct { u8 *data; u32 lba, n; volatile u32 there; } kept[2];
static volatile bool keeping;               /* the thread has one of them to finish */
u32 disc_kept_read;
#define QUIET (SYSCLOCK_ARM11 / 66)         /* 15 ms after a piece for the game: a place being loaded asks sooner, a stream (53 ms) later */

static void fill(Piece *p, u32 lba, FILE *f, FILE *patch) {
    const int who = f == own ? SDW_AHEAD : SDW_GAME;
    sd_begin(who);
    p->lba = lba;
    p->n = fseek(f, (long)lba * SECTOR, SEEK_SET) ? 0 : (u32)(fread(p->data, 1, sizeof p->data, f) / SECTOR);
    if (p->n) patch_sectors(patch, lba, p->n, p->data);
    sd_end(who);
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

static bool answered(void) { bool yes = answers == asks; __dmb(); return yes; }
static void ask(u32 lba) {
    piece[!now].lba = lba;
    piece[!now].n = 0;
    busy = true;
    asks++;
    __dmb();
    asked = true;
    LightEvent_Signal(&go);
}

/* a stream read from memory goes on after it, on the disc */
static void goes_on(u32 end) {
    if (busy && answered()) busy = false;    /* (what the stream before had asked) */
    if (!busy && !has(&piece[!now], end) && !has(&piece[now], end)) ask(end);
}

static const u8 *in_kept(u32 lba) {
    for (int i = 0; i < 2; i++) {
        u32 at = lba - kept[i].lba;
        if (at >= kept[i].there) continue;
        __dmb();
        if (i == 1) goes_on(kept[i].lba + kept[i].n);
        return kept[i].data + at * SECTOR;
    }
    return NULL;
}

/* Where streams began (music starts over there, ambience comes back): the first piece of the last few stays
 * in memory, and what follows it is read meanwhile. */
#define HEADS 12
#define NONE 0xFFFFFFFFu
static struct { u8 *data; u32 lba, n, last; } head[HEADS];
static u32 head_lba = NONE, head_turn;      /* the start of the one now beginning, to be kept once read */
static const u8 *in_heads(u32 lba) {
    for (int i = 0; i < HEADS; i++) {
        if (!head[i].n || lba - head[i].lba >= head[i].n) continue;
        head[i].last = ++head_turn;
        goes_on(head[i].lba + head[i].n);
        return head[i].data + (lba - head[i].lba) * SECTOR;
    }
    return NULL;
}
static void head_keep(const Piece *p, u32 lba) {
    int old = 0;
    for (int i = 1; i < HEADS; i++) if (head[i].last < head[old].last) old = i;
    head[old].n = 0;
    if (!head[old].data && !(head[old].data = malloc(PIECE * SECTOR))) return;
    const u32 n = p->n - (lba - p->lba);
    memcpy(head[old].data, p->data + (lba - p->lba) * SECTOR, n * SECTOR);
    head[old].lba = lba;
    head[old].n = n;
    head[old].last = ++head_turn;
}

static void reader_main(void *arg) {
    (void)arg;
    u64 last = 0;
    for (;;) {
        if (keeping) LightEvent_WaitTimeout(&go, 20000000); else LightEvent_WaitTimeout(&go, 50000000);
        if (quit) return;
        if (asked) {
            asked = false;
            __dmb();
            Piece *p = &piece[!now];
            fill(p, p->lba, own, own_patch);
            last = svcGetSystemTick();
            __dmb();
            answers++;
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
    else port_left_running = true;
    reader = NULL;
}

u32 disc_sectors_read;                      /* (for the log, as disc_kept_read) */
u32 disc_missed, disc_missed_lba;           /* the pieces the SD card had to be asked for in time, the last one */
/* (the event only shortens the wait: a wake-up is lost now and then on the console, and the game stood still for ever) */
static void settle(void) {
    while (busy) {
        if (answered()) busy = false;
        else LightEvent_WaitTimeout(&done, 2000000);
    }
}

/* is it in memory? If not it is asked for: a stream's sector may come a little later (cdrom.c) */
bool disc_ahead_ready(u32 lba) {
    if (!reader || quit || in_kept(lba) || in_heads(lba) || has(&piece[now], lba)) return true;
    if (busy && answered()) busy = false;
    if (busy) return false;
    if (has(&piece[!now], lba)) return true;
    disc_missed++;
    disc_missed_lba = lba;
    ask(lba);
    return false;
}

/* the drive's head moves there: the reading begins now, not when the first sector is due */
void disc_ahead_seek(u32 lba, bool stream) {
    head_lba = stream ? lba : NONE;
    disc_ahead_ready(lba);
}

int disc_ahead_read(FILE *disc, FILE *patch, u32 lba, u8 *buf) {
    const u8 *k = in_kept(lba);
    if (!k) k = in_heads(lba);
    if (!k && !has(&piece[now], lba)) {
        settle();
        if (has(&piece[!now], lba)) now = !now;
        else { disc_missed++; disc_missed_lba = lba; fill(&piece[now], lba, disc, patch); }
        if (!piece[now].n) return 0;
        if (reader && !quit) ask(piece[now].lba + piece[now].n);        /* the next one */
    }
    if (lba == head_lba) {
        if (!k) head_keep(&piece[now], lba);
        head_lba = NONE;
    }
    if (k) disc_kept_read++;
    memcpy(buf, k ? k : piece[now].data + (lba - piece[now].lba) * SECTOR, SECTOR);
    disc_sectors_read++;
    return 1;
}
