/* Humble: humming to notes. See hum.h for the steps. */
#include "hum.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void hum_default_settings(hum_settings_t *s)
{
    memset(s, 0, sizeof(*s));
    s->min_note_s = 0.07f;
    s->gate_db = 0;                     /* (found from the recording) */
    s->split_semis = 0.6f;
    s->split_hold_s = 0.05f;
    s->dip_db = 6;
    s->key = -1;
    s->grid = 4;
    s->strength = 1;
}

/* ---- 1. the pitch: YIN (de Cheveigne and Kawahara, 2002) over 25 ms, every 10 ms ---- */

void hum_analyser_init(hum_analyser_t *a)
{
    memset(a, 0, sizeof(*a));
}

double hum_frame_time(int index)
{
    return ((double)index * HUM_HOP + HUM_BUF / 2) / HUM_RATE;
}

void hum_analyse(hum_analyser_t *a, const float *w, hum_frame_t *f)
{
    /* (single precision in the loops: the P4 does doubles in software) */
    float e = 0, e10 = 0;                   /* the level over the middle 10 ms (a short break shows) */
    for (int j = 0; j < HUM_BUF; j++) e += w[j] * w[j];
    for (int j = HUM_BUF / 2 - HUM_HOP / 2; j < HUM_BUF / 2 + HUM_HOP / 2; j++) e10 += w[j] * w[j];
    const float rms = sqrtf(e / HUM_BUF), rms10 = sqrtf(e10 / HUM_HOP);
    f->level = rms10 > 1e-9f ? 20 * log10f(rms10) : -180;
    f->pitch = 0;
    f->clarity = 0;
    if (rms < 1e-6) return;
    float *d = a->d;                    /* the difference at each lag ... */
    d[0] = 0;
    /* Two lags at a time, two samples at a time: four sums that don't wait on each other (one long
     * chain of adds was the P4's slow part: each waited for the one before), and one load of the
     * window's samples serving both lags. (HUM_TAU_MAX even, HUM_WIN even.) */
    for (int tau = 1; tau < HUM_TAU_MAX; tau += 2) {
        const float *p = w + tau;
        float a0 = 0, a1 = 0, b0 = 0, b1 = 0;
        for (int j = 0; j < HUM_WIN; j += 2) {
            const float x0 = w[j], x1 = w[j + 1], y0 = p[j], y1 = p[j + 1], y2 = p[j + 2];
            const float u0 = x0 - y0, u1 = x1 - y1, v0 = x0 - y1, v1 = x1 - y2;
            a0 += u0 * u0; a1 += u1 * u1;
            b0 += v0 * v0; b1 += v1 * v1;
        }
        d[tau] = a0 + a1;
        d[tau + 1] = b0 + b1;
    }
    float run = 0;                      /* ... divided by its running mean (so lag 0 doesn't win) */
    for (int tau = 1; tau <= HUM_TAU_MAX; tau++) {
        run += d[tau];
        d[tau] = run > 0 ? d[tau] * tau / run : 1;
    }
    d[0] = 1;
    int best = -1;                      /* the first dip under the threshold, to the bottom of it */
    for (int tau = HUM_TAU_MIN; tau < HUM_TAU_MAX; tau++)
        if (d[tau] < 0.15f) {
            while (tau + 1 < HUM_TAU_MAX && d[tau + 1] < d[tau]) tau++;
            best = tau;
            break;
        }
    if (best < 0) {                     /* none: the lowest (a weak pitch) */
        best = HUM_TAU_MIN;
        for (int tau = HUM_TAU_MIN; tau < HUM_TAU_MAX; tau++) if (d[tau] < d[best]) best = tau;
    }
    if (best <= HUM_TAU_MIN || best >= HUM_TAU_MAX - 1) return;   /* (at the edge of the range: not a pitch) */
    const float y0 = d[best - 1], y1 = d[best], y2 = d[best + 1];   /* between the lags */
    const float den = y0 - 2 * y1 + y2;
    const float t = best + (den > 0 ? 0.5f * (y0 - y2) / den : 0);
    f->clarity = y1 < 0 ? 1 : y1 > 1 ? 0 : 1 - y1;
    f->pitch = 69 + 12 * log2f((float)HUM_RATE / t / 440.0f);
}

void hum_feed(hum_analyser_t *a, const float *x, int n, void (*out)(const hum_frame_t *f, void *ctx), void *ctx)
{
    for (int i = 0; i < n; i++) {
        const float y = x[i] - a->hp_x + 0.995f * a->hp_y;   /* (about 13 Hz: the DC and rumble out) */
        a->hp_x = x[i];
        a->hp_y = y;
        a->buf[a->fill++] = y;
        if (a->fill == HUM_BUF) {
            hum_frame_t f;
            hum_analyse(a, a->buf, &f);
            out(&f, ctx);
            memmove(a->buf, a->buf + HUM_HOP, (HUM_BUF - HUM_HOP) * sizeof(float));
            a->fill -= HUM_HOP;
        }
    }
}

/* ---- 2. the frames to notes ---- */

static int cmp_float(const void *a, const void *b)
{
    const float x = *(const float *)a, y = *(const float *)b;
    return x < y ? -1 : x > y;
}
static float median(float *v, int n)    /* (sorts v) */
{
    if (n <= 0) return 0;
    qsort(v, (size_t)n, sizeof(float), cmp_float);
    return n % 2 ? v[n / 2] : 0.5f * (v[n / 2 - 1] + v[n / 2]);
}

typedef struct { int a, b; bool by_pitch; } seg_t;   /* frames a .. b-1; started by a move in pitch */

static const float MAJOR[12] = { 6.35f, 2.23f, 3.48f, 2.33f, 4.38f, 4.09f, 2.52f, 5.19f, 2.39f, 3.66f, 2.29f, 2.88f };
static const float MINOR[12] = { 6.33f, 2.68f, 3.52f, 5.38f, 2.60f, 3.53f, 2.54f, 4.75f, 3.98f, 2.69f, 3.34f, 3.17f };
static const bool IN_MAJOR[12] = { 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1 };
static const bool IN_MINOR[12] = { 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0 };

static bool in_scale(int note, int key, bool minor)
{
    return (minor ? IN_MINOR : IN_MAJOR)[((note - key) % 12 + 12) % 12];
}

static void find_key(const hum_note_t *n, int count, int *key, bool *minor)   /* Krumhansl-Schmuckler */
{
    double h[12] = { 0 };
    for (int i = 0; i < count; i++) h[((n[i].note % 12) + 12) % 12] += n[i].off - n[i].on;
    double best = -2;
    *key = 0; *minor = false;
    for (int m = 0; m < 2; m++)
        for (int k = 0; k < 12; k++) {
            const float *p = m ? MINOR : MAJOR;
            double mh = 0, mp = 0;
            for (int i = 0; i < 12; i++) { mh += h[i]; mp += p[i]; }
            mh /= 12; mp /= 12;
            double sxy = 0, sxx = 0, syy = 0;
            for (int i = 0; i < 12; i++) {
                const double x = h[(i + k) % 12] - mh, y = p[i] - mp;
                sxy += x * y; sxx += x * x; syy += y * y;
            }
            const double r = sxx > 0 ? sxy / sqrt(sxx * syy) : -1;
            if (r > best + 1e-9) { best = r; *key = k; *minor = m; }
        }
}

int hum_notes(const hum_frame_t *fr, int nf, const hum_settings_t *s, hum_note_t *notes, int cap, hum_result_t *r)
{
    hum_result_t res = { 0, -1, false, 0, s->beat1_s };
    if (r) *r = res;
    if (nf <= 0 || cap <= 0) return 0;
    float *tmp = malloc(sizeof(float) * (size_t)nf);
    float *p = malloc(sizeof(float) * (size_t)nf);     /* the pitch, smoothed (0: not voiced) */
    seg_t *seg = malloc(sizeof(seg_t) * (size_t)(nf / 2 + 2));
    if (!tmp || !p || !seg) { free(tmp); free(p); free(seg); return 0; }

    /* the silence level: the quiet end of the recording, and well under its loud end */
    for (int i = 0; i < nf; i++) tmp[i] = fr[i].level;
    qsort(tmp, (size_t)nf, sizeof(float), cmp_float);
    const float floor_db = tmp[nf / 10], peak_db = tmp[nf - 1 - nf / 20];
    float gate = s->gate_db;
    if (gate == 0) {
        gate = fmaxf(floor_db + 8, peak_db - 30);
        if (gate > peak_db - 12) gate = peak_db - 12;
    }
    res.gate_db = gate;

    /* voiced frames, their pitch smoothed over 5 frames (a median: a single octave slip goes) */
    for (int i = 0; i < nf; i++) p[i] = fr[i].level > gate && fr[i].clarity > 0.6f && fr[i].pitch > 0 ? fr[i].pitch : 0;
    for (int i = 0; i < nf; i++) {
        if (p[i] == 0) { tmp[i] = 0; continue; }
        float w[5]; int k = 0;
        for (int j = i - 2; j <= i + 2; j++) if (j >= 0 && j < nf && p[j] > 0) w[k++] = p[j];
        tmp[i] = median(w, k);
    }
    for (int i = 0; i < nf; i++) p[i] = tmp[i];
    /* A short gap in the pitch inside a held note (a real voice loses its clear pitch for 20-30 ms now and
     * then): bridged, if it's at most 4 frames, the level holds up through it (no dip: that would be the
     * same note again), and the pitch either side is the same note. */
    for (int i = 1; i < nf; i++) {
        if (p[i] != 0 || p[i - 1] == 0) continue;
        int k = i;
        while (k < nf && k - i < 5 && p[k] == 0) k++;
        if (k >= nf || p[k] == 0 || k - i > 4 || fabsf(p[k] - p[i - 1]) >= 1.0f) continue;
        float lo = 999, edge = fminf(fr[i - 1].level, fr[k].level);
        for (int q = i; q < k; q++) lo = fminf(lo, fr[q].level);
        if (lo <= gate || lo < edge - s->dip_db) continue;
        for (int q = i; q < k; q++) p[q] = p[i - 1] + (p[k] - p[i - 1]) * (float)(q - i + 1) / (float)(k - i + 1);
        i = k;
    }

    /* the segments: voiced runs, split where the pitch moves and stays, and at dips in level */
    const int hold = (int)lroundf(s->split_hold_s * 100) < 2 ? 2 : (int)lroundf(s->split_hold_s * 100);
    int ns = 0;
    for (int i = 0; i < nf;) {
        if (p[i] == 0) { i++; continue; }
        int end = i;
        while (end < nf && p[end] > 0) end++;
        int a = i;                      /* the note so far: from a */
        bool by_pitch = false;
        for (int j = i; j < end; j++) {
            int k = 0;                  /* its pitch: the median of its last 30 frames (to j) */
            for (int q = j - 1; q >= a && k < 30; q--) tmp[k++] = p[q];
            if (k < 3) continue;
            const float ref = median(tmp, k);
            if (fabsf(p[j] - ref) <= s->split_semis) continue;
            int h = 0;                  /* moved: for long enough, and all one way? */
            while (j + h < end && h < hold && fabsf(p[j + h] - ref) > s->split_semis && (p[j + h] - ref) * (p[j] - ref) > 0) h++;
            if (h < hold) continue;
            if (ns >= nf / 2) break;
            seg[ns++] = (seg_t){ a, j, by_pitch };
            a = j;
            by_pitch = true;
        }
        seg[ns++] = (seg_t){ a, end, by_pitch };
        i = end;
    }
    for (int k = 0; k < ns; k++) {      /* dips in level: a new start on the same pitch */
        const int a = seg[k].a, b = seg[k].b;
        for (int j = a + 3; j < b - 3; j++) {
            if (fr[j].level > fr[j - 1].level || fr[j].level > fr[j + 1].level) continue;
            float before = -999, after = -999;
            for (int q = j - 8; q < j; q++) if (q >= a) before = fmaxf(before, fr[q].level);
            for (int q = j + 1; q <= j + 8; q++) if (q < b) after = fmaxf(after, fr[q].level);
            if (before - fr[j].level < s->dip_db || after - fr[j].level < s->dip_db) continue;
            if (ns >= nf / 2 + 2) break;
            memmove(&seg[k + 2], &seg[k + 1], sizeof(seg_t) * (size_t)(ns - k - 1));
            seg[k + 1] = (seg_t){ j, b, false };
            seg[k].b = j;
            ns++;
            break;                      /* (the rest of it: looked at as the next segment) */
        }
    }

    /* each segment a note: its pitch the median of its middle (a slide in or out left out) */
    int n = 0;
    bool *by_pitch = malloc(sizeof(bool) * (size_t)cap);
    for (int k = 0; k < ns && n < cap; k++) {
        const int a = seg[k].a, b = seg[k].b;
        const double on = hum_frame_time(a) - 0.5 * HUM_HOP / HUM_RATE, off = hum_frame_time(b) - 0.5 * HUM_HOP / HUM_RATE;
        float lo = 999, hi = -999;              /* how far its pitch moves (a slide keeps moving) */
        for (int q = a + 1; q < b - 1; q++) if (p[q] > 0) { lo = fminf(lo, p[q]); hi = fmaxf(hi, p[q]); }
        const bool slide = off - on < 0.16 && hi - lo > 0.9f;
        const bool runs_on = k + 1 < ns && seg[k + 1].a == b && seg[k + 1].by_pitch;   /* the next starts where it ends */
        /* a scoop: a short start a little off the note that follows, at least twice as long */
        const bool scoop = runs_on && off - on < 0.11 && seg[k + 1].b - seg[k + 1].a >= 2 * (b - a);
        if (off - on < s->min_note_s || slide || scoop) {   /* too short, a slide or a scoop: into the next if it runs on */
            if (runs_on) { seg[k + 1].a = a; seg[k + 1].by_pitch = seg[k].by_pitch; }   /* (it starts as this one did) */
            continue;
        }
        int m = 0;
        const int from = a + (b - a) / 4, to = b - (b - a) / 8;
        for (int q = from; q < to; q++) if (p[q] > 0) tmp[m++] = p[q];
        if (m == 0) continue;
        float lv = -180;
        for (int q = a; q < b; q++) lv = fmaxf(lv, fr[q].level);
        int a_on = a;                           /* after silence: from where it starts to sound (its pitch clear a little later) */
        while (!seg[k].by_pitch && a_on > 0 && a - a_on < 4 && p[a_on - 1] == 0 && fr[a_on - 1].level > gate + 6) a_on--;
        notes[n] = (hum_note_t){ on - (a - a_on) * (double)HUM_HOP / HUM_RATE, off, median(tmp, m), 0, lv, 0, 0, 0 };
        if (by_pitch) by_pitch[n] = seg[k].by_pitch;
        n++;
    }

    /* 3. the singer's tuning: the mean of each note's distance from a semitone (on a circle) */
    double cx = 0, cy = 0;
    for (int i = 0; i < n; i++) {
        const double fr_ = notes[i].pitch - floor(notes[i].pitch), w = notes[i].off - notes[i].on;
        cx += w * cos(2 * M_PI * fr_);
        cy += w * sin(2 * M_PI * fr_);
    }
    res.tuning = (float)(n ? atan2(cy, cx) / (2 * M_PI) : 0);
    for (int i = 0; i < n; i++) notes[i].note = (int)lround(notes[i].pitch - res.tuning);

    /* a move in pitch that came to the same semitone after all: one note */
    for (int i = 1; by_pitch && i < n; i++)
        if (by_pitch[i] && notes[i].note == notes[i - 1].note && notes[i].on - notes[i - 1].off < 0.015) {
            notes[i - 1].off = notes[i].off;
            notes[i - 1].level = fmaxf(notes[i - 1].level, notes[i].level);
            memmove(&notes[i], &notes[i + 1], sizeof(hum_note_t) * (size_t)(n - i - 1));
            memmove(&by_pitch[i], &by_pitch[i + 1], sizeof(bool) * (size_t)(n - i - 1));
            n--; i--;
        }
    free(by_pitch);

    /* the key and scale: only for a note hummed between two semitones (a quarter tone or more from its
     * own) and outside the scale: it goes to the scale's note on the side it was hummed. A note hummed
     * clearly stays as it is, in the key or not. */
    res.key = s->key;
    res.minor = s->minor;
    if (s->key == -2 && n) find_key(notes, n, &res.key, &res.minor);
    if (res.key >= 0)
        for (int i = 0; i < n; i++)
            if (!in_scale(notes[i].note, res.key, res.minor)) {
                const float dev = notes[i].pitch - res.tuning - (float)notes[i].note;
                if (dev >= 0.25f && in_scale(notes[i].note + 1, res.key, res.minor)) notes[i].note++;
                else if (dev <= -0.25f && in_scale(notes[i].note - 1, res.key, res.minor)) notes[i].note--;
            }

    /* how hard: the loudest note 110, 24 dB under it 40 */
    float loud = -180;
    for (int i = 0; i < n; i++) loud = fmaxf(loud, notes[i].level);
    for (int i = 0; i < n; i++) {
        const int v = (int)lroundf(110 - (loud - notes[i].level) * 70 / 24);
        notes[i].vel = v < 20 ? 20 : v > 127 ? 127 : v;
    }

    /* 4. the rhythm: starts and ends to the grid; no two notes on one step, none running into the next */
    if (res.beat1_s < 0) res.beat1_s = n ? notes[0].on : 0;
    if (s->bpm > 0 && s->grid > 0) {
        const double g = 60.0 / s->bpm / s->grid, b1 = res.beat1_s;
        for (int i = 0; i < n; i++) {
            int qon = (int)lround((notes[i].on - b1) / g), qoff = (int)lround((notes[i].off - b1) / g);
            if (qon < 0) qon = 0;
            if (i && qon <= notes[i - 1].q_on) qon = notes[i - 1].q_on + 1;
            notes[i].q_on = qon;
            notes[i].q_len = qoff - qon < 1 ? 1 : qoff - qon;
            if (i && notes[i - 1].q_on + notes[i - 1].q_len > qon) notes[i - 1].q_len = qon - notes[i - 1].q_on;
        }
    }
    free(tmp); free(p); free(seg);
    if (r) *r = res;
    return n;
}

/* ---- 5. a standard MIDI file ---- */

typedef struct { long tick; int on, note, vel; } ev_t;
static int cmp_ev(const void *a, const void *b)
{
    const ev_t *x = a, *y = b;
    if (x->tick != y->tick) return x->tick < y->tick ? -1 : 1;
    return x->on - y->on;               /* (an end before a start at the same tick) */
}
typedef struct { uint8_t *b; size_t cap, n; } out_t;
static void put(out_t *o, int v) { if (o->n < o->cap) o->b[o->n] = (uint8_t)v; o->n++; }
static void put_var(out_t *o, unsigned long v)   /* a variable-length number */
{
    uint8_t t[5]; int k = 0;
    t[k++] = v & 0x7F;
    while ((v >>= 7)) t[k++] = (uint8_t)(0x80 | (v & 0x7F));
    while (k--) put(o, t[k]);
}

void hum_note_place(const hum_note_t *n, const hum_settings_t *s, double beat1, double *on, double *off)
{
    *on = n->on;
    *off = n->off;
    if (s->bpm > 0 && s->grid > 0) {
        const double g = 60.0 / s->bpm / s->grid, str = s->strength < 0 ? 0 : s->strength > 1 ? 1 : s->strength;
        *on += str * (beat1 + n->q_on * g - *on);
        *off += str * (beat1 + (n->q_on + n->q_len) * g - *off);
    }
    if (*off <= *on) *off = *on + 0.01;
}

size_t hum_midi_bytes(uint8_t *buf, size_t cap, const hum_note_t *notes, int n, const hum_settings_t *s)
{
    const int TPQ = 480;
    const double bpm = s->bpm > 0 ? s->bpm : 120;
    const double beat1 = s->bpm > 0 && s->beat1_s >= 0 ? s->beat1_s : n ? notes[0].on : 0;
    ev_t *ev = malloc(sizeof(ev_t) * (size_t)(2 * n + 1));
    if (!ev && n) return 0;
    int ne = 0;
    for (int i = 0; i < n; i++) {
        double on, off;
        hum_note_place(&notes[i], s, beat1, &on, &off);
        on = (on - beat1) * bpm / 60 * TPQ;
        off = (off - beat1) * bpm / 60 * TPQ;
        long a = lround(on), b = lround(off);
        if (a < 0) a = 0;
        if (b <= a) b = a + 1;
        ev[ne++] = (ev_t){ a, 1, notes[i].note, notes[i].vel };
        ev[ne++] = (ev_t){ b, 0, notes[i].note, 0 };
    }
    qsort(ev, (size_t)ne, sizeof(ev_t), cmp_ev);
    out_t o = { buf, cap, 0 };
    static const char hdr[] = "MThd\0\0\0\6\0\0\0\1";
    for (int i = 0; i < 12; i++) put(&o, hdr[i]);
    put(&o, TPQ >> 8); put(&o, TPQ & 0xFF);
    put(&o, 'M'); put(&o, 'T'); put(&o, 'r'); put(&o, 'k');
    const size_t len_at = o.n;
    put(&o, 0); put(&o, 0); put(&o, 0); put(&o, 0);
    const char *name = "Humble";
    put_var(&o, 0); put(&o, 0xFF); put(&o, 0x03); put(&o, (int)strlen(name));
    for (const char *c = name; *c; c++) put(&o, *c);
    const unsigned long us = (unsigned long)lround(60e6 / bpm);   /* the tempo */
    put_var(&o, 0); put(&o, 0xFF); put(&o, 0x51); put(&o, 3);
    put(&o, (int)(us >> 16) & 0xFF); put(&o, (int)(us >> 8) & 0xFF); put(&o, (int)us & 0xFF);
    long last = 0;
    for (int i = 0; i < ne; i++) {
        put_var(&o, (unsigned long)(ev[i].tick - last));
        last = ev[i].tick;
        put(&o, ev[i].on ? 0x90 : 0x80);
        put(&o, ev[i].note < 0 ? 0 : ev[i].note > 127 ? 127 : ev[i].note);
        put(&o, ev[i].on ? ev[i].vel : 64);
    }
    put_var(&o, 0); put(&o, 0xFF); put(&o, 0x2F); put(&o, 0);
    const size_t tl = o.n - len_at - 4;
    if (o.n <= cap) {
        buf[len_at] = (uint8_t)(tl >> 24); buf[len_at + 1] = (uint8_t)(tl >> 16);
        buf[len_at + 2] = (uint8_t)(tl >> 8); buf[len_at + 3] = (uint8_t)tl;
    }
    free(ev);
    return o.n;
}

bool hum_write_midi(const char *path, const hum_note_t *notes, int n, const hum_settings_t *s)
{
    const size_t need = hum_midi_bytes(NULL, 0, notes, n, s);
    uint8_t *b = malloc(need);
    if (!b) return false;
    hum_midi_bytes(b, need, notes, n, s);
    FILE *f = fopen(path, "wb");
    bool ok = f && fwrite(b, 1, need, f) == need;
    if (f && fclose(f) != 0) ok = false;
    free(b);
    return ok;
}

const char *hum_note_name(int note, char *b, size_t cap)
{
    static const char *const nm[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    snprintf(b, cap, "%s%d", nm[((note % 12) + 12) % 12], note / 12 - 1);
    return b;
}
