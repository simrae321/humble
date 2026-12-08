/* Fixing the notes found: see notes_edit.h. */
#include "notes_edit.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#define BIG_ALLOC(n) heap_caps_malloc((n), MALLOC_CAP_SPIRAM)
#else
#define BIG_ALLOC(n) malloc(n)
#endif

static bool on_grid(const hum_settings_t *s) { return s->bpm > 0 && s->grid > 0; }
static double grid_s(const hum_settings_t *s) { return 60.0 / s->bpm / s->grid; }
static double fine_s(const hum_settings_t *s) { return (s->bpm > 0 ? 60.0 / s->bpm : 0.5) / 4; }   /* (a 16th, off the grid) */

static const hum_settings_t *s_sort_set;
static int cmp_start(const void *a, const void *b)
{
    const hum_note_t *x = a, *y = b;
    if (on_grid(s_sort_set)) { if (x->q_on != y->q_on) return x->q_on < y->q_on ? -1 : 1; }
    else if (x->on != y->on) return x->on < y->on ? -1 : 1;
    return x->note - y->note;
}
static int resort(hum_note_t *nt, int n, int i, const hum_settings_t *s)   /* in order again; where note i went */
{
    const hum_note_t keep = nt[i];
    s_sort_set = s;
    qsort(nt, (size_t)n, sizeof(hum_note_t), cmp_start);
    for (int k = 0; k < n; k++) if (!memcmp(&nt[k], &keep, sizeof(keep))) return k;
    return i;
}

int ned_hit(const hum_note_t *nt, int n, const hum_settings_t *s, double beat1, double t, int note, double tol)
{
    int best = -1;
    double bd = 1e9;
    for (int i = 0; i < n; i++) {
        if (nt[i].note != note) continue;
        double on, off;
        hum_note_place(&nt[i], s, beat1, &on, &off);
        const double d = t < on ? on - t : t > off ? t - off : 0;
        if (d <= tol && d < bd) { bd = d; best = i; }
    }
    return best;
}

int ned_pitch(hum_note_t *nt, int n, int i, int semis)
{
    if (i < 0 || i >= n) return -1;
    int k = nt[i].note + semis;
    nt[i].note = k < 0 ? 0 : k > 127 ? 127 : k;
    return i;
}

int ned_move(hum_note_t *nt, int n, int i, int steps, const hum_settings_t *s, double beat1)
{
    if (i < 0 || i >= n) return -1;
    if (on_grid(s)) {
        int q = nt[i].q_on + steps;
        if (q < 0) q = 0;
        const double dt = (q - nt[i].q_on) * grid_s(s);
        nt[i].q_on = q;
        nt[i].on += dt; nt[i].off += dt;                /* (the times follow, for the grid off) */
    } else {
        double dt = steps * fine_s(s);
        if (nt[i].on + dt < 0) dt = -nt[i].on;
        nt[i].on += dt; nt[i].off += dt;
    }
    (void)beat1;
    return resort(nt, n, i, s);
}

int ned_length(hum_note_t *nt, int n, int i, int steps, const hum_settings_t *s)
{
    if (i < 0 || i >= n) return -1;
    if (on_grid(s)) {
        int l = nt[i].q_len + steps;
        if (l < 1) l = 1;
        nt[i].off += (l - nt[i].q_len) * grid_s(s);
        nt[i].q_len = l;
    } else {
        const double f = fine_s(s);
        nt[i].off += steps * f;
        if (nt[i].off < nt[i].on + f) nt[i].off = nt[i].on + f;
    }
    return i;
}

int ned_delete(hum_note_t *nt, int *n, int i)
{
    if (i < 0 || i >= *n) return -1;
    memmove(&nt[i], &nt[i + 1], sizeof(hum_note_t) * (size_t)(*n - i - 1));
    (*n)--;
    return -1;
}

int ned_add(hum_note_t *nt, int *n, int cap, double t, int note, const hum_settings_t *s, double beat1)
{
    if (*n >= cap || note < 0 || note > 127) return -1;
    hum_note_t a;
    memset(&a, 0, sizeof(a));
    a.note = note;
    a.pitch = (float)note;
    a.vel = 100;
    a.level = 0;
    const double beat = s->bpm > 0 ? 60.0 / s->bpm : 0.5;
    if (on_grid(s)) {
        const double g = grid_s(s);
        int q = (int)floor((t - beat1) / g);
        if (q < 0) q = 0;
        a.q_on = q;
        a.q_len = s->grid;                              /* a beat */
        a.on = beat1 + q * g;
        a.off = a.on + a.q_len * g;
    } else {
        a.on = t < 0 ? 0 : t;
        a.off = a.on + beat;
        a.q_len = 1;
    }
    nt[*n] = a;
    (*n)++;
    return resort(nt, *n, *n - 1, s);
}

/* ---- undo ---- */

typedef struct { hum_note_t *nt; int n; } snap_t;
static snap_t s_undo[NED_UNDO];
static int s_depth;

bool ned_undo_push(const hum_note_t *nt, int n)
{
    if (s_depth == NED_UNDO) {                          /* full: the oldest goes */
        free(s_undo[0].nt);
        memmove(&s_undo[0], &s_undo[1], sizeof(snap_t) * (NED_UNDO - 1));
        s_depth--;
    }
    hum_note_t *c = BIG_ALLOC(sizeof(hum_note_t) * (size_t)(n ? n : 1));
    if (!c) return false;
    memcpy(c, nt, sizeof(hum_note_t) * (size_t)n);
    s_undo[s_depth++] = (snap_t){ c, n };
    return true;
}

bool ned_undo_pop(hum_note_t *nt, int *n, int cap)
{
    if (!s_depth) return false;
    snap_t *u = &s_undo[--s_depth];
    *n = u->n < cap ? u->n : cap;
    memcpy(nt, u->nt, sizeof(hum_note_t) * (size_t)*n);
    free(u->nt);
    u->nt = NULL;
    return true;
}

int ned_undo_depth(void) { return s_depth; }

void ned_undo_clear(void)
{
    while (s_depth) free(s_undo[--s_depth].nt);
}
