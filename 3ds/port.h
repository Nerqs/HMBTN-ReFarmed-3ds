/* Shared by the files of the 3DS layer. */
#pragma once
#include <3ds.h>
#include <stdio.h>
#include "psx.h"
#include "gpu.h"
#include "ui_text.h"                               /* the bottom screen's text: 3ds/lang/<language>.txt */

#define T(key) TX_##key                             /* a text of the bottom screen, as a string literal */
#define PORT_VERSION "8.17"

#define DATA_DIR "sdmc:/3ds/hmbtn/"

extern volatile bool port_closing;                   /* the program ends: from now on no thread waits for another, nor for the graphics chip */
extern volatile bool port_left_running;              /* a thread did not end in its time: the program leaves without giving its memory back */
void port_close(void) __attribute__((noreturn));     /* platform_3ds.c: the HOME menu closes the game */

/* gpu_thread.c: the PS1 GPU (on its own CPU core: gpu_queue.c) and its picture */
extern int opt_thread, opt_shots, opt_burst, opt_hash;        /* hmbtn.ini: gputhread, shots, hash */
extern int gpu_core;                               /* core in use, -1 = no thread */
extern volatile u32 tick_gpu, tick_present;        /* time spent (cumulative ticks) */
extern volatile u32 shown_frames;                  /* pictures put on the top screen */
extern volatile u32 mid_frames, mid_draws;         /* in-between pictures shown, their batches */
extern const char *volatile gpu_stage;             /* what the drawing thread waits for or does */
void gpu_thread_report(FILE *f);
void gpu_thread_summary(void);                      /* its waits, a line in the log at the end */
void gpu_thread_start(void);
void gpu_thread_stop(void);
void gpu_thread_sync(void);                        /* wait until everything queued is drawn */
extern int g_race_ground;                          /* fixes.c: above 0 while the track itself is drawn */
extern int g_race_wide;                            /* fixes.c, racewide: the races over all 400 columns, else 320 in the middle */
void gpu_thread_frame(int frame);                  /* end of a PS1 frame: show the picture */

void gpu_thread_options(void);                     /* better3d, interp: as they are set now */
int platform_3d_scene(void);
void gpu_thread_view(int dark, bool hold, bool below);   /* dark 0-16; hold: the top screen keeps its picture; below: the game's goes to the bottom one */
void gpu_thread_shot(int frame);

/* c3d_renderer.c: drawing with the graphics chip */
extern volatile u32 hw_changes, hw_draws, hw_decodes, hw_readbacks, hw_wait;
extern volatile float hw_gpu_ms;
extern const char *volatile pause_text;
extern const char *volatile below_button;
extern const char *volatile below_row[4];           /* buttons under it, side by side on a panel: A to Z and a to z only */
#define X_BELOW 25                                  /* their place: under the menu's window (25,16 270x149), as wide as it; */
#define Y_BELOW 168                                 /* the help's window (26,164 267x62) is not drawn meanwhile (ui_store.c) */
#define W_BELOW 270
#define H_BELOW 30
extern volatile int below_down;                     /* the game's picture and its row are this much further down (ui_store.c) */
#define DOWN_BELOW 13                               /* the window and the row, lines 16 to 197: as much free above as below */

/* snd_thread.c: the sound unit on core 2 */
extern int opt_sndthread, opt_soundfill;
extern int opt_sndcore;
extern volatile bool snd_quiet;                     /* the game is paused */
extern u32 snd_filled;                              /* sound made by the sound unit alone, while the game ran late */
void snd_thread_hold(bool on);
int audio_queued(void);
bool platform_paced(void);                         /* the game keeps the screen's pace now (vpace) */
float platform_pace(void);                         /* how much faster than its own 59.29 Hz that is */
extern volatile u32 tick_snd;
extern u32 snd_syncs;
void snd_thread_start(void);
void snd_thread_stop(void);
void snd_thread_sync(void);
void snd_thread_machine(MachineAdd add);           /* what a save state keeps of it */
void snd_thread_loaded(void);
int savestate_write_now(void);                     /* runtime/savestate.c, on the 3DS: the file of a state made (sd_thread.c) */
int savestate_writing(void);
void ui_machine(MachineAdd add);                   /* what a save state keeps of the bottom screen's */
void gpu_thread_state(bool loaded);                /* a save state: VRAM from the chip before, to it after */
void platform_state_sync(void);                    /* the threads done, before a state is made or put back */
void snd_thread_report(FILE *f);
void snd_thread_frame(void);

/* sd_thread.c: the log, perf.csv and the save states' files, written by threads of their own */
enum { SD_LOG, SD_PERF };
/* which part waits for the SD card, and since when (osGetTime, ms; 0: none): the watchdog tells it when all stands still */
enum { SDW_GAME, SDW_AHEAD, SDW_LOG, SDW_STATE, SDW_CARD, SDW_COUNT };
extern volatile u32 sd_since[SDW_COUNT];
extern volatile u32 sd_longest[SDW_COUNT];
void sd_begin(int who);
void sd_end(int who);
FILE *sd_open_over(const char *path);
FILE *sd_open_log(const char *path, long room);
FILE *sd_open_next(const char *path, const char *tmp, const char *old);
bool sd_swap(const char *path, const char *tmp, const char *old);
void sd_start(void);
void sd_stop(void);
void sd_line(int to, const char *text, int n);     /* never waits; from any thread */
void sd_file(int to, FILE *f);
void sd_flush(void);
void sd_state_snap(bool begins);
void sd_state_made(void);
int  sd_state_piece(FILE *f, const void *p, size_t n);
void sd_state_stop(void);

/* audio_3ds.c */
void audio_push(const int16_t *stereo, int frames, bool hurried);
extern bool snd_hurried;                            /* the frames run now are run at full speed */
extern const char *audio_state;
extern u32 audio_gaps;
void audio_start(void);
void audio_stop(void);
void audio_frame(void);                            /* the sound chip's account in the log */
void audio_loaded(void);
void audio_event(const char *what);
void audio_pause(void);                            /* the silence that just was is no gap */
uint32_t hash_words(const void *p, size_t bytes);
/* threadJoin() gives a time-out as 09401BFE, which R_FAILED() takes for success: only 0 is a thread that ended */
#define thread_ended(t, ns) (threadJoin((t), (ns)) == 0)
#define DEFAULTS 10                 /* raised when an option becomes the default */
extern bool port_defaults_new;      /* hmbtn.ini is older: what port_loaded() switched on is to be written */

