/* The bottom screen (ui.c, ui_draw.c): rucksack, patches, system. */
#pragma once
#include <stdint.h>
uint16_t tour_pad(int frame);                          /* testing */
#include "port.h"

/* ui.c, on the game's core */
void ui_start(void);
void ui_stop(void);
void ui_frame(int frame, bool touching, int x, int y);      /* once per PS1 frame, with the touch panel */
uint16_t ui_buttons(uint16_t pad);                          /* what the game gets; stays in here while paused */
bool ui_played(void);                                       /* the player has been in control */
void ui_meter(const char lines[6][48]);                     /* the system page's text */
bool ui_script(const char *key, const char *val);           /* hmbtn.ini, testing: touch, uishots, bagtest */

void ui_changed(void);                                      /* the picture is out of date */
size_t ui_plain(const u16 *g, int n_g, char *out, size_t n);    /* the game's letters as text */

/* ui_keys.c: the keyboard while the game asks for a name, the calendar while it asks for the birthday */
bool keys_frame(bool held, int x, int y);                   /* the game's thread; true: the finger is its own */
bool keys_paint(void);                                      /* the painter's thread; false: it isn't there */

/* ui_store.c: the storage menus on this screen, by touch; the game's thread */
bool store_step(int frame, bool in_farm, u16 *pad);         /* true: the buttons are the menu's */
bool store_on(void);
bool store_big(void);                                       /* the game's picture is on this screen */
void store_touch(bool held, int x, int y);

/* tastes.c: what the people think of things, as far as it was found out */
#define TASTE_PEOPLE 37                 /* the game's numbers of people */
#define TASTE_ITEMS 352
#define TASTE_SPRITES 27                /* all seven */
int  taste_of(int person, int item);                        /* 0 loves ... 4 hates, -1 nothing */
int  taste_kind(int item);                                  /* the same for things that are liked alike, -1 not for giving */
bool taste_known(int person, int item);
int  taste_news(void);                                      /* just found out: 1 << 16 | person << 8 | taste, else 0 */
void tastes_frame(int frame, bool title, bool control);
void tastes_load(void);                                     /* these two: the painter's thread */
bool tastes_write(void);
void tastes_state_made(void);                               /* these four: runtime/savestate.c, the list kept in a state */
int  tastes_state_write(FILE *f);
void tastes_state_read(FILE *f);
void tastes_state_loaded(void);

/* ui_draw.c: a 320x240 picture in memory, sent to the screen when it is finished */
enum { LEFT, CENTER, RIGHT };
bool draw_start(void);
void draw_dot(int x, int y, u16 colour);
void draw_blend(int x, int y, u16 colour, int ink);         /* ink 0-15 */
u16  draw_mix(u16 a, u16 b, int t);
void draw_image(int x, int y, const u16 *px, int w, int h, bool clear);
void draw_window(int x, int y, int w, int h);               /* the game's */
void draw_well(int x, int y, int w, int h, u16 ground);
void draw_frame(int x, int y, int w, int h, int thick, u16 colour);
void draw_clear(u16 colour);
void draw_rect(int x, int y, int w, int h, u16 colour);
void draw_box(int x, int y, int w, int h, int radius, u16 colour);
int  draw_text(int x, int y, int size, int align, u16 colour, int max_w, const char *utf8);  /* y = top; returns the width */
void draw_icon(int x, int y, int scale, const u16 *px, int w, int h);       /* px: the PS1's colours, 0 = clear; rows of 32 */
void draw_clip(int x, int y, int w, int h);                 /* nothing is drawn outside of it */
void draw_unclip(void);
extern bool draw_check;                                     /* testing: what leaves its window is logged */
void draw_check_start(void);
void draw_check_window(int x, int y, int w, int h);
void draw_check_box(int x, int y, int w, int h, const char *what);
void draw_show(void);
void draw_save(const char *path);
#define RGB(r, g, b) (u16)((r) >> 3 << 11 | (g) >> 2 << 5 | (b) >> 3)
#define INK RGB(40, 34, 20)
#define SOFT RGB(132, 92, 48)
#define WELL RGB(236, 200, 144)
#define SHUT RGB(214, 172, 112)
#define GREEN RGB(60, 130, 40)
#define RED RGB(206, 40, 24)
#define PINK RGB(244, 110, 130)
#define CURSOR RGB(228, 76, 20)
#define PALE RGB(255, 248, 226)
#define RIPE RGB(210, 96, 10)

/* ui_art.c: the game's letters and pictures, from the player's disc image (the painter's thread only) */
extern bool art_ready;
bool art_start(void);
bool art_read(u32 at, void *out, u32 n);                    /* from A_FILE.BIN */
bool art_file(int file, u32 at, void *out, u32 n);          /* from one of its first six files */
int  art_text(int x, int y, int scale, int align, u16 colour, int max_w, const char *utf8);
int  art_width(const char *utf8);
void art_sign(int x, int y, int scale, u16 colour, int glyph);      /* one of the game's own, 8 x 12 */
int  art_width_n(const char *utf8, int bytes);
void art_icon(int x, int y, int page_x, int page_y, int u, int v);
void art_season(int x, int y, int season);                   /* 12x12: the one the game has by the date and in its calendar */
void art_ground(int x, int y, int w, int h);
const u16 *art_map(int season);                             /* 320x176 */
const u16 *art_item(int item, int *w, int *h);              /* for draw_icon; NULL: it has none */
const u16 *art_head(int face);                              /* 24x24 */
