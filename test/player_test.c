/* The built-in sound on the PC: the demo humming to notes, played; each note heard where it should be.
 *   cc -O2 -Wall -I../core -I../main player_test.c ../main/player.c ../main/fm.c ../main/patches.c \
 *      ../core/hum.c ../core/demo.c ../core/wav.c -lm -o player_test && ./player_test */
#include "player.h"
#include "hum.h"
#include "demo.h"
#include "wav.h"
#include "fm.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)
#define RATE 48000
static hum_frame_t F[20000];
static int nf;
static void got(const hum_frame_t *f, void *c) { (void)c; F[nf++] = *f; }

int main(void)
{
    player_init(RATE);
    CHECK(player_sound_count() == 7);
    char nm[16];
    for (int i = 0; i < player_sound_count(); i++) { player_sound_name(i, nm, sizeof(nm)); printf("%s%s", i ? ", " : "sounds: ", nm); }
    printf("\n");
    int n;
    float *x = demo_humming(&n);
    hum_analyser_t a;
    hum_analyser_init(&a);
    hum_feed(&a, x, n, got, NULL);
    hum_settings_t s;
    hum_default_settings(&s);
    s.bpm = DEMO_BPM; s.beat1_s = DEMO_BEAT1;
    hum_note_t nt[64];
    hum_result_t r;
    const int k = hum_notes(F, nf, &s, nt, 64, &r);
    player_note_t pn[64];
    for (int i = 0; i < k; i++) { hum_note_place(&nt[i], &s, r.beat1_s, &pn[i].on, &pn[i].off); pn[i].note = nt[i].note; pn[i].vel = nt[i].vel; }
    for (int snd = 0; snd < player_sound_count(); snd++) {
        player_set_sound(snd);
        CHECK(player_play(pn, k, x, n, PLAY_NOTES, 0));
        const int len = (int)(11.0 * RATE);
        float *out = calloc((size_t)len, sizeof(float)), L[64], R[64];
        double first = -1, peak = 0;
        int blocks = 0;
        for (int i = 0; i + 64 <= len; i += 64) {
            player_render(L, R, 64);
            blocks++;
            for (int j = 0; j < 64; j++) {
                out[i + j] = L[j];
                if (!isfinite(L[j])) peak = 99;
                if (fabs(L[j]) > peak) peak = fabs(L[j]);
                if (first < 0 && fabs(L[j]) > 0.005) first = (i + j) / (double)RATE;
            }
        }
        player_sound_name(snd, nm, sizeof(nm));
        printf("%-10s peak %.2f, first sound at %.3f s (beat 1: %.3f), stopped: %s\n", nm, peak, first, DEMO_BEAT1, player_pos() < 0 ? "yes" : "no");
        CHECK(peak > 0.05 && peak < 1.0);
        CHECK(first > DEMO_BEAT1 - 0.01 && first < DEMO_BEAT1 + 0.07);   /* (the strings: a slow start) */
        CHECK(player_pos() < 0 && player_idle());
        if (snd == 0) wav_write("/tmp/humble_notes.wav", out, len, RATE);
        free(out);
    }
    /* the volume: digital, gliding; 0 is silence, 100 never past full scale even with both playing */
    {
        float L[64], R[64];
        double pk[2] = { 0, 0 };
        for (int v = 0; v < 2; v++) {
            player_volume(v ? 100 : 0);
            CHECK(player_play(pn, k, x, n, PLAY_NOTES | PLAY_HUMMING, 0));
            for (int i = 0; i < 4 * RATE; i += 64) {
                player_render(L, R, 64);
                for (int j = 0; j < 64; j++) if (i > 64 * 4 && fabsf(L[j]) > pk[v]) pk[v] = fabsf(L[j]);
            }
            player_stop();
            player_render(L, R, 64);
        }
        printf("volume 0: peak %.4f; volume 100, notes and humming: peak %.3f\n", pk[0], pk[1]);
        CHECK(pk[0] < 1e-6 && pk[1] > 0.3 && pk[1] <= 1.0);
        player_volume(70);
    }
    /* the click: 4 beats at 120 BPM, every half second from the first block; then off by itself */
    {
        float L[64], R[64];
        player_metronome(120, 4);
        double on[8]; int non = 0, quiet = 0;
        for (int i = 0; i < 3 * RATE; i += 64) {
            player_render(L, R, 64);
            for (int j = 0; j < 64; j++) {
                if (fabsf(L[j]) > 0.02f) { if (quiet > RATE / 10 && non < 8) on[non++] = (i + j) / (double)RATE; quiet = 0; }
                else quiet++;
            }
            if (i == 0) quiet = RATE;                   /* (the first click counts from the start) */
        }
        printf("clicks at");
        for (int i = 0; i < non; i++) printf(" %.3f", on[i]);
        printf(" s; beat now %d\n", player_beat());
        CHECK(non == 4 && player_beat() == -1);
        for (int i = 0; i < non && non == 4; i++) CHECK(fabs(on[i] - 0.5 * i) < 0.002);
    }
    /* middle C to hum along to: 261.6 Hz while held, faded in and out (no click), silent after */
    {
        float L[64], R[64], peak = 0, jump = 0, last = 0, after = 0;
        int zc = 0;
        player_tone(60, true);
        for (int i = 0; i < RATE; i += 64) {
            player_render(L, R, 64);
            for (int j = 0; j < 64; j++) {
                if (i > RATE / 10 && ((last < 0) != (L[j] < 0))) zc++;   /* (zero crossings after the fade in) */
                jump = fmaxf(jump, fabsf(L[j] - last));
                last = L[j];
                peak = fmaxf(peak, fabsf(L[j]));
            }
        }
        player_tone(60, false);
        for (int i = 0; i < RATE / 10; i += 64) {
            player_render(L, R, 64);
            for (int j = 0; j < 64; j++) { jump = fmaxf(jump, fabsf(L[j] - last)); last = L[j]; if (i > RATE / 20) after = fmaxf(after, fabsf(L[j])); }
        }
        const double hz = zc / 2.0 / 0.9;
        printf("middle C: %.1f Hz (want 261.6), peak %.3f, largest step %.4f, after letting go %.5f\n", hz, peak, jump, after);
        CHECK(fabs(hz - 261.6) < 2 && peak > 0.05 && jump < 0.02 && after < 1e-6);
    }
    /* the humming and the notes together, then stopped part way */
    CHECK(player_play(pn, k, x, n, PLAY_NOTES | PLAY_HUMMING, 2.0));
    float L[64], R[64];
    for (int i = 0; i < RATE; i += 64) player_render(L, R, 64);
    CHECK(fabs(player_pos() - 3.0) < 0.01 && !player_idle());
    player_stop();
    player_render(L, R, 64);
    CHECK(player_pos() < 0 && player_idle());
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    free(x);
    return fails != 0;
}
