/* disc_patch.c: the translation's sectors over the player's disc image */
#pragma once
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
FILE *patch_open(void);                                     /* each thread its own; NULL: nothing to change */
void patch_sectors(FILE *f, uint32_t lba, uint32_t n, uint8_t *buf);

/* disc_ahead.c: the disc image, read ahead by a thread */
void disc_ahead_start(const char *path);
void disc_ahead_stop(void);
bool disc_ahead_keep(int which, uint32_t lba, uint32_t n);    /* read in the background to stay in memory; true: it is there */
int  platform_3d_scene_now(void);                                       /* the world is being drawn (gpu_thread.c) */
bool disc_ahead_ready(uint32_t lba);                                    /* it can be read without waiting; else it is on its way */
void disc_ahead_seek(uint32_t lba, bool stream);                         /* what comes next; a stream's first piece stays in memory */
int disc_ahead_read(FILE *disc, FILE *patch, uint32_t lba, uint8_t *buf2352);
