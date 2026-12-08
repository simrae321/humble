/* Humble: humming to notes.
 *
 * The core is plain C with no ESP-IDF in it, so the same code runs on the PC (to tune it on real
 * recordings) and on the ESP32-P4. Sound comes in as mono float samples at HUM_RATE.
 *
 * The steps:
 *   1. hum_feed(): every 10 ms, the pitch (YIN) and the level of the last 25 ms. A frame is "voiced"
 *      when it is loud enough and has a clear pitch.
 *   2. hum_notes(): after the recording, the frames become notes. A note starts after a gap, when the
 *      pitch settles somewhere new, or when the level dips and comes back (a "da da" on one pitch).
 *      Very short notes (slides between notes) are dropped.
 *   3. The singer's tuning: most people hum a little sharp or flat throughout, so the overall offset
 *      is measured and taken off before each note is rounded to a semitone. Optionally, notes are
 *      snapped to a key and scale (given, or found from the notes).
 *   4. The rhythm: with the tempo and where beat 1 was, starts and ends move onto a grid (1/16 by
 *      default), by a strength from 0 (as hummed) to 1 (fully on the grid).
 *   5. hum_write_midi(): a standard MIDI file (format 0).
 *
 * Memory: a frame is 12 bytes; a minute of humming is 6000 frames (72 KB, PSRAM on the P4).
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HUM_RATE 16000                  /* samples a second */
#define HUM_HOP 160                     /* a frame every 10 ms */
#define HUM_WIN 400                     /* the pitch is measured over 25 ms ... */
#define HUM_TAU_MAX 230                 /* ... down to about 70 Hz (even: see hum_analyse) */
#define HUM_TAU_MIN 14                  /* ... and up to about 1100 Hz */
#define HUM_BUF (HUM_WIN + HUM_TAU_MAX)

typedef struct {
    float pitch;                        /* MIDI note number with fractions (69 = A4 440 Hz); 0: none */
    float level;                        /* RMS level, dB (full scale 0) */
    float clarity;                      /* 0..1: how clear the pitch is */
} hum_frame_t;

typedef struct {
    double on, off;                     /* seconds from the start of the recording */
    float pitch;                        /* as hummed (MIDI, with fractions) */
    int note;                           /* MIDI note after tuning and scale */
    float level;                        /* dB */
    int vel;                            /* 1..127 */
    int q_on, q_len;                    /* on the grid: start and length in grid steps (q_len >= 1) */
} hum_note_t;

typedef struct {
    float min_note_s;                   /* notes shorter than this are dropped (default 0.07) */
    float gate_db;                      /* quieter than this is silence (default 0: found from the recording) */
    float split_semis;                  /* a move this big, held, starts a new note (default 0.6) */
    float split_hold_s;                 /* ... held this long (default 0.05) */
    float dip_db;                       /* a level dip this deep starts a new note on the same pitch (default 6) */
    int key;                            /* -1: no scale; -2: find it; else 0..11 (C..B) */
    bool minor;                         /* the scale when the key is given (natural minor), else major */
    float bpm;                          /* 0: no rhythm quantising */
    double beat1_s;                     /* where beat 1 was, in seconds from the start (-1: the first note's start) */
    int grid;                           /* grid steps a beat (4: sixteenths) */
    float strength;                     /* 0..1 */
} hum_settings_t;

typedef struct {
    float tuning;                       /* the singer's offset, semitones (+0.3: 30 cents sharp) */
    int key;                            /* the key used (-1 none) */
    bool minor;
    float gate_db;                      /* the silence level used */
    double beat1_s;                     /* where beat 1 was taken to be */
} hum_result_t;

void hum_default_settings(hum_settings_t *s);

/* Streaming pitch analysis. The state holds a ring of the last HUM_BUF samples. */
typedef struct {
    float buf[HUM_BUF];
    int fill;                           /* samples held (to HUM_BUF) */
    int since;                          /* samples since the last frame */
    float d[HUM_TAU_MAX + 1];           /* (YIN's working space) */
    float hp_x, hp_y;                   /* (a filter taking out the microphone's DC and rumble) */
} hum_analyser_t;

void hum_analyser_init(hum_analyser_t *a);
/* Feeds samples; calls out() for each new frame (every HUM_HOP samples, once the buffer is full).
 * Frame n covers samples n * HUM_HOP .. + HUM_BUF; its time, the middle of that, is hum_frame_time(n). */
void hum_feed(hum_analyser_t *a, const float *x, int n, void (*out)(const hum_frame_t *f, void *ctx), void *ctx);
double hum_frame_time(int index);
/* One frame from a window of HUM_BUF samples (the oldest first). */
void hum_analyse(hum_analyser_t *a, const float *w, hum_frame_t *f);

/* The frames to notes. Returns how many notes (at most cap). */
int hum_notes(const hum_frame_t *frames, int nframes, const hum_settings_t *s, hum_note_t *notes, int cap, hum_result_t *r);

/* Where a note plays, in seconds from the start of the recording, as the MIDI file has it: on the grid
 * (by s->strength) when s->bpm is set, else as hummed. beat1_s: the result's. */
void hum_note_place(const hum_note_t *n, const hum_settings_t *s, double beat1_s, double *on, double *off);

/* A standard MIDI file (format 0, 480 ticks a beat) of the notes on the grid when s->bpm is set, else
 * as hummed at 120 BPM. Returns false when it can't write. */
bool hum_write_midi(const char *path, const hum_note_t *notes, int n, const hum_settings_t *s);
/* ... into memory: returns the bytes used, or the bytes needed if cap is too small. */
size_t hum_midi_bytes(uint8_t *out, size_t cap, const hum_note_t *notes, int n, const hum_settings_t *s);

const char *hum_note_name(int note, char *b, size_t cap);   /* "C4" (60), "F#3" */
