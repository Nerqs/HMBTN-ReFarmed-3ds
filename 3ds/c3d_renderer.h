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
/* shows the frame: wide: over all 400 columns; sync_draw: not before the next VBlank; again: the
 * picture shown last once more */
void c3d_present_frame(int wide, int sync_draw, bool again);
/* dark 0-16; hold: the top screen keeps its picture; below: the game's goes to the bottom one */
void c3d_view(int dark, bool hold, bool below);
void c3d_reset_state(void);         /* a save state was loaded: nothing recorded stays */
int  c3d_free_core(void);           /* the core with the most time left: 3, or 2 when 3 runs nothing of ours */
void c3d_sync(void);                /* the frame handed over last is drawn */
void c3d_wake_for_close(void);      /* port_closing was set: nobody waits any longer */
void c3d_defer(void (*fn)(void));   /* runs fn on the presentation thread after it draws the frame it was given, or at once when there is none */
/* the title screen and the memory card screens: their own art is on the bottom screen this frame
 * (ui.c leaves its picture out then); the title is up (its art routed, frame or not) */
bool c3d_title_shown(void);
bool c3d_is_title_screen(void);
extern volatile int g_c3d_title_hide;
const u8 *c3d_top_pixels(void);
const u16 *c3d_bottom_pixels(void);
