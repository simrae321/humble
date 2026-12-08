/* humble: humming in a WAV file to notes and a MIDI file, on the PC.
 *   cc -O2 -Wall -I../core humble.c ../core/hum.c ../core/wav.c -lm -o humble
 *   ./humble take1.wav [-o take1.mid] [-bpm 100] [-beat1 0.6] [-key auto|C|F#|Am ...] [-grid 4]
 *            [-strength 1] [-frames take1.csv]
 * Without -bpm the notes keep their own timing (at 120 BPM in the file). Without -beat1, beat 1 is
 * where the first note starts. -frames writes each 10 ms frame (time, pitch, level, clarity) for a
 * spreadsheet: useful when a take comes out wrong. */
#include "hum.h"
#include "wav.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    char err[64];
    float *x = wav_read(in, &n, &rate, err, sizeof(err));
    if (!x) { fprintf(stderr, "%s: %s\n", in, err); return 1; }
    char note[96];                                      /* a take from the device: its tempo, beat 1, grid and key */
    int nb, ng, nk;
    double n1;
    if (s.bpm == 0 && wav_read_note(in, note, sizeof(note)) && sscanf(note, "bpm=%d beat1=%lf grid=%d key=%d", &nb, &n1, &ng, &nk) == 4) {
        s.bpm = (float)nb;
        if (s.beat1_s < 0) s.beat1_s = n1;
        s.grid = ng == 0 ? 0 : ng == 1 ? 2 : 4;
        if (nk && s.key == -1) s.key = -2;
        printf("(recorded at %d BPM, beat 1 at %.3f s: as on the device; -bpm to choose otherwise)\n", nb, n1);
    }
    float *y = wav_resample(x, n, rate, HUM_RATE, &m);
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
