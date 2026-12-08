/* The built-in sound: plays the notes found (on Sienna 16's FM engine and its built-in sounds) and,
 * to compare, the humming itself. Plain C, so the PC tests can hear it too.
 *
 * The screen hands over a list of notes (and the humming, at HUM_RATE) with player_play(); the audio
 * task calls player_render() for each block. The two never touch the same list: the screen fills one
 * of two, and the audio task takes it at the start of its next block. */
#pragma once
#include <stdbool.h>

#define PLAYER_VOICES 6
#define PLAYER_MAX_NOTES 2048

typedef struct { double on, off; int note, vel; } player_note_t;   /* seconds from the recording's start */

enum { PLAY_NOTES = 1, PLAY_HUMMING = 2 };

void player_init(float rate);
int player_sound_count(void);
void player_sound_name(int i, char *b, int cap);
void player_set_sound(int i);                           /* from the screen; heard from the next note */
int player_sound(void);

/* Plays from 'from' seconds. hum (HUM_RATE samples, may be NULL) must stay put until
 * player_idle() after player_stop(). Returns false if the last request hasn't been taken yet. */
bool player_play(const player_note_t *notes, int n, const float *hum, int hum_len, int what, double from);
void player_stop(void);
bool player_idle(void);                                 /* stopped, and not using the humming */
double player_pos(void);                                /* seconds, while playing; -1 stopped */
void player_preview(int note, bool on);                 /* a note on its own (a tap on the roll) */
/* A reference note to hum along to: a plain, steady tone (a sine, faded in and out over 15 ms) while on. */
void player_tone(int note, bool on);
void player_volume(int percent);                        /* 0..100, digital: every output (glides, no clicks) */
int player_get_volume(void);

/* The click: from the next block, a click every beat at bpm (beat 1 of each bar higher), for 'beats'
 * beats (-1: until stopped). player_beat(): beats begun so far (0 before the first; -1 when off). */
void player_metronome(float bpm, int beats);
void player_metronome_stop(void);
int player_beat(void);

void player_render(float *l, float *r, int n);          /* n: a multiple of FM_BLOCK */
