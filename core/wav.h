/* Reading a WAV file for Humble, and bringing it to HUM_RATE. Plain C (the PC tool and the device). */
#pragma once
#include <stdbool.h>

#define WAV_MAX_SECONDS 180             /* longer recordings: the first 3 minutes */

/* A WAV (8/16/24/32-bit or float, any rate, mono or stereo: the channels mixed) as mono float at its
 * own rate. NULL if it can't be read; why in err. Free it with free(). */
float *wav_read(const char *path, int *frames, int *rate, char *err, int errcap);

/* To HUM_RATE (a windowed-sinc low-pass at the new rate's limit). Free it with free(). */
extern void (*wav_pause)(void);         /* if set, called now and then during long work (the device: a moment for other tasks) */
float *wav_resample(const float *x, int n, int rate, int to_rate, int *out_n);

/* A 16-bit mono WAV (the device's recordings). */
bool wav_write(const char *path, const float *x, int n, int rate);
