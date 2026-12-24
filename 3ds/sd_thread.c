/* What is written to the SD card while the game runs, by threads of their own: a write takes 5 to 50 ms,
 * and on the game's thread that was one or more pictures lost.
 *
 * The log and the speed meter's lines (perf.csv) wait in memory and go to their files about once a second.
 * Nobody waits to put a line there: each one reserves its room with one atomic step, and when there is no
 * room the line is dropped and counted.  sd_flush() writes what waits at once: closing, errors, a freeze.
 *
 * A save state's file (runtime/savestate.c) goes in pieces with a breath in between, so that the disc's
 * reads and the log get their turn on the card, and the bottom screen's painter goes on drawing. */
#include "port.h"
#include <sys/stat.h>
#include <unistd.h>

volatile u32 sd_since[SDW_COUNT], sd_longest[SDW_COUNT];
void sd_begin(int who) { sd_since[who] = (u32)osGetTime() | 1; }
void sd_end(int who) {
    u32 took = (u32)osGetTime() - sd_since[who];
    if ((s32)took > 0 && took > sd_longest[who]) sd_longest[who] = took;
    sd_since[who] = 0;
}

/* The console's FAT driver looks for free room from the card's start on when it lost its place (the power was cut), and on a big,
 * full card that is 10 MB of table: every file access of every thread waits, 12 s and more.  So nothing asks for room as the
 * game runs: the files are there with their room, and are written over in place.
 *
 * A file written over from its start on (path must be a file of ours). */
FILE *sd_open_over(const char *path) {
    FILE *f = fopen(path, "r+b");
    return f ? f : fopen(path, "wb");
}
/* ... a log: at least that long, and zeros after what is written */
FILE *sd_open_log(const char *path, long room) {
    FILE *f = sd_open_over(path);
    if (!f) return NULL;
    static u8 none[16384];
    fseek(f, 0, SEEK_END);
    if (ftell(f) > room) room = ftell(f);
    fseek(f, 0, SEEK_SET);
    for (long at = 0; at < room; at += (long)sizeof none) if (fwrite(none, 1, sizeof none, f) != sizeof none) break;
    fflush(f);
    fseek(f, 0, SEEK_SET);
    return f;
}
/* The file that takes path's place is written in tmp: the one before (old) is used for it, with its room */
FILE *sd_open_next(const char *path, const char *tmp, const char *old) {
    struct stat a;
    if (stat(tmp, &a)) {
        char spare[1220];
        snprintf(spare, sizeof spare, "%s.spare", path);
        if (!stat(path, &a) && !stat(old, &a)) rename(old, tmp);
        else if (!stat(spare, &a)) rename(spare, tmp);
    }
    return sd_open_over(tmp);
}
/* ... and then: path is old from now on, tmp is path */
bool sd_swap(const char *path, const char *tmp, const char *old) {
    struct stat a;
    const bool was = !stat(path, &a);
    if (was) {
        if (!stat(old, &a)) remove(old);
        if (rename(path, old)) return false;
    }
    if (!rename(tmp, path)) return true;
    if (was) rename(old, path);
    return false;
}
/* the room for the next state of each slot and the next memory card, once, before it is needed */
static bool room_file(const char *tmp, long size) {       /* false: the card takes too long over it */
    const u32 t = (u32)osGetTime();
    FILE *f = fopen(tmp, "wb");
    if (!f) return true;
    if (ftruncate(fileno(f), size)) LOGW("SD card: no room for %s", tmp);
    static const u8 none[512];
    fwrite(none, 1, sizeof none, f);                  /* (what lay there before is not taken for a card or a state) */
    fclose(f);
    const u32 took = (u32)osGetTime() - t;
    LOGI("SD card: room for %s in %lu ms", tmp, (unsigned long)took);
    return took < 3000;
}
/* path's next one, and the one after that while there is no path yet (there is no old one to take the room of) */
static bool make_room(const char *path, long size) {
    char tmp[300], old[300], spare[300];
    struct stat a;
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    snprintf(old, sizeof old, "%s.old", path);
    snprintf(spare, sizeof spare, "%s.spare", path);
    const bool has = !stat(path, &a), has_old = !stat(old, &a);
    if (stat(tmp, &a) && !has_old && !room_file(tmp, size)) return false;
    return has || has_old || !stat(spare, &a) || room_file(spare, size);
}
static void prepare(void) {
    u32 t = (u32)osGetTime();
    if (!make_room(DATA_DIR "saves/card1.mcd", 0x20000)) return;
    if (!make_room(DATA_DIR "saves/gostos.dat", 65536)) return;
    mkdir(DATA_DIR "states", 0777);
    for (int i = 1; i <= 4; i++) {
        char p[200];
        snprintf(p, sizeof p, DATA_DIR "states/slot%d.state", i);
        if (!make_room(p, 4 << 20)) return;         /* (the rest at another start, or when it is needed) */
    }
    LOGI("SD card: files ready in %lu ms", (unsigned long)((u32)osGetTime() - t));
}

void sd_card_begins(void) { sd_begin(SDW_CARD); }
void sd_card_ends(void) { sd_end(SDW_CARD); }

/* ------------------------------------------------------------------ the lines */
#define ROOM 8192u                                  /* words: 32 KB */
#define LONGEST 2200
static u32 ring[ROOM];                              /* a head (bit 31, the file, the length), then the text; 0: nothing (yet) */
static u32 w_pos, r_pos, lost;
static volatile bool wanted;                        /* a line of the log: not left waiting for long */
static FILE *out[2];
static LightLock lock;                              /* whoever empties the ring; never taken to put a line there */
static LightEvent stop;
static volatile bool closing;
static Thread writer;

void sd_line(int to, const char *text, int n) {
    if (n <= 0) return;
    if (n > LONGEST) n = LONGEST;
    u32 words = 1 + ((u32)n + 3) / 4, at = __atomic_load_n(&w_pos, __ATOMIC_RELAXED);
    do {
        if (at + words - __atomic_load_n(&r_pos, __ATOMIC_ACQUIRE) > ROOM) { __atomic_fetch_add(&lost, 1, __ATOMIC_RELAXED); return; }
    } while (!__atomic_compare_exchange_n(&w_pos, &at, at + words, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED));
    for (u32 i = 1; i < words; i++) {
        u32 v = 0, left = (u32)n - (i - 1) * 4;
        memcpy(&v, text + (i - 1) * 4, left < 4 ? left : 4);
        ring[(at + i) % ROOM] = v;
    }
    __atomic_store_n(&ring[at % ROOM], 1u << 31 | (u32)to << 16 | (u32)n, __ATOMIC_RELEASE);
    if (to == SD_LOG) wanted = true;
    if (writer && at + words - r_pos > ROOM / 2) { wanted = true; LightEvent_Signal(&stop); }       /* many at once: written now */
}

static void empty(void) {
    static u32 text[LONGEST / 4 + 1];
    bool wrote[2] = { false, false };
    wanted = false;
    for (;;) {
        u32 at = r_pos, head = __atomic_load_n(&ring[at % ROOM], __ATOMIC_ACQUIRE);
        if (!head) break;
        u32 n = head & 0xFFFF, to = head >> 16 & 1, words = 1 + (n + 3) / 4;
        for (u32 i = 1; i < words; i++) text[i - 1] = ring[(at + i) % ROOM];
        for (u32 i = 0; i < words; i++) ring[(at + i) % ROOM] = 0;      /* (the next heads may be anywhere) */
        __atomic_store_n(&r_pos, at + words, __ATOMIC_RELEASE);
        if (out[to]) { sd_begin(SDW_LOG); fwrite(text, 1, n, out[to]); sd_end(SDW_LOG); wrote[to] = true; }
    }
    u32 gone = __atomic_exchange_n(&lost, 0, __ATOMIC_RELAXED);
    if (gone && out[SD_LOG]) { fprintf(out[SD_LOG], "[WARN] %lu lines dropped: the SD card was too slow\n", (unsigned long)gone); wrote[SD_LOG] = true; }
    for (int i = 0; i < 2; i++) if (wrote[i]) { sd_begin(SDW_LOG); fflush(out[i]); sd_end(SDW_LOG); }
}

/* the writer may hang on the card (a freeze): not waited for longer than that */
static bool take(int ms) {
    if (!writer) return true;                       /* (nobody else empties it) */
    for (; LightLock_TryLock(&lock); ms -= 5) { if (ms <= 0) return false; svcSleepThread(5000000); }
    return true;
}
static void give(void) { if (writer) LightLock_Unlock(&lock); }

void sd_flush(void) { if (take(500)) { empty(); give(); } }

/* the file the lines go to; NULL: what waits is written and the file closed */
void sd_file(int to, FILE *f) {
    if (!take(1000)) return;
    if (!f) { empty(); if (out[to]) fclose(out[to]); }
    out[to] = f;
    give();
}

static void writer_main(void *arg) {
    (void)arg;
    int quiet = 0;
    prepare();
    while (!closing) {
        LightEvent_WaitTimeout(&stop, 1000000000);
        if (!wanted && ++quiet < 5) continue;       /* only the speed meter's lines: every 5 seconds */
        quiet = 0;
        LightLock_Lock(&lock);
        empty();
        LightLock_Unlock(&lock);
    }
}

/* ------------------------------------------------------------------ a save state's file */
static LightEvent made;
static volatile bool finishing, given_up;           /* the program closes: no more pauses; no more time */
static Thread keeper;
static u32 snap_ticks, piece_most, pieces;              /* piece_most: ms */
static u64 snap_start;

/* the game's side: from the threads' standstill until the machine is copied */
void sd_state_snap(bool begins) {
    if (begins) snap_start = svcGetSystemTick();
    else snap_ticks = (u32)(svcGetSystemTick() - snap_start);
}

/* savestate.c: one piece of the file; 0: it can't be written */
int sd_state_piece(FILE *f, const void *p, size_t n) {
    if (given_up) return 0;
    u32 t = (u32)osGetTime();
    sd_begin(SDW_STATE);
    bool ok = fwrite(p, 1, n, f) == n;
    sd_end(SDW_STATE);
    u32 d = (u32)osGetTime() - t;
    if (d > piece_most) piece_most = d;
    pieces++;
    if (!finishing) svcSleepThread(3000000);
    return ok;
}

static void write_state_file(void) {
    piece_most = pieces = 0;
    u32 snap = snap_ticks;
    u64 t = svcGetSystemTick();
    if (!savestate_write_now()) return;
    LOGI("save state: copied in %lu ms, file %lu ms, %lu pieces, the longest %lu ms", (unsigned long)(snap / CPU_TICKS_PER_MSEC),
         (unsigned long)((svcGetSystemTick() - t) / CPU_TICKS_PER_MSEC), (unsigned long)pieces, (unsigned long)piece_most);
}

static void keeper_main(void *arg) {
    (void)arg;
    while (!finishing) {
        LightEvent_WaitTimeout(&made, 500000000);          /* (a lost wake-up: found by itself) */
        write_state_file();
    }
}

void sd_state_made(void) {
    if (keeper) LightEvent_Signal(&made); else write_state_file();
}

/* ------------------------------------------------------------------ start / end */
void sd_start(void) {
    LightLock_Init(&lock);
    LightEvent_Init(&stop, RESET_ONESHOT);
    LightEvent_Init(&made, RESET_ONESHOT);
    /* core 2, after the painter (38) */
    writer = threadCreate(writer_main, NULL, 32 * 1024, 0x39, 2, false);
    if (!writer) writer = threadCreate(writer_main, NULL, 32 * 1024, 0x39, 0, false);
    keeper = threadCreate(keeper_main, NULL, 32 * 1024, 0x3A, 2, false);
    if (!keeper) keeper = threadCreate(keeper_main, NULL, 32 * 1024, 0x3A, 0, false);
}

/* a state being written is finished if the card is quick enough; else it is dropped and the slot keeps the old one */
void sd_state_stop(void) {
    if (!keeper) return;
    finishing = true;
    LightEvent_Signal(&made);
    if (R_FAILED(threadJoin(keeper, 1500000000))) {
        given_up = true;
        if (R_FAILED(threadJoin(keeper, 400000000))) { port_left_running = true; return; }
    }
    threadFree(keeper);
    keeper = NULL;
}

void sd_stop(void) {
    if (!writer) return;
    closing = true;
    LightEvent_Signal(&stop);
    if (R_FAILED(threadJoin(writer, 1000000000))) { port_left_running = true; return; }
    threadFree(writer);
    writer = NULL;
    sd_flush();
}
