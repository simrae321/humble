/* A made-up hummed tune, so the device has something to show and play without a microphone or a
 * card: the first two lines of Twinkle Twinkle at 100 BPM, hummed 25 cents sharp, with vibrato,
 * slides and starts a little early or late. Plain C. */
#pragma once

#define DEMO_BPM 100
#define DEMO_BEAT1 0.6                  /* seconds: where beat 1 is */

/* HUM_RATE samples; free it with free(). NULL if there's no memory. */
float *demo_humming(int *n);
