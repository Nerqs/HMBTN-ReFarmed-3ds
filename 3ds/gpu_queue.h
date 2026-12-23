/* The PS1 GPU (runtime/gpu.c) on a second core of the New 3DS.
 *
 * The game's core only queues what happens to it, in order: GP0/GP1 words, each GP0 word with the RAM
 * address it came from and its precise corner (PGXP), and the emulated VBlank.  The worker runs them, so
 * the GPU sees the same stream, in the same order, as when everything runs on one core.  The end of a
 * frame is queued too (gpuw_frame): the worker shows it when it gets there while the game runs the next
 * one.  The game waits only for the frame before it, and for reads of what the GPU writes. */
#pragma once
#include <3ds.h>
#include <stdint.h>
#include <stdio.h>

extern volatile int g_gpuw_on;         /* the worker runs */
extern volatile int g_gpuw_scene;      /* platform_3d_scene as the worker sees it (queued as it changes) */
static inline int gpuw_on(void) { return g_gpuw_on; }
int  gpuw_in_worker(void);             /* this thread is the worker */
void gpuw_apply(void);                 /* starts it (New 3DS, gputhread) */
void gpuw_stop(void);
void gpuw_report(FILE *f);

void gpuw_title(void);                /* gpu.c: the title screen's art from here on (in turn, for the worker) */
void gpuw_list_begin(void);            /* dma.c: a display list is about to be walked */
void gpuw_push_gp0(uint32_t w, uint32_t addr);      /* a word of it, from RAM at addr */
void gpuw_push_packet(const uint8_t *ram, uint32_t a0, uint32_t cnt);   /* a packet of it at once */
void gpuw_smooth_scan(uint32_t addr, uint32_t h, int32_t ofx, int32_t ofy);

void gpuw_publish(void);               /* what was queued goes out */
void gpuw_frames_wait(void);           /* the frames queued are shown */
void gpuw_frame(const uint32_t *v, uint32_t n);     /* the frame's end: gpu_frame_present(v) on the worker */
void gpuw_drain(void);                 /* everything queued is done */
static inline void gpuw_sync(void) { gpuw_drain(); }
void gpuw_stream_reset(void);          /* a save state was loaded */
/* a read of that part of VRAM on the game's core: the VRAM to read it from (the copy the image loads are
 * applied to as they are queued, or vram once the commands that write there are done) */
const uint16_t *gpuw_vram_rect(int x, int y, int w, int h, const uint16_t *vram);

/* gpu_thread.c */
int  platform_3d_scene_now(void);
void gpu_frame_present(const uint32_t *m);
