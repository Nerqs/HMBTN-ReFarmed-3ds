/* 12:00 and 18:00: the villagers change place, and the game stands still while it reads the pictures of who is
 * about in that part of the day (800C3D70 -> 800BD6A8: one file of A_FILE.BIN, 100 to 150 KB) and unpacks them
 * to VRAM: 25 pictures late, a third of it the disc drive's own waits, the rest the unpacking (80017300, a line
 * at a time, each one a LoadImage).  Here, only in that moment:
 *   - the file is in memory by then (disc_ahead_keep, asked 20 minutes of the game before);
 *   - the drive answers at once (cd_hurried), and the 3 pictures the game waits for its motor are not waited;
 *   - the pictures are unpacked by the code below, in no game time: the same bytes, a picture in one transfer.
 * The game's code does all the rest; what ends up in the RAM and the VRAM is the same. */
#include "port.h"
#include "psx_recomp.h"
#include "disc_patch.h"

#define TIME 0x80070D02u                            /* minutes since midnight */
#define WEEKDAY 0x80070CF6u
#define MARKS 0x80070C88u                           /* 10: the villagers' pictures are not read (a festival) */
#define FILES 0x80122810u                           /* where each file of A_FILE.BIN begins, in bytes */
#define FIRST_FILE 14                               /* three for each day of the week: from 6:00, 12:00, 18:00 */
#define A_FILE_LBA 0x8005E430u
#define AMBIENCE_LBA 73505u                         /* STR/04.XA: the place's sounds, which the reading stops and the game starts again */
#define LINE 0x8005EE28u                            /* the game's room for one line */

static bool now_on;

void __real_oGF_FARM_800C3D70(CPU *c);
void __wrap_oGF_FARM_800C3D70(CPU *c) {
    int m = (int16_t)MEM_R16(TIME);
    if ((m >= 700 && m < 720) || (m >= 1060 && m < 1080)) {
        u32 day = MEM_R16(WEEKDAY), at = FILES + (FIRST_FILE + day * 3 + (m < 720 ? 1 : 2)) * 4;
        if (day < 7 && !(MEM_R32(MARKS) & 0x10)) {
            u32 from = MEM_R32(at), size = MEM_R32(at + 4) - from;
            if (disc_ahead_keep(0, from / 2048 + MEM_R32(A_FILE_LBA), size / 2048)) disc_ahead_keep(1, AMBIENCE_LBA, 16);
        }
    }
    if (m != 720 && m != 1080) { __real_oGF_FARM_800C3D70(c); return; }
    extern u32 disc_sectors_read, disc_kept_read;
    u32 all = disc_sectors_read, kept = disc_kept_read, f = (u32)frame_count();
    u64 t = svcGetSystemTick();
    now_on = true;
    cd_hurried = g_cfg.fast_cd > 1;
    __real_oGF_FARM_800C3D70(c);
    now_on = cd_hurried = false;
    if (disc_sectors_read - all > 20)
        LOGI("%d:00, the villagers' pictures: %lu ms, %lu pictures late, %lu sectors, %lu of them from memory", m / 60, (unsigned long)((svcGetSystemTick() - t) / CPU_TICKS_PER_MSEC),
             (unsigned long)((u32)frame_count() - f), (unsigned long)(disc_sectors_read - all), (unsigned long)(disc_kept_read - kept));
}

/* VSync: the 3 pictures after the drive's speed is set (80014BCC) */
void __real_f_80032B84(CPU *c);
void __wrap_f_80032B84(CPU *c) {
    if (cd_hurried && c->r[4] == 3) c->r[4] = 1;    /* (1: it returns at once) */
    __real_f_80032B84(c);
}

/* ------------------------------------------------------------------ 80017300: a list of packed pictures */
#define B(a) g_ram[(a) & 0x1FFFFF]
#define H(a) (B(a) | B((a) + 1) << 8)
#define MOST 65536u                                 /* halfwords of one picture */
typedef struct { u32 size, flags, x, y, w, h; } Pic;

static Pic head(u32 a) {
    return (Pic) { (u32)H(a) | (u32)B(a + 2) << 16, B(a + 3), (u32)H(a + 4), (u32)H(a + 6), (u32)H(a + 8), (u32)H(a + 10) };
}
static u32 after(u32 a, const Pic *p) { return a + 12 + ((p->size + 3) & ~3u); }

/* runs: n < 0, -n bytes as they are; else a byte n times (0 counts as once) */
typedef struct { u32 at; int8_t left; bool same; u8 byte; } Runs;
static inline u8 next_byte(Runs *r) {
    if (r->left <= 0) {
        r->left = (int8_t)B(r->at++);
        if (r->left < 0) { r->same = false; r->left = (int8_t)-r->left; }
        else { r->same = true; r->byte = B(r->at++); }
    }
    r->left = (int8_t)(r->left - 1);
    return r->same ? r->byte : B(r->at++);
}

static void unpack(u32 a, const Pic *p) {
    static u16 pic[MOST + 2];
    u8 *line = &B(LINE);                            /* (left as the game leaves it) */
    Runs r = { .at = a + 12 };
    if ((p->flags & 0xC) && (p->flags & 8)) {       /* by columns, the low bytes of one and then its high ones */
        for (u32 x = 0; x < p->w; x++) {
            for (u32 i = 0; i < 2; i++) for (u32 y = 0; y < p->h; y++) line[y * 2 + i] = next_byte(&r);
            for (u32 y = 0; y < p->h; y++) memcpy(&pic[y * p->w + x], line + y * 2, 2);
        }
    } else for (u32 y = 0; y < p->h; y++) {
        if (p->flags & 0xC) for (u32 i = 0; i < p->w * 2; i++) line[i] = B(r.at++);
        else for (u32 i = 0; i < p->w * 2; i++) line[i] = next_byte(&r);
        memcpy(&pic[y * p->w], line, p->w * 2);
    }
    u32 n = p->w * p->h;
    pic[n] = 0;
    uint32_t load[4] = { 0x01000000, 0xA0000000, p->y << 16 | p->x, p->h << 16 | p->w };
    gpu_dma_write(load, 4);
    gpu_dma_write((const uint32_t *)(const void *)pic, (int)((n + 1) / 2));
}

void __real_f_8001719C(CPU *c);
void __wrap_f_8001719C(CPU *c) {
    u32 list = c->r[4], a = list + 4, n = (u32)H(list + 2);
    bool known = now_on && B(list) == 0x0D && g_game_lang != 5;     /* (5 Japanese: its font goes elsewhere) */
    for (u32 i = 0; known && i < n; i++) {
        Pic p = head(a);
        known = p.w && p.h && p.w <= 1024 && p.h <= 512 && p.x + p.w <= 1024 && p.y + p.h <= 512 && p.w * p.h <= MOST;
        a = after(a, &p);
    }
    if (!known) { __real_f_8001719C(c); return; }
    a = list + 4;
    for (u32 i = 0; i < n; i++) { Pic p = head(a); unpack(a, &p); a = after(a, &p); }
}
