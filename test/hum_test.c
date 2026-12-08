/* Humble's core on made-up humming: a voice-like tone with the faults of real humming (off-key
 * throughout, vibrato, slides between notes, early and late starts, breath noise), then a check that
 * the notes, the tuning, the key and the rhythm come back.
 *   cc -O2 -Wall -I../core hum_test.c ../core/hum.c -lm -o hum_test && ./hum_test */
#include "hum.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)

typedef struct { double note, beat, beats; float loud; } hn_t;   /* (a note can be hummed between semitones) */   /* a hummed note: where, in beats */

static unsigned s_seed = 1;
static double rnd(void) { s_seed = s_seed * 1103515245u + 12345u; return ((s_seed >> 8) & 0xFFFF) / 65535.0; }

/* the voice: harmonics like a hum, a soft start and end, slides into a note that follows another */
static float *hum_voice(const hn_t *m, int n, double bpm, double beat1, double cents, double jitter, double vib,
                        bool slide, double noise_db, int *len)
{
    const double spb = 60.0 / bpm;
    double end = 0;
    for (int i = 0; i < n; i++) end = fmax(end, beat1 + (m[i].beat + m[i].beats) * spb);
    *len = (int)((end + 0.5) * HUM_RATE);
    float *x = calloc((size_t)*len, sizeof(float));
    double ph = 0;
    double on[64], off[64];
    for (int i = 0; i < n; i++) {
        on[i] = beat1 + m[i].beat * spb + (rnd() * 2 - 1) * jitter;
        off[i] = beat1 + (m[i].beat + m[i].beats) * spb - 0.04 + (rnd() * 2 - 1) * jitter;
    }
    for (int k = 0; k < *len; k++) {
        const double t = (double)k / HUM_RATE;
        int i = -1;
        for (int j = 0; j < n; j++) if (t >= on[j] && t < off[j]) i = j;
        double a = 0, p = 0;
        if (i >= 0) {
            p = m[i].note + cents / 100 + vib * sin(2 * M_PI * 5.5 * t);
            const double since = t - on[i];
            if (slide && i > 0 && on[i] - off[i - 1] < 0.06 && since < 0.05)   /* a slide from the last note */
                p += (m[i - 1].note - m[i].note) * (1 - since / 0.05);
            a = fmin(1, since / 0.02) * fmin(1, (off[i] - t) / 0.03) * m[i].loud;
        }
        const double f = 440 * pow(2, (p - 69) / 12);
        if (a > 0) ph += 2 * M_PI * f / HUM_RATE;
        x[k] = (float)(0.3 * a * (sin(ph) + 0.5 * sin(2 * ph) + 0.25 * sin(3 * ph) + 0.1 * sin(4 * ph))
                       + pow(10, noise_db / 20) * (rnd() * 2 - 1));
    }
    return x;
}

static hum_frame_t s_fr[20000];
static int s_nf;
static void got(const hum_frame_t *f, void *ctx) { (void)ctx; if (s_nf < 20000) s_fr[s_nf++] = *f; }

static int run(const float *x, int len, const hum_settings_t *s, hum_note_t *notes, hum_result_t *r)
{
    hum_analyser_t *a = malloc(sizeof(*a));
    hum_analyser_init(a);
    s_nf = 0;
    for (int i = 0; i < len; i += 256) hum_feed(a, x + i, len - i < 256 ? len - i : 256, got, NULL);   /* (in blocks, as from a microphone) */
    free(a);
    return hum_notes(s_fr, s_nf, s, notes, 256, r);
}

static void show(const hum_note_t *nt, int n, const hum_result_t *r)
{
    char b[8];
    printf("  tuning %+.0f cents, key %d%s, %d notes:", r->tuning * 100, r->key, r->minor ? "m" : "", n);
    for (int i = 0; i < n; i++) printf(" %s@%d/%d", hum_note_name(nt[i].note, b, sizeof(b)), nt[i].q_on, nt[i].q_len);
    printf("\n");
}

int main(int argc, char **argv)
{
    if (argc > 1) s_seed = (unsigned)atoi(argv[1]);   /* (another run of the random parts) */
    /* the pitch alone: steady tones from 80 to 1000 Hz */
    {
        hum_analyser_t a;
        hum_analyser_init(&a);
        float w[HUM_BUF];
        float worst = 0;
        for (double f = 80; f <= 1000; f *= 1.07) {
            for (int j = 0; j < HUM_BUF; j++) w[j] = (float)(0.3 * sin(2 * M_PI * f * j / HUM_RATE) + 0.15 * sin(4 * M_PI * f * j / HUM_RATE));
            hum_frame_t fr;
            hum_analyse(&a, w, &fr);
            const float want = (float)(69 + 12 * log2(f / 440));
            worst = fmaxf(worst, fabsf(fr.pitch - want));
            if (fabsf(fr.pitch - want) > 0.1f) printf("  %.0f Hz: %.2f, want %.2f\n", f, fr.pitch, want);
        }
        printf("pitch 80-1000 Hz: worst %.1f cents\n", worst * 100);
        CHECK(worst < 0.1f);
    }

    /* a tune: Twinkle twinkle, hummed 30 cents sharp with vibrato, slides, early/late starts, noise */
    const hn_t tw[] = {
        { 60, 0, 1, 1 }, { 60, 1, 1, .8f }, { 67, 2, 1, 1 }, { 67, 3, 1, .8f }, { 69, 4, 1, 1 }, { 69, 5, 1, .8f }, { 67, 6, 2, .9f },
        { 65, 8, 1, 1 }, { 65, 9, 1, .8f }, { 64, 10, 1, 1 }, { 64, 11, 1, .8f }, { 62, 12, 0.5, 1 }, { 62, 12.5, 0.5, .8f }, { 60, 13, 3, 1 },
    };
    const int ntw = (int)(sizeof(tw) / sizeof(tw[0]));
    hum_note_t nt[256];
    hum_result_t r;
    hum_settings_t s;
    hum_default_settings(&s);
    s.bpm = 100; s.beat1_s = 0.6;
    {
        int len;
        float *x = hum_voice(tw, ntw, 100, 0.6, 30, 0.03, 0.2, true, -55, &len);
        const int n = run(x, len, &s, nt, &r);
        printf("Twinkle (+30 cents, vibrato, slides, starts +-30 ms):\n");
        show(nt, n, &r);
        CHECK(n == ntw);
        bool same = n == ntw;
        for (int i = 0; i < n && i < ntw; i++) {
            if (nt[i].note != (int)tw[i].note || nt[i].q_on != (int)lround(tw[i].beat * 4) || abs(nt[i].q_len - (int)lround(tw[i].beats * 4)) > 1) same = false;
        }
        CHECK(same);
        CHECK(fabsf(r.tuning - 0.3f) < 0.06f);
        CHECK(nt[0].vel > nt[1].vel);           /* (the softer one: softer) */
        uint8_t mid[2048];
        const size_t mb = hum_midi_bytes(mid, sizeof(mid), nt, n, &s);
        CHECK(mb > 22 && mb < sizeof(mid) && !memcmp(mid, "MThd", 4) && !memcmp(mid + 14, "MTrk", 4));
        CHECK(hum_write_midi("/tmp/humble_twinkle.mid", nt, n, &s));
        free(x);
    }

    /* the same, 45 cents flat: half way to the next semitone down, so the tuning must be measured */
    {
        int len;
        float *x = hum_voice(tw, ntw, 100, 0.6, -45, 0.02, 0.15, true, -55, &len);
        const int n = run(x, len, &s, nt, &r);
        printf("Twinkle (-45 cents):\n");
        show(nt, n, &r);
        bool same = n == ntw;
        for (int i = 0; i < n && same; i++) same = nt[i].note == (int)tw[i].note;
        CHECK(same);
    }

    /* the key: a tune in A minor, found from the notes; an off-scale note snapped in */
    {
        const hn_t am[] = { { 69, 0, 1, 1 }, { 72, 1, 1, 1 }, { 76, 2, 1, 1 }, { 74, 3, 1, 1 }, { 72, 4, 1, 1 }, { 71, 5, 1, 1 },
                            { 69, 6, 2, 1 }, { 64, 8, 1, 1 }, { 67.6, 9, 0.5, 1 }, { 69, 10, 2, 1 } };   /* (between G and G#) */
        int len;
        float *x = hum_voice(am, 10, 110, 0.5, 0, 0.02, 0.1, true, -55, &len);
        hum_settings_t k = s;
        k.bpm = 110; k.beat1_s = 0.5; k.key = -2;
        const int n = run(x, len, &k, nt, &r);
        printf("A minor (key found):\n");
        show(nt, n, &r);
        CHECK(n == 10 && r.key == 9 && r.minor);
        CHECK(n == 10 && nt[8].note == 67);     /* (between G and G#: the scale's G) */
        CHECK(n == 10 && nt[7].note == 64);
        free(x);
    }

    /* the same note again and again, legato ("da da da"): the dips in level split it */
    {
        const hn_t rep[] = { { 64, 0, 1, 1 }, { 64, 1, 1, .5f }, { 64, 2, 1, 1 }, { 64, 3, 1, .5f } };
        int len;
        float *x = hum_voice(rep, 4, 90, 0.4, 0, 0.0, 0.1, false, -55, &len);
        hum_settings_t k = s;
        k.bpm = 90; k.beat1_s = 0.4;
        const int n = run(x, len, &k, nt, &r);
        printf("one note four times:\n");
        show(nt, n, &r);
        CHECK(n == 4);
        free(x);
    }

    /* a clearly hummed note outside the key stays: F in G major */
    {
        const hn_t g[] = { { 67, 0, 1, 1 }, { 65, 1, 1, 1 }, { 67, 2, 1, 1 } };
        int len;
        float *x = hum_voice(g, 3, 100, 0.5, 0, 0.0, 0.1, false, -55, &len);
        hum_settings_t k = s;
        k.bpm = 100; k.beat1_s = 0.5; k.key = 7; k.minor = false;
        const int n = run(x, len, &k, nt, &r);
        CHECK(n == 3 && nt[1].note == 65);
        free(x);
    }

    /* a real voice (from a take on the board): a held note whose pitch goes unclear for 30 ms at the same
     * level (one note, not two); a note scooped into from below for 80 ms (one note, from the scoop's start);
     * a soft start whose pitch is clear only 30 ms in (the note from where it starts to sound) */
    {
        const int len = HUM_RATE * 3;
        float *x = calloc((size_t)len, sizeof(float));
        double ph = 0;
        unsigned sd = 3;
        for (int k = 0; k < len; k++) {
            const double t = (double)k / HUM_RATE;
            double p = 0, a = 0;
            if (t >= 0.5 && t < 1.3) { p = 52; a = fmin(1, (t - 0.5) / 0.04) * fmin(1, (1.3 - t) / 0.03); }   /* E3 */
            if (t >= 1.5 && t < 2.3) { p = t < 1.58 ? 54.2 : 55; a = fmin(1, (t - 1.5) / 0.02) * fmin(1, (2.3 - t) / 0.03); }   /* G3, scooped */
            if (a > 0) ph += 2 * M_PI * 440 * pow(2, (p - 69) / 12) / HUM_RATE;
            sd = sd * 1103515245u + 12345u;
            const double noise = ((sd >> 8) & 0xFFFF) / 32768.0 - 1;
            double v = 0.3 * a * (sin(ph) + 0.5 * sin(2 * ph) + 0.25 * sin(3 * ph));
            if (t >= 0.5 && t < 0.53) v = 0.15 * a * noise + 0.3 * a * sin(ph) * (t - 0.5) / 0.03;   /* breathy start */
            if (t >= 0.9 && t < 0.93) v = 0.3 * noise;                       /* the pitch lost, the level kept */
            x[k] = (float)(v + 0.001 * noise);
        }
        hum_settings_t k = s;
        k.bpm = 0;
        const int n = run(x, len, &k, nt, &r);
        printf("a real voice's faults:\n");
        show(nt, n, &r);
        CHECK(n == 2 && nt[0].note == 52 && nt[1].note == 55);
        CHECK(n == 2 && fabs(nt[0].on - 0.5) < 0.025 && fabs(nt[1].on - 1.5) < 0.025);
        if (n == 2) printf("  starts %.3f and %.3f s (sounding from 0.500 and 1.500)\n", nt[0].on, nt[1].on);
        free(x);
    }

    /* silence and breath noise only: no notes */
    {
        const int len = HUM_RATE * 2;
        float *x = malloc(sizeof(float) * len);
        for (int i = 0; i < len; i++) x[i] = (float)(0.01 * (rnd() * 2 - 1));
        const int n = run(x, len, &s, nt, &r);
        printf("noise only: %d notes\n", n);
        CHECK(n == 0);
        free(x);
    }

    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
