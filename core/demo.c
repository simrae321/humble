/* The made-up hummed tune: see demo.h. */
#include "demo.h"
#include "hum.h"
#include <math.h>
#include <stdlib.h>

typedef struct { int note; float beat, beats, loud; } dn_t;
static const dn_t TUNE[] = {
    { 60, 0, 1, 1 }, { 60, 1, 1, .8f }, { 67, 2, 1, 1 }, { 67, 3, 1, .8f }, { 69, 4, 1, 1 }, { 69, 5, 1, .8f }, { 67, 6, 2, .9f },
    { 65, 8, 1, 1 }, { 65, 9, 1, .8f }, { 64, 10, 1, 1 }, { 64, 11, 1, .8f }, { 62, 12, .5f, 1 }, { 62, 12.5f, .5f, .8f }, { 60, 13, 3, 1 },
};
#define NT ((int)(sizeof(TUNE) / sizeof(TUNE[0])))

float *demo_humming(int *n)
{
    const double spb = 60.0 / DEMO_BPM;
    *n = (int)((DEMO_BEAT1 + 16 * spb + 0.6) * HUM_RATE);
    float *x = malloc(sizeof(float) * (size_t)*n);
    if (!x) return NULL;
    static const float JIT[NT] = { .02f, -.015f, .025f, -.01f, .0f, .02f, -.02f, .015f, -.025f, .01f, .02f, -.01f, .015f, -.02f };
    double on[NT], off[NT];
    for (int i = 0; i < NT; i++) {
        on[i] = DEMO_BEAT1 + TUNE[i].beat * spb + JIT[i];
        off[i] = DEMO_BEAT1 + (TUNE[i].beat + TUNE[i].beats) * spb - 0.05;
    }
    /* (single precision throughout: the P4 does doubles in software, about a hundred times slower) */
    float ph = 0;
    unsigned seed = 7;
    int i = -1;
    for (int k = 0; k < *n; k++) {
        const float t = (float)k / HUM_RATE;
        while (i + 1 < NT && t >= (float)on[i + 1]) i++;   /* the note now (they're in order) */
        float a = 0, p = 0;
        if (i >= 0 && t < (float)off[i]) {
            const float since = t - (float)on[i];
            p = TUNE[i].note + 0.25f + 0.18f * sinf(2 * (float)M_PI * 5.5f * t);
            if (i > 0 && on[i] - off[i - 1] < 0.08 && since < 0.05f) p += (TUNE[i - 1].note - TUNE[i].note) * (1 - since / 0.05f);
            a = fminf(1, since / 0.025f) * fminf(1, ((float)off[i] - t) / 0.04f) * TUNE[i].loud;
        }
        if (a > 0) {
            ph += 2 * (float)M_PI * 440 * exp2f((p - 69) / 12) / HUM_RATE;
            if (ph > 2 * (float)M_PI) ph -= 2 * (float)M_PI;
        }
        const float s1 = sinf(ph), c1 = cosf(ph);   /* the harmonics from these two */
        const float s2 = 2 * s1 * c1, c2 = 1 - 2 * s1 * s1, s3 = s1 * (3 - 4 * s1 * s1), s4 = 2 * s2 * c2;
        seed = seed * 1103515245u + 12345u;
        const float breath = (((seed >> 8) & 0xFFFF) / 32768.0f - 1) * (0.002f + 0.01f * a);
        x[k] = 0.3f * a * (s1 + 0.45f * s2 + 0.2f * s3 + 0.08f * s4) + breath;
    }
    return x;
}
