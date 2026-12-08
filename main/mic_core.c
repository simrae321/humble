/* The microphone's sound to the core: see mic_core.h. */
#include "mic_core.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#define BIG_ALLOC(n) heap_caps_malloc((n), MALLOC_CAP_SPIRAM)
static void mic_core_sleep_ms(int ms) { vTaskDelay(pdMS_TO_TICKS(ms) ? pdMS_TO_TICKS(ms) : 1); }
#else
#define BIG_ALLOC(n) malloc(n)
static void mic_core_sleep_ms(int ms) { (void)ms; }   /* (the PC tests feed from the same thread) */
#endif

/* Down to HUM_RATE: a low-pass at 7 kHz at the microphone's rate (63 taps), then read between its
 * samples. (At 48 kHz every 3rd sample falls exactly on one.) */
#define TAPS 63
static float s_h[TAPS], s_hist[TAPS];
static int s_hpos;
static double s_step = 3, s_out_at = 0;  /* in input samples: the next output's place, and the step */
static double s_in_count;                /* input samples so far */
static float s_prev = 0, s_cur = 0;      /* the last two filtered samples */

static int s_rate = 48000, s_bits = 16, s_bytes = 2, s_ch = 1;
static volatile float s_level = -120;
static float s_lsum;
static int s_lcount;

static float *s_take;
static hum_frame_t *s_fr;
static volatile int s_take_len, s_nf;
static volatile bool s_rec, s_full, s_stop_req, s_stopped;
static int s_cap_frames;
static hum_analyser_t s_an;

void mic_core_format(int rate, int bits, int subframe_bytes, int channels)
{
    s_rate = rate > 0 ? rate : 48000;
    s_bits = bits;
    s_bytes = subframe_bytes > 0 ? subframe_bytes : (bits + 7) / 8;
    s_ch = channels > 0 ? channels : 1;
    const double fc = 7000.0 / s_rate;                  /* (cycles a sample) */
    double sum = 0;
    for (int i = 0; i < TAPS; i++) {
        const double t = i - (TAPS - 1) / 2.0, w = 0.54 - 0.46 * cos(2 * M_PI * i / (TAPS - 1));
        s_h[i] = (float)((t == 0 ? 2 * fc : sin(2 * M_PI * fc * t) / (M_PI * t)) * w);
        sum += s_h[i];
    }
    for (int i = 0; i < TAPS; i++) s_h[i] = (float)(s_h[i] / sum);
    memset(s_hist, 0, sizeof(s_hist));
    s_hpos = 0;
    s_step = (double)s_rate / HUM_RATE;
    s_out_at = 0;
    s_in_count = 0;
}

static void got_frame(const hum_frame_t *f, void *ctx)
{
    (void)ctx;
    if (s_nf < s_cap_frames) { s_fr[s_nf] = *f; s_nf = s_nf + 1; }
}

static void out(float y)                                /* a sample at HUM_RATE */
{
    s_lsum += y * y;
    if (++s_lcount >= HUM_RATE / 20) {                  /* the meter: every 50 ms */
        const float r = sqrtf(s_lsum / s_lcount);
        s_level = r > 1e-6f ? 20 * log10f(r) : -120;
        s_lsum = 0;
        s_lcount = 0;
    }
    if (!s_rec) return;
    if (s_take_len >= MIC_MAX_SECONDS * HUM_RATE) { s_full = true; return; }
    s_take[s_take_len] = y;
    hum_feed(&s_an, &s_take[s_take_len], 1, got_frame, NULL);   /* (the frames as it goes: none to do at Stop) */
    s_take_len = s_take_len + 1;
}

void mic_core_feed(const uint8_t *pcm, int bytes)
{
    if (s_stop_req) { s_rec = false; s_stop_req = false; s_stopped = true; }   /* (Stop: taken here, between samples) */
    const int fsize = s_bytes * s_ch;
    for (int i = 0; i + fsize <= bytes; i += fsize) {
        float x = 0;
        for (int c = 0; c < s_ch; c++) {                /* the channels mixed */
            const uint8_t *p = pcm + i + c * s_bytes;
            int32_t v;
            if (s_bytes == 2) v = (int16_t)(p[0] | p[1] << 8) * 65536;
            else if (s_bytes == 3) v = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24);
            else if (s_bytes >= 4) v = (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24);
            else v = (int32_t)(p[0] - 128) << 24;
            x += (float)v * (1.0f / 2147483648.0f);
        }
        x /= (float)s_ch;
        s_hist[s_hpos] = x;                             /* the low-pass */
        float y = 0;
        int k = s_hpos;
        for (int t = 0; t < TAPS; t++) { y += s_h[t] * s_hist[k]; k = k ? k - 1 : TAPS - 1; }
        s_hpos = (s_hpos + 1) % TAPS;
        s_prev = s_cur;
        s_cur = y;
        s_in_count += 1;
        while (s_out_at <= s_in_count - 1) {            /* outputs between the last two samples */
            const float fr = (float)(s_out_at - (s_in_count - 2));
            out(s_prev + (s_cur - s_prev) * (fr < 0 ? 0 : fr > 1 ? 1 : fr));
            s_out_at += s_step;
        }
    }
}

float mic_core_level(void) { return s_level; }
bool mic_core_recording(void) { return s_rec; }
bool mic_core_full(void) { return s_full; }
double mic_core_seconds(void) { return (double)s_take_len / HUM_RATE; }
const hum_frame_t *mic_core_frames(int *n) { *n = s_nf; return s_fr; }

bool mic_core_record(void)
{
    if (s_rec) return true;
    s_take = BIG_ALLOC(sizeof(float) * (size_t)MIC_MAX_SECONDS * HUM_RATE);
    s_cap_frames = MIC_MAX_SECONDS * HUM_RATE / HUM_HOP + 1;
    s_fr = BIG_ALLOC(sizeof(hum_frame_t) * (size_t)s_cap_frames);
    if (!s_take || !s_fr) { free(s_take); free(s_fr); s_take = NULL; s_fr = NULL; return false; }
    hum_analyser_init(&s_an);
    s_take_len = 0;
    s_nf = 0;
    s_full = false;
    s_rec = true;                                       /* (the feeding task starts taking it from here) */
    return true;
}

void mic_core_stop(float **hum, int *hum_len, hum_frame_t **fr, int *nf)
{
    *hum = NULL; *fr = NULL; *hum_len = 0; *nf = 0;
    if (!s_rec && !s_take) return;
    if (s_rec) {                                        /* the feeding task lets go at its next piece ... */
        s_stopped = false;
        s_stop_req = true;
        for (int i = 0; i < 100 && !s_stopped; i++) mic_core_sleep_ms(2);
        s_stop_req = false;                             /* ... or it isn't feeding (the microphone gone) */
        s_rec = false;
    }
    *hum = s_take; *hum_len = s_take_len;
    *fr = s_fr; *nf = s_nf;
    s_take = NULL; s_fr = NULL;
}
