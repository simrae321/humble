/* Fixing the notes found: change a note's pitch, move it, make it longer or shorter, delete it, or add
 * one that was missed. Plain C, on the screen's list of notes, so the PC tests can check it.
 *
 * With the grid on, a note moves and stretches by the grid's steps (its q_on and q_len, which is
 * where it plays); with the grid off, by a 16th of a beat at the tempo (its on and off times). After
 * a change the list is kept in order of where notes start (the player needs that); the functions
 * return the changed note's new place in it. */
#pragma once
#include <stdbool.h>
#include "hum.h"

/* The note under a tap: at time t (seconds) on this note (MIDI), or within tol seconds of one; -1: none. */
int ned_hit(const hum_note_t *nt, int n, const hum_settings_t *s, double beat1, double t, int note, double tol);

int ned_pitch(hum_note_t *nt, int n, int i, int semis);
int ned_move(hum_note_t *nt, int n, int i, int steps, const hum_settings_t *s, double beat1);
int ned_length(hum_note_t *nt, int n, int i, int steps, const hum_settings_t *s);
int ned_delete(hum_note_t *nt, int *n, int i);                      /* returns -1 (nothing chosen) */
/* A note at time t on 'note': on the grid step under t (a beat long), or from t (a beat long). -1: full. */
int ned_add(hum_note_t *nt, int *n, int cap, double t, int note, const hum_settings_t *s, double beat1);

/* Undo: each change is kept (the whole list, before it), up to NED_UNDO back. */
#define NED_UNDO 30
bool ned_undo_push(const hum_note_t *nt, int n);                    /* false: no memory (the change still happens) */
bool ned_undo_pop(hum_note_t *nt, int *n, int cap);                 /* the list as it was before the last change */
int ned_undo_depth(void);
void ned_undo_clear(void);
