/* humble: humming in a WAV file to notes and a MIDI file, on the PC.
 *   cc -O2 -Wall -I../core humble.c ../core/hum.c -lm -o humble
 *   ./humble take1.wav [-o take1.mid] [-bpm 100] [-beat1 0.6] [-key auto|C|F#|Am ...] [-grid 4]
 *            [-strength 1] [-frames take1.csv]
 * Without -bpm the notes keep their own timing (at 120 BPM in the file). Without -beat1, beat 1 is
 * where the first note starts. -frames writes each 10 ms frame (time, pitch, level, clarity) for a
 * spreadsheet: useful when a take comes out wrong. */
#include "hum.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t u32(const uint8_t *b) { return b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24; }
static uint16_t u16(const uint8_t *b) { return (uint16_t)(b[0] | b[1] << 8); }

/* a WAV (8/16/24/32-bit or float, any rate, mono or stereo) as mono float at its own rate */
static float *read_wav(const char *path, int *n, int *rate)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    const long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc((size_t)sz);
    if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz || sz < 12 || memcmp(b, "RIFF", 4) || memcmp(b + 8, "WAVE", 4)) {
        fclose(f); free(b); return NULL;
    }
    fclose(f);
    int fmt = 0, ch = 0, bits = 0;
    const uint8_t *data = NULL;
    uint32_t dlen = 0;
    for (long o = 12; o + 8 <= sz;) {
        const uint32_t len = u32(b + o + 4);
        if (!memcmp(b + o, "fmt ", 4) && len >= 16) {
            fmt = u16(b + o + 8); ch = u16(b + o + 10); *rate = (int)u32(b + o + 12); bits = u16(b + o + 22);
            if (fmt == 0xFFFE && len >= 26) fmt = u16(b + o + 32);   /* (extensible: the real format) */
        } else if (!memcmp(b + o, "data", 4)) {
            data = b + o + 8;
            dlen = (uint32_t)((long)len <= sz - o - 8 ? (long)len : sz - o - 8);
        }
        o += 8 + len + (len & 1);
    }
    if (!data || ch < 1 || (fmt != 1 && fmt != 3) || bits % 8) { free(b); return NULL; }
    const int bps = bits / 8, frames = (int)(dlen / (uint32_t)(bps * ch));
    float *x = malloc(sizeof(float) * (size_t)(frames ? frames : 1));
    for (int i = 0; i < frames; i++) {
        double s = 0;
        for (int c = 0; c < ch; c++) {
            const uint8_t *p = data + ((size_t)i * ch + c) * bps;
            double v;
            if (fmt == 3 && bits == 32) { float fv; memcpy(&fv, p, 4); v = fv; }
            else if (fmt == 3 && bits == 64) { double dv; memcpy(&dv, p, 8); v = dv; }
            else if (bits == 8) v = (p[0] - 128) / 128.0;
            else if (bits == 16) v = (int16_t)u16(p) / 32768.0;
            else if (bits == 24) v = ((int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 8) / 8388608.0;
            else v = (int32_t)u32(p) / 2147483648.0;
            s += v;
        }
        x[i] = (float)(s / ch);
    }
    free(b);
    *n = frames;
    return x;
}

/* to HUM_RATE: a windowed-sinc low-pass at the new rate's limit, then read between samples */
static float *resample(const float *x, int n, int rate, int *out_n)
{
    if (rate == HUM_RATE) { float *y = malloc(sizeof(float) * (size_t)n); memcpy(y, x, sizeof(float) * (size_t)n); *out_n = n; return y; }
    const double ratio = (double)rate / HUM_RATE, fc = 0.45 / (ratio > 1 ? ratio : 1);
    const int half = 32;
    const int m = (int)((double)n / ratio);
    float *y = malloc(sizeof(float) * (size_t)(m ? m : 1));
    for (int i = 0; i < m; i++) {
        const double c = i * ratio;
        const int c0 = (int)floor(c);
        double s = 0, ws = 0;
        for (int k = c0 - half + 1; k <= c0 + half; k++) {
            if (k < 0 || k >= n) continue;
            const double t = k - c, win = 0.5 + 0.5 * cos(M_PI * t / half);
            const double h = (t == 0 ? 2 * fc : sin(2 * M_PI * fc * t) / (M_PI * t)) * win;
            s += h * x[k]; ws += h;
        }
        y[i] = (float)(ws != 0 ? s / ws : 0);
    }
    *out_n = m;
    return y;
}

typedef struct { hum_frame_t *f; int n, cap; } frames_t;
static void got(const hum_frame_t *f, void *ctx)
{
    frames_t *fs = ctx;
    if (fs->n == fs->cap) { fs->cap = fs->cap ? fs->cap * 2 : 4096; fs->f = realloc(fs->f, sizeof(hum_frame_t) * (size_t)fs->cap); }
    fs->f[fs->n++] = *f;
}

static int parse_key(const char *k, bool *minor)
{
    static const char *const nm[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    static const char *const fl[12] = { "C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B" };
    char b[8];
    snprintf(b, sizeof(b), "%s", k);
    size_t l = strlen(b);
    *minor = l > 1 && b[l - 1] == 'm';
    if (*minor) b[--l] = 0;
    for (int i = 0; i < 12; i++) if (!strcmp(b, nm[i]) || !strcmp(b, fl[i])) return i;
    return -3;
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "use: humble take.wav [-o out.mid] [-bpm N] [-beat1 S] [-key auto|C|Am] [-grid N] [-strength 0..1] [-frames out.csv]\n"); return 2; }
    hum_settings_t s;
    hum_default_settings(&s);
    s.beat1_s = -1;
    const char *in = argv[1], *out = NULL, *csv = NULL;
    char outb[512];
    for (int i = 2; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "-o")) out = argv[i + 1];
        else if (!strcmp(argv[i], "-bpm")) s.bpm = (float)atof(argv[i + 1]);
        else if (!strcmp(argv[i], "-beat1")) s.beat1_s = atof(argv[i + 1]);
        else if (!strcmp(argv[i], "-grid")) s.grid = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "-strength")) s.strength = (float)atof(argv[i + 1]);
        else if (!strcmp(argv[i], "-frames")) csv = argv[i + 1];
        else if (!strcmp(argv[i], "-key")) {
            if (!strcmp(argv[i + 1], "auto")) s.key = -2;
            else if ((s.key = parse_key(argv[i + 1], &s.minor)) < -2) { fprintf(stderr, "key? %s\n", argv[i + 1]); return 2; }
        } else { fprintf(stderr, "what's %s?\n", argv[i]); return 2; }
    }
    if (!out) {
        snprintf(outb, sizeof(outb), "%s", in);
        char *dot = strrchr(outb, '.');
        if (dot) *dot = 0;
        strncat(outb, ".mid", sizeof(outb) - strlen(outb) - 1);
        out = outb;
    }
    int n = 0, rate = 0, m = 0;
    float *x = read_wav(in, &n, &rate);
    if (!x) { fprintf(stderr, "can't read %s as a WAV file\n", in); return 1; }
    float *y = resample(x, n, rate, &m);
    free(x);
    hum_analyser_t *a = malloc(sizeof(*a));
    hum_analyser_init(a);
    frames_t fs = { 0 };
    hum_feed(a, y, m, got, &fs);
    free(a); free(y);
    if (csv) {
        FILE *f = fopen(csv, "w");
        if (f) {
            fprintf(f, "time,pitch,level_db,clarity\n");
            for (int i = 0; i < fs.n; i++) fprintf(f, "%.3f,%.3f,%.1f,%.3f\n", hum_frame_time(i), fs.f[i].pitch, fs.f[i].level, fs.f[i].clarity);
            fclose(f);
        }
    }
    hum_note_t *nt = malloc(sizeof(hum_note_t) * 4096);
    hum_result_t r;
    const int k = hum_notes(fs.f, fs.n, &s, nt, 4096, &r);
    static const char *const nm[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    printf("%s: %.1f s at %d Hz, %d notes. You hummed %+.0f cents off; silence under %.0f dB", in, (double)n / rate, rate, k, r.tuning * 100, r.gate_db);
    if (r.key >= 0) printf("; key %s%s", nm[r.key], r.minor ? " minor" : " major");
    printf(".\n");
    for (int i = 0; i < k; i++) {
        char b[8];
        printf("  %7.3f s  %-4s (hummed %6.2f)  %.3f s  vel %3d", nt[i].on, hum_note_name(nt[i].note, b, sizeof(b)), nt[i].pitch, nt[i].off - nt[i].on, nt[i].vel);
        if (s.bpm > 0) printf("  step %d, %d long", nt[i].q_on, nt[i].q_len);
        printf("\n");
    }
    s.beat1_s = r.beat1_s;
    if (!hum_write_midi(out, nt, k, &s)) { fprintf(stderr, "can't write %s\n", out); return 1; }
    printf("Written %s\n", out);
    free(nt); free(fs.f);
    return 0;
}
