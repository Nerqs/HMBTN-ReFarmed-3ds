/* The PS1 GPU's picture drawn by the 3DS's graphics chip: runtime/gpu.c calls it through
 * runtime/vk/vk_renderer.h, as it does the PC's Vulkan renderer. */
#pragma once
#include <3ds.h>
#include <citro3d.h>
#include <stdint.h>
#include <stdbool.h>
#include "vk/vk_renderer.h"

bool c3d_gpu_init(void);
void c3d_gpu_shutdown(void);
/* shows the frame: wide: 1 over all 400 columns, 2 a flat race: 40 more of its columns at each side; sync_draw: not before the next VBlank; again: the
 * picture shown last once more */
bool flat_race(void);               /* gpu_thread.c */
#define RACE_SIDE 40
void c3d_present_frame(int wide, int sync_draw, bool again);
/* dark 0-16; hold: the top screen keeps its picture; below: the game's goes to the bottom one */
void c3d_view(int dark, bool hold, bool below);
void c3d_reset_state(void);         /* a save state was loaded: nothing recorded stays */
int  c3d_free_core(void);           /* the core with the most time left: 3, or 2 when 3 runs nothing of ours */
extern int c3d_present_core;        /* core3=1: 3, else 2 */
extern int c3d_steady, c3d_fine;
void c3d_before_write(int x, int y, int w, int h);  /* gpu.c: a load, copy or fill is about to change VRAM there */
void c3d_sync(void);                /* the frame handed over last is drawn */
void c3d_wake_for_close(void);      /* port_closing was set: nobody waits any longer */
/* the next VBlank's in-between picture: slot src's (0 or 1), from the camera halfway (c3d_renderer.c) */
void c3d_mid_set(int src, const float m[9], const float k[3], float h, float cx, float cy, float ws, float px, float py);
const u8 *c3d_top_pixels(void);
const u16 *c3d_bottom_pixels(void);
