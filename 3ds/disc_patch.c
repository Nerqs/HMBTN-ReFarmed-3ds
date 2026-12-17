/* A translated game without a second copy of the whole disc: texto-<language>.dat (build.py --3ds
 * --lang) has only the disc's sectors that the translation changes, read in place of the player's own.
 *
 * "HMBTNTX1", how many (uint32_t), their numbers in order (uint32_t each), then the sectors, 2352 bytes each. */
#include <stdlib.h>
#include "port.h"
#include "psx_recomp.h"
#include "disc_patch.h"

static uint32_t *numbers, n_sectors;

FILE *patch_open(void) {
    static bool known;
    char path[64];
    uint32_t n;
    char magic[8];
    if (!g_game_lang || (known && !numbers)) return NULL;
    snprintf(path, sizeof path, DATA_DIR "texto-%s.dat", GAME_LANG_CODE);
    FILE *f = fopen(path, "rb");
    if (known) return f;
    if (f && fread(magic, 1, 8, f) == 8 && !memcmp(magic, "HMBTNTX1", 8) && fread(&n, 4, 1, f) == 1 && n && n < 400000) {
        uint32_t *list = malloc(n * 4);
        fseek(f, 0, SEEK_END);
        bool whole = ftell(f) == (long)(12 + n * (4 + 2352));
        fseek(f, 12, SEEK_SET);
        if (list && whole && fread(list, 4, n, f) == n) { n_sectors = n; numbers = list; }
        else { free(list); LOGE("%s is not complete: copy it again", path); }
    } else LOGW("no %s", path);
    known = true;
    if (f && !numbers) { fclose(f); f = NULL; }
    return f;
}

/* buf has the disc's n sectors from lba on: the changed ones among them are read over it */
void patch_sectors(FILE *f, uint32_t lba, uint32_t n, uint8_t *buf) {
    if (!f || !n_sectors) return;
    uint32_t lo = 0, hi = n_sectors;
    while (lo < hi) { uint32_t m = (lo + hi) / 2; if (numbers[m] < lba) lo = m + 1; else hi = m; }
    while (lo < n_sectors && numbers[lo] < lba + n) {
        uint32_t run = 1, at = numbers[lo] - lba;
        while (lo + run < n_sectors && numbers[lo + run] == numbers[lo] + run && at + run < n) run++;
        fseek(f, (long)(12 + n_sectors * 4 + lo * 2352), SEEK_SET);
        if (fread(buf + at * 2352, 2352, run, f) != run) LOGE("cannot read the translation at %lu", (unsigned long)numbers[lo]);
        lo += run;
    }
}
