/* The tool chest, the cabinet, the fridge and the shipping bin's list by touch: while the game's own
 * storage menu is up its picture is on the bottom screen, as the notebook's (ui.c), and the top one
 * stays as it was, darkened.
 *
 * The menu (800F787C, each frame; its kind the word 80126E40: 0 the tool chest, 1 the cabinet and the
 * bin, 2 the fridge; anything else: not up) does everything itself. A touch only puts its cursor on a
 * place (80126E44, its page 80126E4A) and presses the button it is about to read (800F7AA0), when it
 * takes buttons (800226B0), no thing's text is up (80126E4E) and the player pressed none: X picks up
 * and puts down, Circle lets go or leaves, Triangle tells about a thing, Select tidies, L1 / R1 turn
 * the page. What it refuses, piles, and how many of a pile (pileamount, runtime/fixes.c) stay its own. */
#include "psx_recomp.h"
#include "ui.h"

#define KIND 0x80126E40u
#define CURSOR_AT 0x80126E44u              /* halfwords: the cursor's place, */
#define HELD_AT 0x80126E48u                /* the place held (255 none), */
#define PAGE_AT 0x80126E4Au                /* the page shown, */
#define HELD_PAGE 0x80126E4Cu           /* the held one's, */
#define SHOWING 0x80126E4Eu             /* 255: no thing's text */
#define PLACES 0x80126E54u              /* x, y: 16 bytes a place: 0 the hands, 1-8 the rucksack, 9-16 the page */
#define PLACE_AT 0x800F82FCu            /* (place, page): its 6 bytes */
#define TEXT_STATE 0x8005E5B4u
#define TEXT_ID 0x8005E5A8u             /* 941-943: the help on the buttons, one a kind of menu */
#define THE_PAD 0x8005E3A8u             /* -> +0 the directions and L / R, +8 newly pressed */
#define FLAGS 0x8006C844u
#define IN_MENU 0x08000000u
#define BAG_LEVEL 0x80071A1Eu
#define B_LOOK 0x10u
#define B_CIRCLE 0x20u
#define B_X 0x40u
#define B_TIDY 0x100u
#define D_BACK 4u
#define D_ON 8u
#define D_UP 0x1000u
#define D_DOWN 0x4000u
#define PS1_X 0x4000u                   /* Cross in ui_buttons' word */

static volatile enum { OFF, OPENING, OPEN, CLOSING } mode;
static int now_, since, ran = -1000;    /* frames: this one, of the mode, the menu's last */
static bool spent;                      /* this menu could not be shown: not tried again until it is gone */

enum { T_NONE, T_PLACE, T_BACK, T_ON, T_LOOK, T_TIDY, T_LEAVE, T_LESS, T_MORE, T_PUT, T_ANY };
typedef struct { s16 what, place, page; } Tap;
static Tap taps[4];
static int n_taps, tapped_at, read_on, asking;      /* read_on: X goes to the text for so many frames */
static bool sent_x;                     /* ... and went this frame */

bool store_big(void) { return mode == OPEN; }
bool store_on(void) { return mode != OFF; }

static bool up(void) { return MEM_R32(KIND) < 3 && (MEM_R32(FLAGS) & IN_MENU); }
static bool listens(void) {
    u32 t = MEM_R32(TEXT_STATE);
    return (s16)MEM_R16(SHOWING) == 255 && (t == 2 || t == 5);
}

/* the window has only the help, which the buttons take the place of */
static bool help(void) { u32 id = MEM_R32(TEXT_ID); return id >= 941 && id <= 943; }
static bool only_help(void) { return (s16)MEM_R16(SHOWING) == 255 && help(); }

/* the window's frame (800225C4): the help is left out of what is drawn, its window too */
#define DRAWN_NOW 0x8005E3C0u           /* -> +216 the list of what this picture draws, the last first */
#define LISTS 32
void __real_f_800225C4(CPU *c);
void __wrap_f_800225C4(CPU *c) {
    if (mode == OFF || !help()) { __real_f_800225C4(c); return; }
    u32 list = MEM_R32(MEM_R32(DRAWN_NOW) + 216u), was[LISTS];
    for (u32 i = 0; i < LISTS; i++) was[i] = MEM_R32(list + i * 4);
    __real_f_800225C4(c);
    for (u32 i = 0; i < LISTS; i++) MEM_W32(list + i * 4, was[i]);
}

static void row(const char *a, const char *b, const char *c, const char *d) {
    below_row[0] = a; below_row[1] = b; below_row[2] = c; below_row[3] = d;
}

/* ui_buttons, once a frame: true: the buttons are the menu's, nothing else is done with them */
bool store_step(int frame, bool in_farm, u16 *pad) {
    now_ = frame;
    bool is = in_farm && up();
    if (!is) spent = false;
    if (mode == OFF) {
        if (!is || spent || !opt_renderer) return false;
        mode = OPENING;                 /* the picture shown is still the one before the menu's */
        since = frame;
        n_taps = read_on = 0;
        LOGI("storage menu %lu: below", (unsigned long)MEM_R32(KIND));
    }
    int t = frame - since;
    if (mode == OPENING) {
        if (!is) { mode = CLOSING; since = frame; }
        else if (t < 4) gpu_thread_view(4 + t * 4, true, false);
        else if (ran > since && frame >= ran && ran + 8 >= frame) { mode = OPEN; below_down = DOWN_BELOW; gpu_thread_view(16, true, true); }
        else if (t > 60) { spent = true; mode = CLOSING; since = frame; }
    }
    if (mode == OPEN && (!is || frame > ran + 8 || frame < ran)) {
        row(NULL, NULL, NULL, NULL);
        gpu_thread_view(16, true, false);
        gpu_thread_sync();              /* the painter has the screen back after this */
        below_down = 0;
        mode = CLOSING;
        since = frame;
        ui_changed();
    } else if (mode == CLOSING && (frame - since > 3 || frame < since)) {
        gpu_thread_view(0, false, false);       /* (the world is drawn without the menu by now) */
        mode = OFF;
        ui_changed();
        return false;
    }
    sent_x = false;
    if (mode == OPEN) {
        int n, most;
        asking = pile_amount_asked(&n, &most);
        if (!only_help()) row(NULL, NULL, NULL, NULL);
        else if (asking) row(T(st_back), T(st_less), T(st_more), T(st_put));
        else row((s16)MEM_R16(HELD_AT) == 255 ? T(st_leave) : T(st_back), T(st_tidy), T(st_look), NULL);
        if (read_on > 0) {
            read_on--;
            if (!listens() && read_on) { sent_x = !(*pad & PS1_X); *pad |= PS1_X; }
        }
    }
    return true;
}

/* what is under the finger: x, y as in the menu's own picture */
static Tap under(int x, int y) {
    Tap t = { T_NONE, 0, (s16)MEM_R16(PAGE_AT) };
    if (!listens()) { t.what = T_ANY; return t; }
    int n = asking ? 4 : 3;
    if (y >= Y_BELOW - 3) {             /* (down to the screen's edge, and out to its sides) */
        static const s16 what[2][4] = { { T_LEAVE, T_TIDY, T_LOOK }, { T_LEAVE, T_LESS, T_MORE, T_PUT } };
        int i = x < X_BELOW ? 0 : (x - X_BELOW) * n / W_BELOW;
        t.what = what[asking != 0][i < n ? i : n - 1];
        return t;
    }
    if (asking) return t;
    int level = (s16)MEM_R16(BAG_LEVEL), in_bag = 2 << (level < 0 ? 0 : level > 2 ? 2 : level);
    for (int i = 0; i < 17; i++) {
        if (i > in_bag && i < 9) continue;
        int px = (s16)MEM_R16(PLACES + (u32)i * 16), py = (s16)MEM_R16(PLACES + (u32)i * 16 + 2);
        if (x >= px - 1 && x < px + 33 && y >= py - 1 && y < py + 33) { t.what = T_PLACE; t.place = (s16)i; return t; }
    }
    if (y >= 92) {               /* beside the page, where its arrows are */
        int px = (s16)MEM_R16(PLACES + 9 * 16);
        if (x >= px - 37 && x < px - 1) t.what = T_BACK;
        else if (x >= px + 135) t.what = T_ON;
    }
    return t;
}

static void tap(Tap t) {
    if (n_taps < (int)(sizeof taps / sizeof *taps)) taps[n_taps++] = t;
    tapped_at = now_;
}

/* the finger, once a frame: let go where it came down */
void store_touch(bool held, int x, int y) {
    static bool was;
    static int down;
    static Tap at;
    if (mode != OPEN) { was = true; at.what = T_NONE; return; }     /* (a finger that was there already: not until the next) */
    if (held) {
        Tap t = under(x, y - DOWN_BELOW);           /* (it is drawn that much further down) */
        if (!was) { at = t; down = 0; }
        else if (at.what != T_NONE && (t.what != at.what || t.place != at.place || t.page != at.page)) at.what = T_NONE;
        else down++;
        if ((at.what == T_LESS || at.what == T_MORE) && down >= 20 && down % 4 == 0 && !n_taps) {
            int n, most;                    /* held down: on, but not round */
            if (pile_amount_asked(&n, &most) && (at.what == T_MORE ? n < most : n > 1)) tap(at);
        }
    } else if (was && at.what != T_NONE) {
        if (at.what == T_ANY) { if (!read_on) read_on = 4; }
        else if ((at.what != T_LESS && at.what != T_MORE) || down < 20) tap(at);
        at.what = T_NONE;
    }
    was = held;
}

/* ------------------------------------------------------------------ the menu reads its buttons */
static u32 pad_at, pad_dirs, pad_new;       /* as they were, put back when it is done with them */

static void place_tap(CPU *c, const Tap *t, u32 *new) {
    int held = (s16)MEM_R16(HELD_AT);
    if (t->page != (s16)MEM_R16(PAGE_AT)) return;
    bool same = held == t->place && (held < 9 || (s16)MEM_R16(HELD_PAGE) == t->page);
    MEM_W16(CURSOR_AT, (u16)t->place);
    if (same) { *new = B_CIRCLE; return; }          /* the held one again: let go */
    if (held == 255 && !MEM_R16(between_call(c, PLACE_AT, (u32)t->place, (u32)t->page))) between_call(c, 0x8001FABCu, 5, 0);
    else *new = B_X;                                /* (nothing to pick up: only the cursor) */
}

int __real_pile_amount_input(CPU *c);
int __wrap_pile_amount_input(CPU *c) {
    ran = now_;
    pad_at = 0;
    if (mode != OPEN) return __real_pile_amount_input(c);
    u32 pad = MEM_R32(THE_PAD), dirs = MEM_R32(pad), new = MEM_R32(pad + 8);
    if (sent_x && new & B_X) {                      /* X was for a text that is gone already */
        pad_at = pad; pad_dirs = dirs; pad_new = new;
        new &= ~B_X;
        MEM_W32(pad + 8, new);
    }
    if (n_taps && now_ - tapped_at > 60) n_taps = 0;
    if (n_taps && listens() && !new && !(dirs & 0xF00Fu)) {         /* the player's own buttons first */
        Tap t = taps[0];
        memmove(taps, taps + 1, (size_t)--n_taps * sizeof *taps);
        int n, most, ask = pile_amount_asked(&n, &most);
        u32 d = 0, b = 0;
        if (t.what == T_LEAVE) b = B_CIRCLE;
        else if (ask) {
            if (t.what == T_MORE) d = D_UP;
            else if (t.what == T_LESS) d = D_DOWN;
            else if (t.what == T_PUT) b = B_X;
        }
        else if (t.what == T_PLACE) place_tap(c, &t, &b);
        else if (t.what == T_BACK) d = D_BACK;
        else if (t.what == T_ON) d = D_ON;
        else if (t.what == T_LOOK) b = B_LOOK;
        else if (t.what == T_TIDY) b = B_TIDY;
        if (d | b) {
            if (!pad_at) { pad_at = pad; pad_dirs = dirs; pad_new = new; }
            MEM_W32(pad, dirs | d);
            MEM_W32(pad + 8, new | b);
        }
    }
    return __real_pile_amount_input(c);
}

/* the cursor and the pages are done too (800F87AC) */
void __real_pile_amount_draw(CPU *c);
void __wrap_pile_amount_draw(CPU *c) {
    __real_pile_amount_draw(c);
    if (!pad_at) return;
    MEM_W32(pad_at, pad_dirs);
    MEM_W32(pad_at + 8, pad_new);
    pad_at = 0;
}
