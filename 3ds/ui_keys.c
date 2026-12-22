/* A keyboard on the bottom screen while the game asks for a name: the farmer, the farm, the dog, the
 * horse, the baby, the animals.  It covers the page that was there, also before a game has begun.
 *
 * And a calendar while a new game asks for the birthday: the seasons as tabs, the days as keys.
 *
 * The game's own windows for these aren't drawn (g_names_below, runtime/names.c): the top screen keeps
 * the scene and the question.  So the buttons go over the keys here: the d-pad to the next key, X types
 * it, L the capitals, R the other letters; the rest (Circle, Start, Select, the calendar) is the game's.
 *
 * The game's thread looks at the naming screen and at the finger once a frame (keys_frame) and hands
 * the keys to runtime/names.c, which has the game's own routine do them; the buttons go on working.
 * The painter only draws (keys_paint).  Both make the same list of keys from the same few numbers. */
#include "psx_recomp.h"
#include "ui.h"

#define KEYS 48
enum { NAME = 1, NAME_RIGHT, SEASON, DAY, DATE_RIGHT };     /* what is asked */
#define asks_right(state) ((state) == NAME_RIGHT || (state) == DATE_RIGHT)
#define BEIGE WELL                      /* the ground: one colour, no picture */
#define H_BAR 51                        /* the name so far */
#define Y_ROW(r) (54 + (r) * 37)
#define H_KEY 35
#define SHIFT 0x9000                    /* besides names.c's NAME_ keys */
#define LAYER 0x9001
#define NO_KEY (-1)
typedef struct { s16 x, y, w, h; int key; char text[24]; } Key;

typedef struct {
    int state, what, held;              /* what is asked; names_shown's; the key under the finger */
    int season, day;                    /* the birthday; day -1: none yet */
    int layer;                          /* 0 the letters, 1 with accents, 2 the signs */
    int px, py;                         /* the buttons' place: in the key they are on */
    bool upper, mark, yes;              /* mark: that place is shown (not after a touch) */
    u16 name[9];
} View;
static View now;

static void add(Key *k, int *n, int x, int y, int w, int key, const char *text) {
    if (key == NO_KEY || *n >= KEYS) return;                /* (a letter the game's font hasn't) */
    k[*n].x = (s16)x; k[*n].y = (s16)y; k[*n].w = (s16)w; k[*n].h = H_KEY;
    k[*n].key = key;
    snprintf(k[(*n)++].text, sizeof k->text, "%s", text);
}
static void letters(Key *k, int *n, int x, int y, int w, const char *s) {       /* one key each */
    while (*s) {
        char one[4] = { 0 };
        int len = (*s & 0x80) ? 2 : 1;
        memcpy(one, s, (size_t)len);
        s += len;
        if (one[0] != '.') add(k, n, x, y, w, names_letter(one), one);          /* (. a gap) */
        x += w;
    }
}

static const char *const seasons[4] = { T(spring), T(summer), T(fall), T(winter) };
#define Y_TABS 15
#define Y_WEEK(r) (54 + (r) * 37)

static int date_layout(Key *k) {        /* seven days a row, as the game has them; the button beside the last two */
    int n = 0;
    for (int i = 0; i < 4; i++) add(k, &n, i * 80, Y_TABS, 80, NAME_SEASON + i, seasons[i]);
    for (int i = 0; i < 30; i++) {
        char t[4];
        snprintf(t, sizeof t, "%d", i + 1);
        int x = i % 7 * 320 / 7;
        add(k, &n, x, Y_WEEK(i / 7), (i % 7 + 1) * 320 / 7 - x, NAME_DAY + i, t);
    }
    add(k, &n, 2 * 320 / 7, Y_WEEK(4), 320 - 2 * 320 / 7, NAME_DONE, T(kb_done));
    return n;
}

static int keys_layout(const View *v, Key *k) {
    int n = 0;
    if (v->state == SEASON || v->state == DAY) return date_layout(k);
    if (asks_right(v->state)) {
        add(k, &n, 16, 150, 136, NAME_AGAIN, T(kb_no));
        add(k, &n, 168, 150, 136, NAME_OK, T(kb_yes));
        k[0].h = k[1].h = 60;
        return n;
    }
    letters(k, &n, 0, Y_ROW(0), 32, "1234567890");
    if (v->layer == 2) {
        for (int i = 0; i < NAME_SIGNS; i++) add(k, &n, (i < 20 ? 0 : 48) + i % 10 * 32, Y_ROW(1 + i / 10), 32, names_sign(i), "");
    } else if (v->layer) {
        letters(k, &n, 0, Y_ROW(1), 80, v->upper ? "Á.ÂÃ" : "áàâã");            /* (the font has no À) */
        letters(k, &n, 0, Y_ROW(2), 80, v->upper ? "ÉÊÍÓ" : "éêíó");
        letters(k, &n, 48, Y_ROW(3), 56, v->upper ? "ÔÕÚÇ" : "ôõúç");
    } else {
        letters(k, &n, 0, Y_ROW(1), 32, v->upper ? "QWERTYUIOP" : "qwertyuiop");
        if (GAME_PT) letters(k, &n, 0, Y_ROW(2), 32, v->upper ? "ASDFGHJKLÇ" : "asdfghjklç");
        else letters(k, &n, 16, Y_ROW(2), 32, v->upper ? "ASDFGHJKL" : "asdfghjkl");
        letters(k, &n, 48, Y_ROW(3), 32, v->upper ? "ZXCVBNM" : "zxcvbnm");
    }
    add(k, &n, 0, Y_ROW(3), 48, SHIFT, "");
    add(k, &n, 272, Y_ROW(3), 48, NAME_ERASE, "");
    int x;
    add(k, &n, 0, Y_ROW(4), 52, LAYER, v->layer == 2 ? "abc" : v->layer || !GAME_PT ? "?!&" : "áãé");
    x = 52;
    if (g_cfg.randomnames) { add(k, &n, x, Y_ROW(4), 68, NAME_SUGGEST, T(kb_suggest)); x += 68; }
    add(k, &n, x, Y_ROW(4), 240 - x, NAME_SPACE, T(kb_space));
    add(k, &n, 240, Y_ROW(4), 80, NAME_DONE, T(kb_done));
    return n;
}

static int key_at(const View *v, int x, int y) {
    Key k[KEYS];
    int n = keys_layout(v, k);
    for (int i = 0; i < n; i++)
        if (x >= k[i].x && x < k[i].x + k[i].w && y >= k[i].y && y < k[i].y + k[i].h + 2) return k[i].key;
    return NO_KEY;
}

static int length(const u16 *name) { int n = 0; while (n < 8 && name[n] != 0xFFFF) n++; return n; }

/* let go on a key: the finger may slide to the right one first */
static void typed(int key) {
    if (key == SHIFT) now.upper = !now.upper;
    else if (key == LAYER) now.layer = now.layer == 2 ? 0 : now.layer || !GAME_PT ? 2 : 1;
    else if (key != NO_KEY) {
        names_touch(key);
        if (key < 0x8000) now.layer = 0;
    }
}

/* ------------------------------------------------------------------ the buttons */
static int row_key(const Key *k, int n, int y, int x) {     /* in the row at y, the one at x or nearest to it */
    int best = -1, d = 0;
    for (int i = 0; i < n; i++) {
        if (k[i].y != y) continue;
        int e = x < k[i].x ? k[i].x - x : x >= k[i].x + k[i].w ? x - k[i].x - k[i].w + 1 : 0;
        if (best < 0 || e < d) { best = i; d = e; }
    }
    return best;
}
static int marked(const View *v, const Key *k, int n) {
    int y = k[0].y;
    for (int i = 0; i < n; i++) if (abs(k[i].y + H_KEY / 2 - v->py) < abs(y + H_KEY / 2 - v->py)) y = k[i].y;
    return row_key(k, n, y, v->px);
}
static void move(int dx, int dy) {      /* round at the ends, as the game's own cursor goes */
    Key k[KEYS];
    int n = keys_layout(&now, k), at = marked(&now, k, n), to = -1, end = at;
    for (int i = 0; i < n; i++) {
        if (dx ? k[i].y != k[at].y : k[i].y == k[at].y) continue;
        int s = dx ? dx * (k[i].x - k[at].x) : dy * (k[i].y - k[at].y);       /* how far on */
        if (s > 0 && (to < 0 || s < (dx ? dx * (k[to].x - k[at].x) : dy * (k[to].y - k[at].y)))) to = i;
        if (s < (dx ? dx * (k[end].x - k[at].x) : dy * (k[end].y - k[at].y))) end = i;
    }
    if (to < 0) to = end;
    if (dy) to = row_key(k, n, k[to].y, now.px);            /* (px stays: up and down again is the same key) */
    else now.px = k[to].x + k[to].w / 2;
    now.py = k[to].y + H_KEY / 2;
}

/* the naming screen is about to read the buttons (80023DBC): those for the keys are taken here */
#define PAD_AT 0x8005E3A8u              /* -> +0 held, repeating; +8 newly pressed */
void __real_names_buttons(CPU *c);
void __wrap_names_buttons(CPU *c) {
    u32 pad = MEM_R32(PAD_AT), dirs = MEM_R32(pad) & 0xF000, press = MEM_R32(pad + 8);
    if (now.state == NAME && names_minding() && (dirs || press & 0x4F)) {
        MEM_W32(pad, MEM_R32(pad) & ~0xF000u);
        MEM_W32(pad + 8, press & ~0xF04Fu);
        if (!now.mark) now.mark = true;                     /* (it was out of sight: only shown) */
        else if (dirs) move(dirs & 0x2000 ? 1 : dirs & 0x8000 ? -1 : 0, dirs & 0xA000 ? 0 : dirs & 0x4000 ? 1 : -1);
        else if (press & 0x40) {
            Key k[KEYS];
            int n = keys_layout(&now, k);
            typed(k[marked(&now, k, n)].key);
        } else typed(press & 0x5 ? SHIFT : LAYER);
        if (dirs || press & 0xF) between_call(c, 0x8001FABCu, 5, 0);
        ui_changed();
    }
    __real_names_buttons(c);
}

/* once a frame; true: the finger is not for the pages */
bool keys_frame(bool held, int x, int y) {
    static bool was, lift;              /* lift: that touch began before, or on another screen */
    static int since;
    View before = now;
    u16 name[9];
    memset(name, 0xFF, sizeof name);
    int what = 0, st = names_shown(name, &what), season = 0, day = -1;
    if (!st && (st = names_date(&season, &day)) != 0) st += SEASON - 1;
    if (st != now.state) {
        now.state = st;
        now.layer = 0;
        if (st == NAME && before.state != NAME_RIGHT) { now.px = 16; now.py = Y_ROW(1) + H_KEY / 2; now.mark = true; }
        now.held = NO_KEY;
        lift = held;
        was = false;
        if (st) LOGI("keyboard: %d, name %d", st, what);
    }
    now.what = what;
    now.season = season;
    now.day = day;
    now.yes = asks_right(st) && names_yes(st == DATE_RIGHT);
    if (st == NAME && (memcmp(name, now.name, sizeof name) || before.state != NAME)) {       /* a capital first, and after a space */
        int n = length(name);
        now.upper = !n || name[n - 1] == NAME_SPACE;
        memcpy(now.name, name, sizeof name);
    }
    if (!held) lift = false;
    if (st && !lift) {
        if (held) {
            now.mark = false;
            int key = key_at(&now, x, y);
            since = was && key == now.held ? since + 1 : 0;
            now.held = key;
            if (key == NAME_ERASE && since >= 24 && since % 6 == 0 && length(now.name)) names_touch(key);
        } else if (was) {
            if (now.held != NAME_ERASE || since < 24) typed(now.held);
            now.held = NO_KEY;
        }
        was = held;
    }
    if (memcmp(&before, &now, sizeof now)) ui_changed();
    return st || lift;
}

/* ------------------------------------------------------------------ the painter's side */
static void draw_shift(int x, int y, u16 c, bool full) {
    for (int i = 0; i < 9; i++) draw_rect(x - i, y + i, 2 * i + 1, 1, c);
    draw_rect(x - 4, y + 9, 9, 8, c);
    if (full) return;
    for (int i = 0; i < 6; i++) draw_rect(x - i, y + 2 + i, 2 * i + 1, 1, PALE);
    draw_rect(x - 2, y + 7, 5, 8, PALE);
}
static void draw_rub(int x, int y, u16 c) {                 /* an arrow to the left */
    for (int i = 0; i < 9; i++) draw_rect(x + i, y + 8 - i, 1, 2 * i + 1, c);
    draw_rect(x + 9, y + 5, 13, 7, c);
}

static void draw_name(const u16 *name, int y, bool typing) {        /* eight places, the next one marked */
    int n = length(name);
    for (int i = 0; i < 8; i++) {
        char t[8];
        int x = 48 + i * 28;
        draw_well(x, y, 26, 34, i < n ? PALE : WELL);
        if (typing && i == n) draw_rect(x + 5, y + 28, 16, 3, CURSOR);
        if (i >= n || name[i] == NAME_SPACE) continue;
        if (ui_plain(name + i, 1, t, sizeof t)) art_text(x + 14, y + 7, 2, CENTER, INK, 0, t);
        else art_sign(x + 5, y + 6, 2, INK, name[i]);
    }
}

static void date_paint(const View *v, const Key *k, int n) {
    art_text(160, 2, 1, CENTER, INK, 300, T(kb_birthday));
    for (int i = 0; i < n; i++) {
        const Key *b = &k[i];
        int x = b->x + 1, w = b->w - 2, cx = b->x + b->w / 2;
        bool tab = b->key >= NAME_SEASON && b->key < NAME_SEASON + 4, on = tab ? b->key - NAME_SEASON == v->season : b->key - NAME_DAY == v->day;
        bool fill = b->key == v->held || (on && !tab);
        draw_window(x, b->y, w, b->h);
        if (on && tab) draw_rect(x + 1, b->y + 1, w - 3, b->h - 3, PALE);
        if (fill) draw_rect(x + 1, b->y + 1, w - 3, b->h - 3, CURSOR);
        u16 ink = fill ? PALE : b->key == NAME_DONE ? v->state == DAY ? GREEN : SHUT : INK;
        if (tab) {
            art_season(cx - 6, b->y + 5, b->key - NAME_SEASON);
            art_text(cx, b->y + 19, 1, CENTER, ink, w - 4, b->text);
            if (on) draw_frame(x, b->y, w, b->h, 2, CURSOR);
        } else art_text(cx + 1, b->y + 8, 2, CENTER, ink, w - 2, b->text);
    }
}

bool keys_paint(void) {
    static const char *const whose[6] = { T(kb_farmer), T(kb_farm), T(kb_dog), T(kb_horse), T(kb_baby), T(kb_animal) };
    View v = now;
    if (!v.state) return false;
    Key k[KEYS];
    int n = keys_layout(&v, k), mark = asks_right(v.state) ? v.yes : v.mark ? marked(&v, k, n) : -1;      /* (yes is the second) */
    draw_rect(0, 0, 320, 240, BEIGE);
    if (v.state == SEASON || v.state == DAY) { date_paint(&v, k, n); return true; }
    if (asks_right(v.state)) {
        char t[48];
        draw_window(8, 24, 304, 104);
        art_text(160, 34, 1, CENTER, SOFT, 290, v.state == DATE_RIGHT ? T(kb_birthday) : whose[v.what]);
        if (v.state == DATE_RIGHT) {
            snprintf(t, sizeof t, T(kb_date), v.day + 1, seasons[v.season]);
            art_text(160, 62, 2, CENTER, INK, 290, t);
        } else draw_name(v.name, 56, false);
        art_text(160, 104, 1, CENTER, INK, 290, v.state == DATE_RIGHT ? T(kb_dateright) : T(kb_right));
    } else {
        draw_window(0, 0, 320, H_BAR);
        art_text(160, 2, 1, CENTER, SOFT, 300, whose[v.what]);
        draw_name(v.name, 15, true);
    }
    for (int i = 0; i < n; i++) {
        const Key *b = &k[i];
        bool down = b->key == v.held;
        int x = b->x + 1, w = b->w - 2, cx = b->x + b->w / 2, cy = b->y + b->h / 2;
        draw_window(x, b->y, w, b->h);
        if (down) draw_rect(x + 1, b->y + 1, w - 3, b->h - 3, CURSOR);
        u16 ink = down ? PALE : b->key == NAME_DONE || b->key == NAME_OK ? v.state == DATE_RIGHT || length(v.name) ? GREEN : SHUT : b->key == NAME_AGAIN ? RED : INK;
        if (b->key == SHIFT) draw_shift(cx, cy - 8, ink, v.upper);
        else if (b->key == NAME_ERASE) draw_rub(cx - 11, cy - 8, ink);
        else if (b->key < 0x8000 && !b->text[0]) art_sign(cx - 8, cy - 11, 2, ink, b->key);
        else if (b->key < 0x8000 && b->key != NAME_SPACE) art_text(cx + 1, cy - 9, 2, CENTER, ink, 0, b->text);
        else if (asks_right(v.state)) art_text(cx, cy - 10, 2, CENTER, ink, w - 6, b->text);
        else art_text(cx, cy - 5, 1, CENTER, ink, w - 4, b->text);
        if (i == mark) draw_frame(x, b->y, w, b->h, 3, CURSOR);
    }
    return true;
}
