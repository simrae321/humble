/* Reading a WAV file: see wav.h. The data is read a piece at a time, so only the result is held. */
#include "wav.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t u32(const uint8_t *b) { return b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24; }
static uint16_t u16(const uint8_t *b) { return (uint16_t)(b[0] | b[1] << 8); }

float *wav_read(const char *path, int *frames, int *rate, char *err, int errcap)
{
    FILE *f = fopen(path, "rb");
    if (!f) { snprintf(err, (size_t)errcap, "can't open it"); return NULL; }
    uint8_t h[12];
    if (fread(h, 1, 12, f) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) {
        fclose(f); snprintf(err, (size_t)errcap, "not a WAV file"); return NULL;
    }
    int fmt = 0, ch = 0, bits = 0;
    long data_at = -1;
    uint32_t dlen = 0;
    uint8_t c[8], fb[40];
    while (fread(c, 1, 8, f) == 8) {                     /* the chunks, to the data */
        const uint32_t len = u32(c + 4);
        if (!memcmp(c, "fmt ", 4) && len >= 16) {
            const size_t k = len < sizeof(fb) ? len : sizeof(fb);
            if (fread(fb, 1, k, f) != k) break;
            fmt = u16(fb); ch = u16(fb + 2); *rate = (int)u32(fb + 4); bits = u16(fb + 14);
            if (fmt == 0xFFFE && k >= 26) fmt = u16(fb + 24);   /* (extensible: the real format) */
            fseek(f, (long)(len - k + (len & 1)), SEEK_CUR);
        } else if (!memcmp(c, "data", 4)) {
            data_at = ftell(f);
            dlen = len;
            break;
        } else fseek(f, (long)(len + (len & 1)), SEEK_CUR);
    }
    if (data_at < 0 || ch < 1 || ch > 8 || (fmt != 1 && fmt != 3) || bits % 8 || bits < 8 || bits > 64 || *rate < 4000) {
        fclose(f); snprintf(err, (size_t)errcap, "a WAV of a kind it can't read"); return NULL;
    }
    const int bps = bits / 8, fsize = bps * ch;
    long n = (long)(dlen / (uint32_t)fsize);
    if (n > (long)WAV_MAX_SECONDS * *rate) n = (long)WAV_MAX_SECONDS * *rate;
    float *x = malloc(sizeof(float) * (size_t)(n ? n : 1));
    uint8_t *buf = malloc((size_t)fsize * 1024);
    if (!x || !buf) { free(x); free(buf); fclose(f); snprintf(err, (size_t)errcap, "not enough memory"); return NULL; }
    long got = 0;
    while (got < n) {
        const long want = n - got < 1024 ? n - got : 1024;
        const long k = (long)fread(buf, (size_t)fsize, (size_t)want, f);
        for (long i = 0; i < k; i++) {
            double s = 0;
            for (int q = 0; q < ch; q++) {
                const uint8_t *p = buf + i * fsize + q * bps;
                double v;
                if (fmt == 3 && bits == 32) { float fv; memcpy(&fv, p, 4); v = fv; }
                else if (fmt == 3 && bits == 64) { double dv; memcpy(&dv, p, 8); v = dv; }
                else if (bits == 8) v = (p[0] - 128) / 128.0;
                else if (bits == 16) v = (int16_t)u16(p) / 32768.0;
                else if (bits == 24) v = ((int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 8) / 8388608.0;
                else v = (int32_t)u32(p) / 2147483648.0;
                s += v;
            }
            x[got + i] = (float)(s / ch);
        }
        got += k;
        if (k < want) break;                            /* (a file cut short: what there is) */
    }
    free(buf);
    fclose(f);
    *frames = (int)got;
    return x;
}

void (*wav_pause)(void);

#define RS_HALF 32                      /* the filter: 64 taps ... */
#define RS_PHASES 256                   /* ... worked out at 256 points between two samples */
bool wav_read_note(const char *path, char *note, int cap)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    uint8_t h[12], c[8];
    bool found = false;
    if (fread(h, 1, 12, f) == 12 && !memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVE", 4))
        while (fread(c, 1, 8, f) == 8 && memcmp(c, "data", 4)) {
            const uint32_t len = u32(c + 4);
            if (!memcmp(c, "hmbl", 4) && len < 256 && cap > 1) {
                char t[256];
                if (fread(t, 1, len, f) != len) break;
                t[len < 255 ? len : 255] = 0;
                snprintf(note, (size_t)cap, "%s", t);
                found = true;
                break;
            }
            fseek(f, (long)(len + (len & 1)), SEEK_CUR);
        }
    fclose(f);
    return found;
}

float *wav_resample(const float *x, int n, int rate, int to, int *out_n)
{
    const int m = (int)((double)n * to / rate);
    float *y = malloc(sizeof(float) * (size_t)(m ? m : 1));
    if (!y) { *out_n = 0; return NULL; }
    if (rate == to) { memcpy(y, x, sizeof(float) * (size_t)n); *out_n = n; return y; }
    float *tab = malloc(sizeof(float) * RS_PHASES * 2 * RS_HALF);   /* (64 KB, made once; each row adds to 1) */
    if (!tab) { free(y); *out_n = 0; return NULL; }
    const double ratio = (double)rate / to, fc = 0.45 / (ratio > 1 ? ratio : 1);
    for (int p = 0; p < RS_PHASES; p++) {
        const double frac = (double)p / RS_PHASES;
        double sum = 0;
        for (int j = 0; j < 2 * RS_HALF; j++) {
            const double t = (j - RS_HALF + 1) - frac, win = 0.5 + 0.5 * cos(M_PI * t / RS_HALF);
            const double h = (fabs(t) < 1e-9 ? 2 * fc : sin(2 * M_PI * fc * t) / (M_PI * t)) * win;
            tab[p * 2 * RS_HALF + j] = (float)h;
            sum += h;
        }
        for (int j = 0; j < 2 * RS_HALF; j++) tab[p * 2 * RS_HALF + j] = (float)(tab[p * 2 * RS_HALF + j] / sum);
    }
    /* where each output sample falls: a whole sample and 32-bit fraction, stepped without doubles */
    const uint64_t step = (uint64_t)((double)rate / to * 4294967296.0);
    uint64_t pos = 0;
    for (int i = 0; i < m; i++, pos += step) {
        const int c0 = (int)(pos >> 32), p = (int)((pos >> 24) & (RS_PHASES - 1));
        const float *h = tab + p * 2 * RS_HALF;
        float s = 0;
        const int k0 = c0 - RS_HALF + 1;
        if (k0 >= 0 && k0 + 2 * RS_HALF <= n) for (int j = 0; j < 2 * RS_HALF; j++) s += h[j] * x[k0 + j];
        else for (int j = 0; j < 2 * RS_HALF; j++) if (k0 + j >= 0 && k0 + j < n) s += h[j] * x[k0 + j];   /* (the ends) */
        y[i] = s;
        if (wav_pause && (i & 8191) == 8191) wav_pause();
    }
    free(tab);
    *out_n = m;
    return y;
}

bool wav_write(const char *path, const float *x, int n, int rate) { return wav_write_note(path, x, n, rate, NULL); }

bool wav_write_note(const char *path, const float *x, int n, int rate, const char *note)
{
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    const uint32_t dl = (uint32_t)n * 2;
    const uint32_t nl = note ? (uint32_t)((strlen(note) + 2) & ~1u) : 0;   /* (the text, NUL ended, to an even length) */
    uint8_t h[36] = "RIFF\0\0\0\0WAVEfmt \x10\0\0\0\1\0\1\0\0\0\0\0\0\0\0\0\2\0\x10\0";
    const uint32_t v[3] = { 36 + (nl ? 8 + nl : 0) + 8 + dl, (uint32_t)rate, (uint32_t)rate * 2 };
    for (int i = 0; i < 4; i++) { h[4 + i] = (uint8_t)(v[0] >> 8 * i); h[24 + i] = (uint8_t)(v[1] >> 8 * i); h[28 + i] = (uint8_t)(v[2] >> 8 * i); }
    bool ok = fwrite(h, 1, 36, f) == 36;
    if (ok && nl) {
        uint8_t c[8] = { 'h', 'm', 'b', 'l', (uint8_t)nl, (uint8_t)(nl >> 8), 0, 0 };
        char t[256] = { 0 };
        snprintf(t, sizeof(t), "%s", note);
        ok = fwrite(c, 1, 8, f) == 8 && fwrite(t, 1, nl, f) == nl;
    }
    const uint8_t d[8] = { 'd', 'a', 't', 'a', (uint8_t)dl, (uint8_t)(dl >> 8), (uint8_t)(dl >> 16), (uint8_t)(dl >> 24) };
    ok = ok && fwrite(d, 1, 8, f) == 8;
    int16_t b[512];
    for (int i = 0; i < n && ok; i += 512) {
        const int k = n - i < 512 ? n - i : 512;
        for (int j = 0; j < k; j++) { const float s = x[i + j] > 1 ? 1 : x[i + j] < -1 ? -1 : x[i + j]; b[j] = (int16_t)lrintf(s * 32767); }
        ok = fwrite(b, 2, (size_t)k, f) == (size_t)k;
    }
    if (fclose(f) != 0) ok = false;
    return ok;
}
