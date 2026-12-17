/* disc_patch.c: the translation's sectors over the player's disc image */
#pragma once
#include <stdio.h>
#include <stdint.h>
FILE *patch_open(void);                                     /* each thread its own; NULL: nothing to change */
void patch_sectors(FILE *f, uint32_t lba, uint32_t n, uint8_t *buf);

/* disc_ahead.c: the disc image, read ahead by a thread */
void disc_ahead_start(const char *path);
void disc_ahead_stop(void);
int disc_ahead_read(FILE *disc, FILE *patch, uint32_t lba, uint8_t *buf2352);
