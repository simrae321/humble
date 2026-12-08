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
    double ph = 0;
    unsigned seed = 7;
    for (int k = 0; k < *n; k++) {
        const double t = (double)k / HUM_RATE;
        int i = -1;
        for (int j = 0; j < NT; j++) if (t >= on[j] && t < off[j]) i = j;
        double a = 0, p = 0;
        if (i >= 0) {
            const double since = t - on[i];
            p = TUNE[i].note + 0.25 + 0.18 * sin(2 * M_PI * 5.5 * t);
            if (i > 0 && on[i] - off[i - 1] < 0.08 && since < 0.05) p += (TUNE[i - 1].note - TUNE[i].note) * (1 - since / 0.05);
            a = fmin(1, since / 0.025) * fmin(1, (off[i] - t) / 0.04) * TUNE[i].loud;
        }
        if (a > 0) ph += 2 * M_PI * 440 * pow(2, (p - 69) / 12) / HUM_RATE;
        seed = seed * 1103515245u + 12345u;
        const double breath = (((seed >> 8) & 0xFFFF) / 32768.0 - 1) * (0.002 + 0.01 * a);
        x[k] = (float)(0.3 * a * (sin(ph) + 0.45 * sin(2 * ph) + 0.2 * sin(3 * ph) + 0.08 * sin(4 * ph)) + breath);
    }
    return x;
}
