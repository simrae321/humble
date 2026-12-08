/* The microphone's sound to the core, on the PC: each format a USB microphone might send (48 kHz
 * 16-bit mono like the MPM-1000U, 44.1 kHz 24-bit stereo, 16 kHz 16-bit), brought to HUM_RATE with
 * its pitch and length right; Stop between pieces; the meter.
 *   cc -O2 -Wall -I../core -I../main mic_test.c ../main/mic_core.c ../core/hum.c -lm -o mic_test && ./mic_test */
#include "mic_core.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)

static void feed_tone(int rate, int bytes, int ch, double hz, double secs, double amp)
{
    const int n = (int)(rate * secs);
    uint8_t buf[480 * 8];
    int k = 0;
    for (int i = 0; i < n; i++) {
        const double v = amp * sin(2 * M_PI * hz * i / rate);
        const int32_t s = (int32_t)lrint(v * 2147483647.0);
        for (int c = 0; c < ch; c++) {
            for (int b = 0; b < bytes; b++) buf[k++] = (uint8_t)(s >> (8 * (4 - bytes + b)));
        }
        if (k + bytes * ch > (int)sizeof(buf) || i == n - 1) { mic_core_feed(buf, k); k = 0; }   /* (pieces, as USB sends them) */
    }
}

int main(void)
{
    static const struct { int rate, bits, bytes, ch; } F[] = { { 48000, 16, 2, 1 }, { 44100, 24, 3, 2 }, { 16000, 16, 2, 1 }, { 32000, 24, 4, 2 } };
    for (int f = 0; f < 4; f++) {
        mic_core_format(F[f].rate, F[f].bits, F[f].bytes, F[f].ch);
        feed_tone(F[f].rate, F[f].bytes, F[f].ch, 440, 0.3, 0.5);   /* before Record: the meter only */
        const float lv = mic_core_level();
        CHECK(mic_core_record());
        feed_tone(F[f].rate, F[f].bytes, F[f].ch, 440, 2.0, 0.5);
        float *h; int hl, nf; hum_frame_t *fr;
        mic_core_stop(&h, &hl, &fr, &nf);
        feed_tone(F[f].rate, F[f].bytes, F[f].ch, 440, 0.1, 0.5);   /* after Stop: not taken */
        double sum = 0; int k = 0;
        for (int i = 20; i < nf - 20; i++) if (fr[i].pitch > 0) { sum += fr[i].pitch; k++; }
        const double p = k ? sum / k : 0;
        printf("%d Hz %d-bit (%d bytes) %d ch: %d samples (want %d), pitch %.3f (want 69), level %.1f dB (want -9)\n",
               F[f].rate, F[f].bits, F[f].bytes, F[f].ch, hl, 2 * HUM_RATE, p, lv);
        CHECK(abs(hl - 2 * HUM_RATE) <= 2);
        CHECK(fabs(p - 69) < 0.02);
        CHECK(fabsf(lv + 9.03f) < 0.5f);
        CHECK(!mic_core_recording());
        free(h); free(fr);
    }
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
