/* The built-in sound: see player.h. */
#include "player.h"
#include "fm.h"
#include "patches.h"
#include "hum.h"
#include <math.h>
#include <string.h>

static float s_rate = 48000;
static uint8_t s_patch[2][FM_VOICE_SIZE];               /* the sound: two, so a change never lands mid-note */
static volatile int s_patch_now, s_sound;

typedef struct { player_note_t n[PLAYER_MAX_NOTES]; int count; const float *hum; int hum_len; int what; double from; } song_t;
static song_t s_song[2];                                /* (the screen fills one; the audio task plays the other) */
static volatile int s_req = -1, s_playing_song = -1;   /* asked for; being played */
static volatile bool s_stop_req, s_hum_used;
static volatile double s_pos = -1;
static volatile int s_preview_note = -1, s_preview_off = -1;
static volatile int s_volume = 70;
static volatile int s_tone_note = 60;
static volatile bool s_tone_on;
static float s_tone_amp, s_tone_ph;                    /* (the audio task's) */

void player_tone(int note, bool on) { if (on) s_tone_note = note; s_tone_on = on; }
static float s_gain_now = -1;                          /* (the audio task's, gliding to the volume's) */

static volatile float s_met_bpm;                       /* the click: asked for (0: none) ... */
static volatile int s_met_beats, s_met_req, s_beat = -1;   /* (s_met_req: 1 start, 2 stop) */
static double s_met_pos, s_met_next;                    /* ... and the audio task's: samples so far, the next beat's */
static int s_met_left, s_click_at = -1;                 /* beats still to come; samples into the click (-1: none) */
static float s_click_hz;

void player_metronome(float bpm, int beats) { s_met_bpm = bpm; s_met_beats = beats; __sync_synchronize(); s_met_req = 1; }
void player_metronome_stop(void) { s_met_req = 2; }
int player_beat(void) { return s_beat; }

static float volume_gain(int v) { const float x = v / 100.0f; return x * x * x; }   /* (about 40 dB from 100 to 10) */
void player_volume(int percent) { s_volume = percent < 0 ? 0 : percent > 100 ? 100 : percent; }
int player_get_volume(void) { return s_volume; }

typedef struct { fm_voice_t v; double off; int note; bool on; unsigned age; } voice_t;
static voice_t s_v[PLAYER_VOICES];
static unsigned s_age;
static int s_next;                                      /* the next note to start */
static double s_t;                                      /* seconds, the song's clock */

void player_init(float rate)
{
    s_rate = rate;
    fm_init(rate);
    fm_click_guard(true);
    memset(s_v, 0, sizeof(s_v));
    player_set_sound(0);
}

int player_sound_count(void) { return patches_count() - 1; }   /* (not INIT VOICE) */
int player_sound(void) { return s_sound; }

void player_sound_name(int i, char *b, int cap)
{
    uint8_t p[FM_VOICE_SIZE];
    patches_get(i, p);
    fm_patch_name(p, b, cap);
    for (int k = (int)strlen(b) - 1; k >= 0 && b[k] == ' '; k--) b[k] = 0;
}

void player_set_sound(int i)
{
    if (i < 0 || i >= player_sound_count()) return;
    const int spare = 1 - s_patch_now;
    patches_get(i, s_patch[spare]);
    s_patch_now = spare;                                /* (the next note starts with it) */
    s_sound = i;
}

bool player_play(const player_note_t *notes, int n, const float *hum, int hum_len, int what, double from)
{
    if (s_req >= 0) return false;
    const int k = s_playing_song == 0 ? 1 : 0;          /* the one not being played */
    song_t *s = &s_song[k];
    s->count = n > PLAYER_MAX_NOTES ? PLAYER_MAX_NOTES : n;
    memcpy(s->n, notes, sizeof(player_note_t) * (size_t)s->count);
    s->hum = hum;
    s->hum_len = hum ? hum_len : 0;
    s->what = what;
    s->from = from;
    s_stop_req = false;
    __sync_synchronize();
    s_req = k;
    return true;
}

void player_stop(void) { s_stop_req = true; }
bool player_idle(void) { return s_req < 0 && !s_hum_used && s_pos < 0; }
double player_pos(void) { return s_pos; }

void player_preview(int note, bool on)
{
    if (on) s_preview_note = note; else s_preview_off = note;
}

static voice_t *free_voice(void)
{
    voice_t *best = &s_v[0];
    for (int i = 0; i < PLAYER_VOICES; i++) {
        if (!s_v[i].v.active) return &s_v[i];
        if (s_v[i].age < best->age) best = &s_v[i];     /* none free: the oldest */
    }
    return best;
}

static void start(int note, int vel, double off)
{
    voice_t *v = free_voice();
    v->v.lfo = NULL;
    fm_voice_on(&v->v, s_patch[s_patch_now], note, vel);
    v->note = note;
    v->off = off;
    v->on = true;
    v->age = ++s_age;
}

static void all_off(void)
{
    for (int i = 0; i < PLAYER_VOICES; i++) if (s_v[i].on) { fm_voice_off(&s_v[i].v); s_v[i].on = false; }
}

void player_render(float *l, float *r, int n)
{
    if (s_stop_req) {
        s_stop_req = false;
        if (s_playing_song >= 0) { all_off(); s_playing_song = -1; s_pos = -1; }
    }
    if (s_req >= 0) {                                   /* a new song: from its start point */
        all_off();
        s_playing_song = s_req;
        __sync_synchronize();
        s_req = -1;
        const song_t *s = &s_song[s_playing_song];
        s_t = s->from;
        s_next = 0;
        while (s_next < s->count && s->n[s_next].on < s_t) s_next++;
    }
    const song_t *s = s_playing_song >= 0 ? &s_song[s_playing_song] : NULL;
    s_hum_used = s && (s->what & PLAY_HUMMING) && s->hum;
    static int lfo_for = -1;                            /* the LFO follows the sound */
    if (lfo_for != s_patch_now) { lfo_for = s_patch_now; fm_lfo_patch(s_patch[lfo_for]); }
    if (s_preview_note >= 0) { start(s_preview_note, 100, 1e30); s_preview_note = -1; }
    if (s_preview_off >= 0) {
        for (int i = 0; i < PLAYER_VOICES; i++) if (s_v[i].on && s_v[i].note == s_preview_off && s_v[i].off > 1e29) { fm_voice_off(&s_v[i].v); s_v[i].on = false; }
        s_preview_off = -1;
    }
    memset(l, 0, sizeof(float) * (size_t)n);
    float blk[FM_BLOCK];
    const double dt = FM_BLOCK / (double)s_rate;
    for (int b = 0; b < n; b += FM_BLOCK) {
        if (s) {                                        /* the notes: starts and ends to the nearest block (0.7 ms) */
            if (s->what & PLAY_NOTES)
                while (s_next < s->count && s->n[s_next].on < s_t + dt) {
                    start(s->n[s_next].note, s->n[s_next].vel, s->n[s_next].off);
                    s_next++;
                }
            for (int i = 0; i < PLAYER_VOICES; i++) if (s_v[i].on && s_v[i].off < s_t + dt) { fm_voice_off(&s_v[i].v); s_v[i].on = false; }
        }
        fm_lfo_block();
        memset(blk, 0, sizeof(blk));
        for (int i = 0; i < PLAYER_VOICES; i++) if (s_v[i].v.active) fm_voice_render(&s_v[i].v, blk);
        for (int k = 0; k < FM_BLOCK; k++) l[b + k] = blk[k] * 5.0f;   /* (a carrier at full: about -16 dB; the volume after) */
        if (s) {
            if (s_hum_used) {                           /* the humming: HUM_RATE, read between its samples */
                const double p0 = s_t * HUM_RATE;      /* (a double once a block; floats for each sample) */
                const int i0 = (int)p0;
                const float f0 = (float)(p0 - i0), inc = (float)HUM_RATE / s_rate;
                for (int k = 0; k < FM_BLOCK; k++) {
                    const float p = f0 + k * inc;
                    const int i = i0 + (int)p;
                    const float fr = p - (int)p;
                    if (i >= 0 && i + 1 < s->hum_len) l[b + k] += (s->hum[i] + (s->hum[i + 1] - s->hum[i]) * fr) * 2.0f;
                }
            }
            s_t += dt;
            bool more = s_next < s->count && (s->what & PLAY_NOTES);
            for (int i = 0; i < PLAYER_VOICES && !more; i++) more = s_v[i].on;
            if (s_hum_used && s_t * HUM_RATE < s->hum_len) more = true;
            if (!more) { s_playing_song = -1; s = NULL; s_hum_used = false; s_pos = -1; }
            else s_pos = s_t;
        }
    }
    if (s_met_req == 1) {                               /* the click: its first beat at the start of this block */
        s_met_req = 0;
        s_met_pos = 0; s_met_next = 0;
        s_met_left = s_met_beats; s_beat = 0;
    } else if (s_met_req == 2) { s_met_req = 0; s_met_left = 0; s_beat = -1; }
    for (int k = 0; k < n; k++) {
        if (s_beat >= 0 && s_met_left != 0 && s_met_pos >= s_met_next) {
            s_click_hz = s_beat % 4 == 0 ? 1760.0f : 1320.0f;   /* (beat 1 of the bar higher) */
            s_click_at = 0;
            s_beat = s_beat + 1;
            if (s_met_left > 0) s_met_left--;
            s_met_next += 60.0 / s_met_bpm * s_rate;
        }
        if (s_beat >= 0) s_met_pos += 1;
        if (s_click_at >= 0) {                          /* a short ping, gone in about 40 ms */
            const float t = s_click_at / s_rate;
            l[k] += 0.35f * expf(-t * 120.0f) * sinf(2 * (float)M_PI * s_click_hz * t);
            if (++s_click_at > (int)(0.06f * s_rate)) s_click_at = -1;
        }
    }
    if (s_beat >= 0 && s_met_left == 0 && s_click_at < 0) s_beat = -1;   /* (all its beats given) */
    if (s_tone_on || s_tone_amp > 0) {                  /* the reference note: in and out over 15 ms, no clicks */
        const float inc = 2 * (float)M_PI * 440.0f * exp2f((s_tone_note - 69) / 12.0f) / s_rate;
        const float want = s_tone_on ? 0.3f : 0, step = 0.3f / (0.015f * s_rate);
        for (int k = 0; k < n; k++) {
            s_tone_amp += s_tone_amp < want ? step : s_tone_amp > want ? -step : 0;
            if (s_tone_amp < 0) s_tone_amp = 0;
            l[k] += s_tone_amp * sinf(s_tone_ph);
            s_tone_ph += inc;
            if (s_tone_ph > 2 * (float)M_PI) s_tone_ph -= 2 * (float)M_PI;
        }
    }
    const float want = volume_gain(s_volume);           /* the volume, over the block: no steps heard */
    if (s_gain_now < 0) s_gain_now = want;
    const float g0 = s_gain_now, dg = (want - g0) / (float)n;
    for (int k = 0; k < n; k++) {
        float x = l[k] * (g0 + dg * (float)(k + 1));
        const float ax = fabsf(x);                      /* over 0.8 (notes and humming both loud): rounded off, not clipped */
        if (ax > 0.8f) x = copysignf(0.8f + 0.2f * tanhf((ax - 0.8f) / 0.2f), x);
        l[k] = x;
    }
    s_gain_now = want;
    memcpy(r, l, sizeof(float) * (size_t)n);
}
