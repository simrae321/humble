/* The microphone's sound, whatever its rate and format, brought to the core: mono float at HUM_RATE,
 * its level for the meter, and, while recording, the take itself and its pitch frames as they come.
 * Plain C (the USB side is mic.c), so the PC can feed it and test it.
 *
 * One task feeds it (mic_core_feed); the screen reads mic_core_level / mic_core_take while it runs.
 * A take's buffers are made at mic_core_record and handed over at mic_core_stop. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "hum.h"

#define MIC_MAX_SECONDS 120

void mic_core_format(int rate, int bits, int subframe_bytes, int channels);   /* the microphone's stream */
void mic_core_feed(const uint8_t *pcm, int bytes);       /* its samples (little-endian PCM) */
float mic_core_level(void);                              /* dB full scale, over the last 50 ms */

bool mic_core_record(void);                              /* a new take from the next sample; false: no memory */
bool mic_core_recording(void);
bool mic_core_full(void);                                /* reached MIC_MAX_SECONDS (it stops taking more) */
double mic_core_seconds(void);                           /* the take so far */
const hum_frame_t *mic_core_frames(int *n);              /* its frames so far (they only ever grow) */
/* Ends the take and hands it over (free() both); NULL if there was none. */
void mic_core_stop(float **hum, int *hum_len, hum_frame_t **fr, int *nf);
