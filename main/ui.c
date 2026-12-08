/* Humble's screen: see ui.h.
 *
 *   HUMBLE   Demo tune: 14 notes, hummed 25 cents sharp    [Record] [Save] [Demo tune] [Recordings]
 *   +------------------------------------------------------------------------------------------+
 *   | the piano roll: the humming's pitch (a faint line) and the notes found (bars), beats and  |
 *   | bars behind; a tap plays the note under the finger                                        |
 *   +------------------------------------------------------------------------------------------+
 *   [Add]  G4: step 8, 4 long  [Pitch v][Pitch ^][< Move][Move >][Shorter][Longer][Delete][Undo]
 *   [Play notes] [Play humming] [Play both] [Stop]            [<] TINE PIANO [>]    Volume ----
 *   Tempo [-] 100 BPM [+]    Grid [Off] [1/8] [1/16]    Key [Off] [Auto]    [Click]    Volume ----
 *   Microphone: MPM-1000U, 48 kHz 16-bit  ====
 *
 * Record: a bar's count-in on the click at the tempo shown, then the take (the click goes on through it
 * unless Click is off) until Stop. Beat 1 is the bar after the count-in. The take is kept on the card
 * as "Take NNN.wav" in the humble folder. Save writes the notes shown (with any fixes) beside it as a MIDI
 * file of the same name ("Take NNN.mid"; the demo's: "Demo tune.mid"), replacing one saved before.
 *
 * Fixing the notes: tap a note to choose it (it sounds, and is outlined), then the row under the roll
 * changes it; Add, then a tap on the roll, puts in a missed one. Tempo, Grid and Key find the notes
 * again, so after an edit they ask for a second tap first.
 *
 * A recording is read and its pitch worked out away from the screen's task (a long one takes a few
 * seconds); the notes are found again whenever a setting changes (that's quick). */
#include "ui.h"
#include "ui_kit.h"
#include "board.h"
#include "player.h"
#include "audio_out.h"
#include "sd.h"
#include "hum.h"
#include "wav.h"
#include "demo.h"
#include "mic.h"
#include "mic_core.h"
#include "notes_edit.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#define NOW_MS() ((long)(esp_timer_get_time() / 1000))
#define BIG_ALLOC(n) heap_caps_malloc((n), MALLOC_CAP_SPIRAM)
static const char *TAG = "ui";
#else
#define BIG_ALLOC(n) malloc(n)
#define NOW_MS() 0L
#endif

#define C_HUM   0x23707C                /* the humming's line (it shows on the notes and off them) */
#define C_NOTE  C_ACCENT
#define MAX_NOTES 1024

#define ROLL_X 56                       /* the roll: note names in the margin to its left */
#define ROLL_Y 76
#define ROLL_W (1008 - ROLL_X)
#define ROLL_H 246
#define TOOL_Y (ROLL_Y + ROLL_H + 8)    /* the row that fixes notes */

static lv_obj_t *s_status, *s_roll, *s_head, *s_sound, *s_bpm, *s_grid[3], *s_key[2], *s_play[3], *s_list;
static lv_obj_t *s_rec, *s_click, *s_mic, *s_meter;
static lv_obj_t *s_add, *s_sel_lbl, *s_ed[6], *s_undo;  /* the row that fixes notes (s_ed: pitch -/+, move -/+, length -/+, delete) */
static lv_obj_t *s_del;
static int s_sel = -1;                  /* the note chosen (-1: none) */
static bool s_adding, s_edited;
static uint32_t s_warned;               /* when Tempo, Grid or Key last warned that edits would go */
static int s_blip = -1;                 /* a note heard after a change, and when it ends */
static uint32_t s_blip_at;
static int s_rec_state;                 /* 0 not recording, 1 the count-in, 2 recording */
static bool s_click_on = true;          /* the click through the take (the count-in always clicks) */
#define COUNT_IN 4
#define REC_LAG 0.015                   /* seconds: the click's way out and the humming's way in, roughly */
static lv_obj_t *s_names[48];
static uint16_t *s_px;                  /* the roll's pixels */

/* what's shown: the humming (HUM_RATE), its frames, the notes found */
static float *s_hum;
static int s_hum_len;
static hum_frame_t *s_fr;
static int s_nf;
static hum_note_t *s_notes;
static int s_n;
static hum_result_t s_res;
static hum_settings_t s_set;
static char s_title[64];
static char s_take[64];                 /* the take's name, for its files ("Take 003", "Demo tune"); "" not yet saved */
static int s_lo = 55, s_hi = 72;        /* the roll's notes, bottom and top */
static double s_len_s = 10;             /* and its length in seconds */
static int s_bpm_v = 100, s_grid_v = 2, s_key_v = 0;   /* tempo; grid off, 1/8, 1/16; key off, auto */
static double s_beat1 = -1;             /* -1: the first note (a recording); the demo knows its own */

/* ---- reading a recording and working out its pitch, away from the screen ---- */

enum { JOB_READ, JOB_WAV, JOB_MIDI };
typedef struct {
    int kind;                           /* read a recording (or make the demo); save the take; save its MIDI file */
    bool save;                          /* (JOB_WAV) */
    char path[160];                     /* "" for the demo tune; the MIDI file's, for JOB_MIDI */
    uint8_t *bytes; size_t nbytes;      /* (JOB_MIDI: the file, made by the screen; the job frees it) */
    char note[96];                      /* the take's settings: written into its WAV (JOB_WAV), read from it (JOB_READ) */
    bool has_note;
    float *hum; int hum_len;
    hum_frame_t *fr; int nf, cap;
    char err[64];
} job_t;
static job_t s_job;
static volatile int s_job_state;        /* 0 none, 1 working, 2 done */

static void got_frame(const hum_frame_t *f, void *ctx)
{
    job_t *j = ctx;
    if (j->nf < j->cap) j->fr[j->nf++] = *f;
}

static void job_run(void *arg)
{
    job_t *j = arg;
    j->err[0] = 0;
    if (j->kind == JOB_MIDI) {                          /* the notes, as a MIDI file */
        char msg[48];
        if (!sd_mount(msg, sizeof(msg))) snprintf(j->err, sizeof(j->err), "%s", msg);
        else {
            FILE *f = fopen(j->path, "wb");
            bool ok = f && fwrite(j->bytes, 1, j->nbytes, f) == j->nbytes;
            if (f && fclose(f) != 0) ok = false;
            if (!ok) snprintf(j->err, sizeof(j->err), "couldn't write it");
            sd_unmount();
        }
        free(j->bytes);
        j->bytes = NULL;
        s_job_state = 2;
        return;
    }
    if (j->save) {                                      /* the next free "Take NNN.wav" */
        char msg[48];
        if (!sd_mount(msg, sizeof(msg))) { snprintf(j->err, sizeof(j->err), "%s", msg); s_job_state = 2; return; }
        FILE *f = NULL;
        for (int k = 1; k < 1000; k++) {
            snprintf(j->path, sizeof(j->path), "%s/Take %03d.wav", SD_DIR, k);
            if ((f = fopen(j->path, "rb")) == NULL) break;
            fclose(f);
        }
        if (!wav_write_note(j->path, j->hum, j->hum_len, HUM_RATE, j->note)) snprintf(j->err, sizeof(j->err), "couldn't write it");
        sd_unmount();
        s_job_state = 2;
        return;
    }
    j->hum = NULL;
    const long t0 = NOW_MS();
    long t_read = 0;
    (void)t_read;                           /* (in the log, on the device only) */
    if (!j->path[0]) j->hum = demo_humming(&j->hum_len);
    else {
        char msg[48];
        if (!sd_mount(msg, sizeof(msg))) snprintf(j->err, sizeof(j->err), "%s", msg);
        else {
            int n = 0, rate = 0;
            float *x = wav_read(j->path, &n, &rate, j->err, sizeof(j->err));
            j->has_note = x && wav_read_note(j->path, j->note, sizeof(j->note));   /* (a take of ours: its tempo and beat 1) */
            sd_unmount();
            t_read = NOW_MS() - t0;
            if (x) {
                j->hum = wav_resample(x, n, rate, HUM_RATE, &j->hum_len);
                free(x);
                if (!j->hum) snprintf(j->err, sizeof(j->err), "not enough memory");
            }
        }
    }
    if (j->hum) {
        j->cap = j->hum_len / HUM_HOP + 1;
        j->fr = BIG_ALLOC(sizeof(hum_frame_t) * (size_t)j->cap);
        hum_analyser_t *a = malloc(sizeof(hum_analyser_t));   /* (2.6 KB, internal RAM: read 92 000 times a frame) */
        j->nf = 0;
        if (j->fr && a) {
            hum_analyser_init(a);
            for (int i = 0; i < j->hum_len; i += HUM_RATE / 4) {   /* a quarter of a second at a time, then a pause */
                hum_feed(a, j->hum + i, j->hum_len - i < HUM_RATE / 4 ? j->hum_len - i : HUM_RATE / 4, got_frame, j);
                if (wav_pause) wav_pause();
            }
        } else {
            snprintf(j->err, sizeof(j->err), "not enough memory");
            free(j->hum); j->hum = NULL;
            free(j->fr); j->fr = NULL;
        }
        free(a);
#ifdef ESP_PLATFORM
        ESP_LOGI(TAG, "%s: %.1f s of humming, %d frames; read in %ld ms, all done in %ld ms",
                 j->path[0] ? j->path : "the demo tune", (double)j->hum_len / HUM_RATE, j->nf, t_read, NOW_MS() - t0);
#endif
    } else if (!j->err[0]) snprintf(j->err, sizeof(j->err), "not enough memory");
    s_job_state = 2;
}

#ifdef ESP_PLATFORM
static TaskHandle_t s_worker;
static void pause_a_tick(void) { vTaskDelay(1); }   /* (the idle task and the start-up get their turn) */
static void worker(void *arg)                   /* (made once and kept: a PSRAM-stack task mustn't delete itself) */
{
    (void)arg;
    wav_pause = pause_a_tick;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        job_run(&s_job);
    }
}
#endif

static void job_go(void);
static void job_start(const char *path)
{
    if (s_job_state == 1) return;
    s_job.kind = JOB_READ;
    s_job.save = false;
    s_job.has_note = false;
    snprintf(s_job.path, sizeof(s_job.path), "%s", path ? path : "");
    job_go();
}
static void job_save(void)                              /* the take now shown, to the card */
{
    if (s_job_state == 1 || !s_hum) return;
    s_job.kind = JOB_WAV;
    s_job.save = true;
    snprintf(s_job.note, sizeof(s_job.note), "bpm=%d beat1=%.4f grid=%d key=%d", s_bpm_v, s_beat1, s_grid_v, s_key_v);
    s_job.hum = s_hum;                                  /* (only read; the screen keeps it) */
    s_job.hum_len = s_hum_len;
    job_go();
}
static void job_go(void)
{
    s_job_state = 1;
    if (s_job.kind == JOB_READ) lv_label_set_text(s_status, s_job.path[0] ? "Reading the recording ..." : "Making the demo tune ...");
#ifdef ESP_PLATFORM
    /* (on core 0 with the screen, below it: the sound on core 1 is never held up; it pauses a tick
     * every quarter second of humming, so the idle task's watchdog is fed) */
    if (!s_worker && xTaskCreatePinnedToCoreWithCaps(worker, "hum", 8192, NULL, 1, &s_worker, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
        s_worker = NULL;
        s_job_state = 0;
        lv_label_set_text(s_status, "Couldn't start reading it (memory)");
        return;
    }
    xTaskNotifyGive(s_worker);
#else
    job_run(&s_job);
#endif
}

/* ---- the notes, found again from the frames with the settings shown ---- */

static void settings_from_screen(void)
{
    hum_default_settings(&s_set);
    s_set.bpm = (float)s_bpm_v;
    s_set.grid = s_grid_v == 0 ? 0 : s_grid_v == 1 ? 2 : 4;
    s_set.beat1_s = s_beat1;
    s_set.key = s_key_v ? -2 : -1;
}

static void draw_roll(void);
static void show_tools(void);

static void find_notes(void)
{
    if (!s_fr) return;
    settings_from_screen();
    s_n = hum_notes(s_fr, s_nf, &s_set, s_notes, MAX_NOTES, &s_res);
    s_sel = -1;                                         /* a fresh list: nothing chosen, no edits */
    s_adding = false;
    s_edited = false;
    ned_undo_clear();
    static const char *const nm[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    char b[160], k[24] = "";
    if (s_res.key >= 0) snprintf(k, sizeof(k), ", in %s %s", nm[s_res.key], s_res.minor ? "minor" : "major");
    const int c = (int)(s_res.tuning * 100 + (s_res.tuning >= 0 ? 0.5f : -0.5f));
    snprintf(b, sizeof(b), "%s: %d note%s%s. Hummed %d cents %s.", s_title, s_n, s_n == 1 ? "" : "s", k,
             c < 0 ? -c : c, c < 0 ? "flat" : "sharp");
    if (s_n == 0) snprintf(b, sizeof(b), "%s: no notes found (too quiet, or no clear pitch?)", s_title);
    lv_label_set_text(s_status, b);
    draw_roll();
    show_tools();
}

/* ---- the piano roll ---- */

static inline uint16_t px(uint32_t rgb) { return lv_color_to_u16(lv_color_hex(rgb)); }
static void rect(int x0, int y0, int x1, int y1, uint16_t c)
{
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > ROLL_W) x1 = ROLL_W;
    if (y1 > ROLL_H) y1 = ROLL_H;
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) s_px[y * ROLL_W + x] = c;
}
static int t_x(double t) { return (int)(t / s_len_s * ROLL_W); }
static float row_h(void) { return (float)ROLL_H / (float)(s_hi - s_lo + 1); }
static int n_y(float note) { return (int)((s_hi - note) * row_h()); }   /* the top of a note's row (its bottom: n_y(note - 1)) */

static void draw_roll(void)
{
    if (!s_px) return;
    /* the range: the notes and the humming, a little room around them, at least an octave and a half */
    int lo = 127, hi = 0;
    for (int i = 0; i < s_n; i++) { if (s_notes[i].note < lo) lo = s_notes[i].note; if (s_notes[i].note > hi) hi = s_notes[i].note; }
    if (lo > hi && s_nf > 0) {                          /* no notes (yet): from the humming */
        for (int i = 0; i < s_nf; i++) {
            const hum_frame_t *f = &s_fr[i];
            if (f->pitch <= 0 || f->level < s_res.gate_db || f->clarity < 0.6f) continue;
            const int k = (int)(f->pitch + 0.5f);
            if (k < lo) lo = k;
            if (k > hi) hi = k;
        }
    }
    if (lo > hi) { lo = 55; hi = 72; }
    lo -= 2; hi += 2;
    if (s_edited) { if (s_lo < lo) lo = s_lo; if (s_hi > hi) hi = s_hi; }   /* (while fixing: it only grows, so rows stay under the finger) */
    while (hi - lo + 1 < 18) { lo--; if (hi - lo + 1 < 18) hi++; }
    if (hi - lo + 1 > 48) hi = lo + 47;
    s_lo = lo; s_hi = hi;
    s_len_s = s_hum_len > 0 ? (double)s_hum_len / HUM_RATE : 10;
    if (s_rec_state) s_len_s = s_len_s + 2 < 10 ? 10 : s_len_s + 2;   /* (recording: room ahead) */
    if (s_len_s < 2) s_len_s = 2;
    const float rh = row_h();
    for (int k = lo; k <= hi; k++) {                    /* the rows: darker for the black keys */
        static const bool black[12] = { 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0 };
        rect(0, n_y((float)k), ROLL_W, n_y((float)k - 1), px(black[k % 12] ? 0x14191E : 0x1A2026));
        if (k % 12 == 0) rect(0, n_y((float)k - 1) - 1, ROLL_W, n_y((float)k - 1), px(C_LINE));
    }
    if (s_set.bpm > 0) {                                /* the beats, and every 4th (a bar) brighter */
        const double spb = 60.0 / s_set.bpm, b1 = s_res.beat1_s;
        for (int b = (int)(-b1 / spb) - 1; b1 + b * spb < s_len_s; b++) {
            const int x = t_x(b1 + b * spb);
            rect(x, 0, x + 1, ROLL_H, px(b % 4 == 0 ? 0x3A4550 : 0x262E36));
        }
    }
    for (int i = 0; i < s_n; i++) {                     /* the notes: brighter for louder */
        double on, off;
        hum_note_place(&s_notes[i], &s_set, s_res.beat1_s, &on, &off);
        const int x0 = t_x(on), x1 = t_x(off) < x0 + 3 ? x0 + 3 : t_x(off), y0 = n_y((float)s_notes[i].note) + 1, y1 = n_y((float)s_notes[i].note - 1) - 1;
        const lv_color_t c = lv_color_mix(lv_color_hex(C_NOTE), lv_color_hex(0x1A2026), (uint8_t)(120 + s_notes[i].vel));
        rect(x0, y0, x1 - 1, y1, lv_color_to_u16(c));
        rect(x0, y0, x0 + 2, y1, px(0xFFFFFF));         /* (its start, clear even when notes touch) */
    }
    if (s_sel >= 0 && s_sel < s_n) {                    /* the note chosen: outlined, over the others */
        double on, off;
        hum_note_place(&s_notes[s_sel], &s_set, s_res.beat1_s, &on, &off);
        const int x0 = t_x(on) - 2, x1 = (t_x(off) < t_x(on) + 3 ? t_x(on) + 3 : t_x(off)) + 2;
        const int y0 = n_y((float)s_notes[s_sel].note) - 1, y1 = n_y((float)s_notes[s_sel].note - 1) + 1;
        const uint16_t w = px(0xFFFFFF), f = px(0xFFD27A);
        rect(x0, y0, x1, y1, w);
        rect(x0 + 2, y0 + 2, x1 - 2, y1 - 2, f);
    }
    const uint16_t ch = px(C_HUM);                      /* the humming over them: where it had a pitch */
    for (int i = 0; i < s_nf; i++) {
        const hum_frame_t *f = &s_fr[i];
        if (f->pitch <= 0 || f->level < s_res.gate_db || f->clarity < 0.6f) continue;
        const int x = t_x(hum_frame_time(i)), y = (int)((s_hi + 0.5f - (f->pitch - s_res.tuning)) * rh);
        rect(x, y - 1, x + 2, y + 1, ch);
    }
    lv_obj_invalidate(s_roll);
    for (int k = 0; k < 48; k++) {                      /* the note names: all of them, or the Cs when crowded */
        const int note = s_lo + k;
        const bool show = note <= s_hi && (rh >= 12 || note % 12 == 0);
        if (!show) { lv_obj_add_flag(s_names[k], LV_OBJ_FLAG_HIDDEN); continue; }
        char b[8];
        lv_label_set_text(s_names[k], hum_note_name(note, b, sizeof(b)));
        lv_obj_set_y(s_names[k], ROLL_Y + n_y((float)note) + (int)(rh / 2) - 7);
        lv_obj_remove_flag(s_names[k], LV_OBJ_FLAG_HIDDEN);
    }
}

static int s_preview = -1;              /* a note held under a finger on the roll */
static bool s_held_note;                /* the finger went down on a note (or added one): no sliding through the rows */
static void edited(void);
static void roll_cb(lv_event_t *e)
{
    const lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING) {
        lv_point_t p;
        lv_indev_get_point(lv_indev_active(), &p);
        lv_area_t a;
        lv_obj_get_coords(s_roll, &a);
        const int note = s_hi - (int)((p.y - a.y1) / row_h());
        if (code == LV_EVENT_PRESSED && s_fr && !s_rec_state) {
            const double t = (double)(p.x - a.x1) / ROLL_W * s_len_s;
            s_held_note = false;
            if (s_adding) {                             /* a missed note, here */
                ned_undo_push(s_notes, s_n);
                const int i = ned_add(s_notes, &s_n, MAX_NOTES, t, note, &s_set, s_res.beat1_s);
                if (i >= 0) { s_sel = i; s_held_note = true; }
                s_adding = false;
                edited();
            } else {                                    /* a note chosen, or none */
                const int i = ned_hit(s_notes, s_n, &s_set, s_res.beat1_s, t, note, 6.0 * s_len_s / ROLL_W);
                if (i != s_sel) { s_sel = i; draw_roll(); show_tools(); }
                s_held_note = i >= 0;
            }
        } else if (s_held_note) return;
        if (note == s_preview) return;
        if (s_preview >= 0) player_preview(s_preview, false);
        s_preview = note;
        player_preview(note, true);
    } else if ((code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) && s_preview >= 0) {
        player_preview(s_preview, false);
        s_preview = -1;
    }
}

/* ---- playing ---- */

static player_note_t *s_pn;
static void play(int what)
{
    if (!s_hum || s_rec_state) return;
    player_stop();
    for (int i = 0; i < 50 && !player_idle(); i++) lv_delay_ms(2);   /* (the last one let go: a few ms) */
    for (int i = 0; i < s_n; i++) {
        hum_note_place(&s_notes[i], &s_set, s_res.beat1_s, &s_pn[i].on, &s_pn[i].off);
        s_pn[i].note = s_notes[i].note;
        s_pn[i].vel = s_notes[i].vel;
    }
    double from = s_n ? s_pn[0].on - 0.3 : 0;           /* (from just before the first note) */
    if (what & PLAY_HUMMING || from < 0) from = 0;
    player_play(s_pn, s_n, s_hum, s_hum_len, what, from);
}
static void play_cb(lv_event_t *e) { play((int)(intptr_t)lv_event_get_user_data(e)); }
static void middle_c_cb(lv_event_t *e)                  /* held: middle C to hum along to */
{
    const lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) player_tone(60, true);
    else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) player_tone(60, false);
}
static void stop_cb(lv_event_t *e) { (void)e; player_stop(); }

/* ---- the settings ---- */

/* the sound and the volume, kept for next time (NVS "humble") */
static void keep(const char *key, int v)
{
#ifdef ESP_PLATFORM
    nvs_handle_t h;
    if (nvs_open("humble", NVS_READWRITE, &h) == ESP_OK) { nvs_set_i32(h, key, v); nvs_commit(h); nvs_close(h); }
#else
    (void)key; (void)v;
#endif
}
static int kept(const char *key, int dflt)
{
    int32_t v = dflt;
#ifdef ESP_PLATFORM
    nvs_handle_t h;
    if (nvs_open("humble", NVS_READONLY, &h) == ESP_OK) { nvs_get_i32(h, key, &v); nvs_close(h); }
#endif
    return (int)v;
}
static void lit(lv_obj_t *b, bool on)
{
    lv_obj_set_style_bg_color(b, lv_color_hex(on ? C_ACCENT : C_KEY), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(b, 0), lv_color_hex(on ? C_BG : C_TEXT), 0);
}
static void show_settings(void)
{
    char b[40];
    player_sound_name(player_sound(), b, sizeof(b));
    lv_label_set_text(s_sound, b);
    snprintf(b, sizeof(b), "%d BPM", s_bpm_v);
    lv_label_set_text(s_bpm, b);
    for (int i = 0; i < 3; i++) lit(s_grid[i], i == s_grid_v);
    for (int i = 0; i < 2; i++) lit(s_key[i], i == s_key_v);
    lit(s_click, s_click_on);
}
static void sound_cb(lv_event_t *e)
{
    const int n = player_sound_count(), d = (int)(intptr_t)lv_event_get_user_data(e);
    player_set_sound((player_sound() + d + n) % n);
    keep("sound", player_sound());
    show_settings();
}
/* Tempo, Grid and Key find the notes again: after an edit, the first tap only warns */
static bool edits_may_go(void)
{
    if (!s_edited || (s_warned && lv_tick_elaps(s_warned) < 4000)) { s_warned = 0; return true; }
    s_warned = lv_tick_get();
    lv_label_set_text(s_status, "That finds the notes again, and your edits would go: tap it again to go ahead (or Undo them first)");
    return false;
}
static void bpm_cb(lv_event_t *e)
{
    if (!edits_may_go()) return;
    s_bpm_v += (int)(intptr_t)lv_event_get_user_data(e);
    s_bpm_v = s_bpm_v < 40 ? 40 : s_bpm_v > 240 ? 240 : s_bpm_v;
    show_settings();
    find_notes();
}
static void grid_cb(lv_event_t *e) { if (!edits_may_go()) return; s_grid_v = (int)(intptr_t)lv_event_get_user_data(e); show_settings(); find_notes(); }
static void key_cb(lv_event_t *e) { if (!edits_may_go()) return; s_key_v = (int)(intptr_t)lv_event_get_user_data(e); show_settings(); find_notes(); }

/* ---- fixing the notes ---- */

static void blip(int note)                              /* a changed note heard for a moment */
{
    if (s_blip >= 0) player_preview(s_blip, false);
    s_blip = note;
    s_blip_at = lv_tick_get();
    player_preview(note, true);
}

static void show_tools(void)
{
    if (!s_add) return;
    const bool chosen = s_sel >= 0 && s_sel < s_n && !s_rec_state;
    char b[48] = "Tap a note to fix it";
    if (s_adding) snprintf(b, sizeof(b), "Tap where it goes");
    else if (chosen) {
        char nb[8];
        const hum_note_t *n = &s_notes[s_sel];
        hum_note_name(n->note, nb, sizeof(nb));
        if (s_set.bpm > 0 && s_set.grid > 0) snprintf(b, sizeof(b), "%s  step %d, %d long", nb, n->q_on, n->q_len);
        else snprintf(b, sizeof(b), "%s  %.2f s, %.2f long", nb, n->on, n->off - n->on);
    }
    lv_label_set_text(s_sel_lbl, b);
    for (int i = 0; i < 6; i++) lv_obj_set_style_opa(s_ed[i], chosen ? LV_OPA_COVER : LV_OPA_40, 0);
    lv_obj_set_style_opa(s_del, chosen ? LV_OPA_COVER : LV_OPA_40, 0);
    lv_obj_set_style_opa(s_undo, ned_undo_depth() ? LV_OPA_COVER : LV_OPA_40, 0);
    lv_obj_set_style_opa(s_add, s_fr && !s_rec_state ? LV_OPA_COVER : LV_OPA_40, 0);
    lv_obj_set_style_bg_color(s_add, lv_color_hex(s_adding ? C_ACCENT : C_KEY), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(s_add, 0), lv_color_hex(s_adding ? C_BG : C_TEXT), 0);
}

static void edited(void)                                /* after a change: shown, and the status says so */
{
    s_edited = ned_undo_depth() > 0;
    s_warned = 0;
    char b[120];
    snprintf(b, sizeof(b), "%s: %d note%s%s", s_title, s_n, s_n == 1 ? "" : "s", s_edited ? " (edited)" : "");
    lv_label_set_text(s_status, b);
    draw_roll();
    show_tools();
}

static void tool_cb(lv_event_t *e)                      /* pitch, move, length (-/+), delete */
{
    const int k = (int)(intptr_t)lv_event_get_user_data(e);
    if (s_sel < 0 || s_sel >= s_n || s_rec_state) return;
    ned_undo_push(s_notes, s_n);
    switch (k) {
    case 0: s_sel = ned_pitch(s_notes, s_n, s_sel, -1); break;
    case 1: s_sel = ned_pitch(s_notes, s_n, s_sel, 1); break;
    case 2: s_sel = ned_move(s_notes, s_n, s_sel, -1, &s_set, s_res.beat1_s); break;
    case 3: s_sel = ned_move(s_notes, s_n, s_sel, 1, &s_set, s_res.beat1_s); break;
    case 4: s_sel = ned_length(s_notes, s_n, s_sel, -1, &s_set); break;
    case 5: s_sel = ned_length(s_notes, s_n, s_sel, 1, &s_set); break;
    case 6: s_sel = ned_delete(s_notes, &s_n, s_sel); break;
    }
    if (k <= 1 && s_sel >= 0) blip(s_notes[s_sel].note);   /* (a new pitch: heard) */
    edited();
}

static void add_cb(lv_event_t *e)
{
    (void)e;
    if (!s_fr || s_rec_state) return;
    s_adding = !s_adding;
    show_tools();
}

static void undo_cb(lv_event_t *e)
{
    (void)e;
    if (s_rec_state || !ned_undo_pop(s_notes, &s_n, MAX_NOTES)) return;
    s_sel = -1;
    edited();
}
static void volume_cb(lv_event_t *e)
{
    lv_obj_t *s = lv_event_get_target_obj(e);
    player_volume(lv_slider_get_value(s));              /* (heard as it moves; kept when let go) */
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) keep("volume", lv_slider_get_value(s));
}

/* ---- the recordings on the card (humble/ on it) ---- */

static void demo_cb(lv_event_t *e) { (void)e; if (!s_rec_state) job_start(NULL); }
static void list_close(void) { if (s_list) { lv_obj_delete(s_list); s_list = NULL; } }
static void list_close_cb(lv_event_t *e) { (void)e; list_close(); }
static char s_files[16][96];
static void file_cb(lv_event_t *e)
{
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    char path[160];
    snprintf(path, sizeof(path), "%s/%s", SD_DIR, s_files[i]);
    snprintf(s_title, sizeof(s_title), "%s", s_files[i]);
    list_close();
    job_start(path);
}
static void open_cb(lv_event_t *e)
{
    (void)e;
    if (s_rec_state) return;
    list_close();
    s_list = kit_box(lv_layer_top(), 0, 0, 1024, 600, C_BG);
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_CLICKABLE);
    kit_text(s_list, 24, 20, &lv_font_montserrat_28, C_ACCENT, "Recordings");
    kit_button(s_list, 1024 - 24 - 140, 14, 140, 50, "Cancel", list_close_cb, NULL);
    char msg[48];
    int n = 0;
    if (!sd_mount(msg, sizeof(msg))) {
        kit_text(s_list, 24, 90, &lv_font_montserrat_22, C_TEXT, msg);
        return;
    }
    DIR *d = opendir(SD_DIR);
    struct dirent *de;
    while (d && (de = readdir(d)) != NULL && n < 16) {
        const size_t l = strlen(de->d_name);
        if (l > 4 && l < sizeof(s_files[0]) && !strcasecmp(de->d_name + l - 4, ".wav") && de->d_name[0] != '.')
            snprintf(s_files[n++], sizeof(s_files[0]), "%s", de->d_name);
    }
    if (d) closedir(d);
    sd_unmount();
    for (int i = 0; i < n; i++) {                       /* (in name order) */
        for (int j = i + 1; j < n; j++) if (strcasecmp(s_files[j], s_files[i]) < 0) {
            char t[96]; memcpy(t, s_files[i], sizeof(t)); memcpy(s_files[i], s_files[j], sizeof(t)); memcpy(s_files[j], t, sizeof(t));
        }
    }
    if (!n) {
        kit_text(s_list, 24, 90, &lv_font_montserrat_22, C_TEXT, "No recordings yet.");
        kit_text(s_list, 24, 130, &lv_font_montserrat_16, C_DIM,
                 "Put WAV files of humming in the humble folder on the card (any rate, mono or stereo).");
        return;
    }
    for (int i = 0; i < n; i++) {
        lv_obj_t *b = kit_button(s_list, 24 + (i % 2) * 492, 84 + (i / 2) * 62, 484, 54, s_files[i], file_cb, (void *)(intptr_t)i);
        lv_obj_t *l = lv_obj_get_child(b, 0);
        lv_obj_set_width(l, 460);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    }
}

/* ---- recording ---- */

static void click_cb(lv_event_t *e) { (void)e; s_click_on = !s_click_on; keep("click", s_click_on); show_settings(); }

static void let_go_of_take(void)                        /* (the one shown: nothing may be playing it) */
{
    player_stop();
    for (int i = 0; i < 50 && !player_idle(); i++) lv_delay_ms(2);
    free(s_hum); s_hum = NULL; s_hum_len = 0;
    free(s_fr); s_fr = NULL; s_nf = 0;
    s_n = 0;
    s_sel = -1; s_adding = false; s_edited = false;
    ned_undo_clear();
    show_tools();
}

static void rec_stop(void)
{
    if (!s_rec_state) return;
    player_metronome_stop();
    float *h; int hl, nf; hum_frame_t *f;
    s_fr = NULL; s_nf = 0;                              /* (the live frames were the take's own) */
    mic_core_stop(&h, &hl, &f, &nf);
    s_rec_state = 0;
    lv_label_set_text(lv_obj_get_child(s_rec, 0), "Record");
    lit(s_rec, false);
    if (!h || hl < HUM_RATE / 2) {
        free(h); free(f);
        lv_label_set_text(s_status, "Nothing recorded");
        draw_roll();
        return;
    }
    s_hum = h; s_hum_len = hl;
    s_fr = f; s_nf = nf;
    snprintf(s_title, sizeof(s_title), "The take");
    s_take[0] = 0;                                      /* (named when its WAV is saved) */
    find_notes();
    job_save();
}

static void rec_cb(lv_event_t *e)
{
    (void)e;
    if (s_rec_state) { rec_stop(); return; }
    mic_info_t mi;
    mic_info(&mi);
    if (!mi.connected) { lv_label_set_text(s_status, "No microphone: plug the USB microphone into the USB-A port"); return; }
    if (s_job_state == 1) return;
    let_go_of_take();
    if (!mic_core_record()) { lv_label_set_text(s_status, "Not enough memory to record"); return; }
    s_rec_state = 1;
    s_beat1 = COUNT_IN * 60.0 / s_bpm_v + REC_LAG;      /* beat 1: the bar after the count-in */
    settings_from_screen();
    s_res = (hum_result_t){ 0, -1, false, -45, s_beat1 };   /* (the live view: no notes yet) */
    player_metronome((float)s_bpm_v, s_click_on ? -1 : COUNT_IN);
    lv_label_set_text(lv_obj_get_child(s_rec, 0), LV_SYMBOL_STOP "  Stop");
    lit(s_rec, true);
    lv_obj_set_style_bg_color(s_rec, lv_color_hex(0xE0504A), 0);
}

static void rec_tick(void)
{
    static uint32_t drawn;
    mic_info_t mi;
    mic_info(&mi);
    char b[96];
    if (mi.connected) snprintf(b, sizeof(b), "Microphone: %s, %d kHz %d-bit", mi.name[0] ? mi.name : "USB", mi.rate / 1000, mi.bits);
    else snprintf(b, sizeof(b), "No microphone (USB-A port)");
    if (strcmp(b, lv_label_get_text(s_mic))) lv_label_set_text(s_mic, b);
    const float lv = mi.connected ? mic_core_level() : -60;
    lv_bar_set_value(s_meter, (int)(lv < -60 ? -60 : lv > 0 ? 0 : lv), LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_meter, lv_color_hex(lv > -3 ? 0xE0504A : C_OK), LV_PART_INDICATOR);
    if (!s_rec_state) return;
    if (!mi.connected || mic_core_full()) {             /* unplugged, or the longest take: stop there */
        rec_stop();
        return;
    }
    const double secs = mic_core_seconds();
    const int beat = player_beat();
    if (s_rec_state == 1 && secs >= s_beat1) s_rec_state = 2;
    if (s_rec_state == 1) snprintf(b, sizeof(b), "Count-in ... %d", beat < 1 ? 1 : beat > COUNT_IN ? COUNT_IN : beat);
    else snprintf(b, sizeof(b), "Recording %d:%02d  -  hum now; Stop when done", (int)(secs - s_beat1) / 60, (int)(secs - s_beat1) % 60);
    if (strcmp(b, lv_label_get_text(s_status))) lv_label_set_text(s_status, b);
    if (lv_tick_elaps(drawn) >= 200) {                  /* the humming so far, five times a second */
        drawn = lv_tick_get();
        s_fr = (hum_frame_t *)mic_core_frames(&s_nf);
        s_hum_len = (int)(secs * HUM_RATE);
        draw_roll();
        lv_obj_set_x(s_head, ROLL_X + t_x(secs));
        lv_obj_remove_flag(s_head, LV_OBJ_FLAG_HIDDEN);
    }
}

/* ---- Save: the notes shown, as a MIDI file beside the take ---- */

static void save_cb(lv_event_t *e)
{
    (void)e;
    if (s_rec_state) return;
    if (!s_fr || s_n == 0) { lv_label_set_text(s_status, "No notes to save"); return; }
    if (s_job_state == 1 || !s_take[0]) { lv_label_set_text(s_status, "Busy saving or reading: Save again in a moment"); return; }
    hum_settings_t ms = s_set;                          /* where the notes play: as shown on the roll */
    ms.beat1_s = s_res.beat1_s;
    const size_t need = hum_midi_bytes(NULL, 0, s_notes, s_n, &ms);
    uint8_t *b = malloc(need);
    if (!b) { lv_label_set_text(s_status, "Not enough memory to save"); return; }
    hum_midi_bytes(b, need, s_notes, s_n, &ms);
    s_job.kind = JOB_MIDI;
    s_job.save = false;
    s_job.bytes = b;
    s_job.nbytes = need;
    snprintf(s_job.path, sizeof(s_job.path), "%s/%s.mid", SD_DIR, s_take);
    lv_label_set_text(s_status, "Saving ...");
    job_go();
}

/* ---- every 30 ms: a finished reading taken in, and the play head ---- */

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    if (s_job_state == 2 && s_job.kind == JOB_MIDI) {
        s_job_state = 0;
        char b[160];
        const char *nm = strrchr(s_job.path, '/');
        if (s_job.err[0]) snprintf(b, sizeof(b), "The MIDI file wasn't saved: %s", s_job.err);
        else snprintf(b, sizeof(b), "Saved %s: %d note%s", nm ? nm + 1 : s_job.path, s_n, s_n == 1 ? "" : "s");
        lv_label_set_text(s_status, b);
    } else if (s_job_state == 2 && s_job.kind == JOB_WAV) {
        s_job_state = 0;
        char b[160];
        const char *nm = strrchr(s_job.path, '/');
        nm = nm ? nm + 1 : s_job.path;
        if (s_job.err[0]) {
            snprintf(b, sizeof(b), "%s: notes found, but not saved (%s)", s_title, s_job.err);
            snprintf(s_take, sizeof(s_take), "Unsaved take");   /* (Save will still try: a card may go in) */
        } else {
            snprintf(b, sizeof(b), "%s  (saved as %s)", lv_label_get_text(s_status), nm);
            snprintf(s_take, sizeof(s_take), "%.*s", (int)(strlen(nm) > 4 ? strlen(nm) - 4 : strlen(nm)), nm);   /* (its name, for Save) */
        }
        lv_label_set_text(s_status, b);
    } else if (s_job_state == 2) {
        s_job_state = 0;
        if (!s_job.hum) {
            char b[120];
            snprintf(b, sizeof(b), "Couldn't read %s: %s", s_title, s_job.err);
            lv_label_set_text(s_status, b);
        } else {
            player_stop();
            for (int i = 0; i < 50 && !player_idle(); i++) lv_delay_ms(2);   /* (the old humming let go) */
            free(s_hum);
            free(s_fr);
            s_hum = s_job.hum; s_hum_len = s_job.hum_len;
            s_fr = s_job.fr; s_nf = s_job.nf;
            s_beat1 = s_job.path[0] ? -1 : DEMO_BEAT1;
            int bpm, grid, key;
            double b1;
            if (s_job.path[0] && s_job.has_note && sscanf(s_job.note, "bpm=%d beat1=%lf grid=%d key=%d", &bpm, &b1, &grid, &key) == 4
                && bpm >= 40 && bpm <= 240 && b1 >= 0 && grid >= 0 && grid <= 2 && key >= 0 && key <= 1) {
                s_bpm_v = bpm; s_beat1 = b1; s_grid_v = grid; s_key_v = key;   /* (as it was recorded: on its own count-in) */
                show_settings();
            }
            if (!s_job.path[0]) { snprintf(s_title, sizeof(s_title), "Demo tune"); s_bpm_v = DEMO_BPM; show_settings(); }
            {                                           /* the take's name, for Save: the file's, without .wav */
                const size_t l = strlen(s_title);
                snprintf(s_take, sizeof(s_take), "%.*s", (int)(s_job.path[0] && l > 4 ? l - 4 : l), s_title);
            }
            find_notes();
        }
    }
    rec_tick();
    if (s_blip >= 0 && lv_tick_elaps(s_blip_at) > 350) { player_preview(s_blip, false); s_blip = -1; }
    if (s_rec_state) return;
    const double pos = player_pos();
    if (pos >= 0 && s_len_s > 0) {
        lv_obj_set_x(s_head, ROLL_X + t_x(pos));
        lv_obj_remove_flag(s_head, LV_OBJ_FLAG_HIDDEN);
    } else lv_obj_add_flag(s_head, LV_OBJ_FLAG_HIDDEN);
    const bool playing = pos >= 0;
    for (int i = 0; i < 3; i++) lv_obj_set_style_opa(s_play[i], s_hum ? LV_OPA_COVER : LV_OPA_50, 0);
    (void)playing;
}

void ui_start(void)
{
    s_notes = BIG_ALLOC(sizeof(hum_note_t) * MAX_NOTES);
    s_pn = BIG_ALLOC(sizeof(player_note_t) * MAX_NOTES);
    s_px = BIG_ALLOC(sizeof(uint16_t) * ROLL_W * ROLL_H);
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    kit_text(scr, 16, 16, &lv_font_montserrat_28, C_ACCENT, "HUMBLE");
    s_status = kit_text(scr, 170, 24, &lv_font_montserrat_16, C_TEXT, "");
    lv_obj_set_width(s_status, 1024 - 170 - 4 * 120 - 3 * 8 - 16 - 10);
    lv_label_set_long_mode(s_status, LV_LABEL_LONG_DOT);
    s_rec = kit_button(scr, 1024 - 16 - 4 * 120 - 3 * 8, 12, 120, 50, "Record", rec_cb, NULL);
    kit_button(scr, 1024 - 16 - 3 * 120 - 2 * 8, 12, 120, 50, LV_SYMBOL_SAVE "  Save", save_cb, NULL);
    kit_button(scr, 1024 - 16 - 2 * 120 - 8, 12, 120, 50, "Demo tune", demo_cb, NULL);
    kit_button(scr, 1024 - 16 - 120, 12, 120, 50, "Recordings", open_cb, NULL);

    s_roll = lv_canvas_create(scr);
    lv_obj_set_pos(s_roll, ROLL_X, ROLL_Y);
    if (s_px) {
        lv_canvas_set_buffer(s_roll, s_px, ROLL_W, ROLL_H, LV_COLOR_FORMAT_RGB565);
        for (int i = 0; i < ROLL_W * ROLL_H; i++) s_px[i] = px(C_PANEL);
    }
    lv_obj_add_flag(s_roll, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_roll, roll_cb, LV_EVENT_ALL, NULL);
    for (int k = 0; k < 48; k++) {
        s_names[k] = kit_text(scr, 12, 0, &lv_font_montserrat_12, C_DIM, "");
        lv_obj_add_flag(s_names[k], LV_OBJ_FLAG_HIDDEN);
    }
    s_head = kit_box(scr, ROLL_X, ROLL_Y, 2, ROLL_H, C_TEXT);
    lv_obj_add_flag(s_head, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_head, LV_OBJ_FLAG_CLICKABLE);

    {                                                   /* fixing the notes */
        const int y = TOOL_Y, h = 50;
        s_add = kit_button(scr, 16, y, 84, h, LV_SYMBOL_PLUS " Add", add_cb, NULL);
        s_sel_lbl = kit_text(scr, 112, y + 15, &lv_font_montserrat_16, C_TEXT, "");
        lv_obj_set_width(s_sel_lbl, 196);
        lv_label_set_long_mode(s_sel_lbl, LV_LABEL_LONG_DOT);
        static const char *const tn[6] = { LV_SYMBOL_DOWN " Pitch", LV_SYMBOL_UP " Pitch", LV_SYMBOL_LEFT " Move",
                                           "Move " LV_SYMBOL_RIGHT, "Shorter", "Longer" };
        for (int i = 0; i < 6; i++) s_ed[i] = kit_button(scr, 314 + i * 92, y, 86, h, tn[i], tool_cb, (void *)(intptr_t)i);
        s_del = kit_button(scr, 866, y, 66, h, LV_SYMBOL_TRASH, tool_cb, (void *)(intptr_t)6);
        s_undo = kit_button(scr, 938, y, 70, h, "Undo", undo_cb, NULL);
    }

    const int y1 = TOOL_Y + 60;                         /* playing; the sound; the volume */
    s_play[0] = kit_button(scr, 16, y1, 140, 60, LV_SYMBOL_PLAY "  Notes", play_cb, (void *)(intptr_t)PLAY_NOTES);
    s_play[1] = kit_button(scr, 164, y1, 150, 60, LV_SYMBOL_PLAY "  Humming", play_cb, (void *)(intptr_t)PLAY_HUMMING);
    s_play[2] = kit_button(scr, 322, y1, 120, 60, LV_SYMBOL_PLAY "  Both", play_cb, (void *)(intptr_t)(PLAY_NOTES | PLAY_HUMMING));
    kit_button(scr, 450, y1, 110, 60, LV_SYMBOL_STOP "  Stop", stop_cb, NULL);
    lv_obj_t *mc = kit_button(scr, 576, y1, 120, 60, "Middle C", NULL, NULL);   /* (held: the note sounds) */
    lv_obj_add_event_cb(mc, middle_c_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(mc, middle_c_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(mc, middle_c_cb, LV_EVENT_PRESS_LOST, NULL);
    kit_button(scr, 712, y1, 56, 60, LV_SYMBOL_LEFT, sound_cb, (void *)(intptr_t)-1);
    lv_obj_t *sb = kit_box(scr, 772, y1, 176, 60, C_PANEL);
    lv_obj_set_style_radius(sb, 8, 0);
    kit_centred(sb, 6, 176, &lv_font_montserrat_12, C_DIM, "Sound");
    s_sound = kit_centred(sb, 26, 176, &lv_font_montserrat_22, C_TEXT, "");
    kit_button(scr, 952, y1, 56, 60, LV_SYMBOL_RIGHT, sound_cb, (void *)(intptr_t)1);

    const int y2 = y1 + 74;                             /* the settings */
    kit_text(scr, 16, y2 + 16, &lv_font_montserrat_16, C_DIM, "Tempo");
    kit_button(scr, 80, y2, 56, 56, "-", bpm_cb, (void *)(intptr_t)-1);
    lv_obj_t *tb = kit_box(scr, 140, y2, 120, 56, C_PANEL);
    lv_obj_set_style_radius(tb, 8, 0);
    s_bpm = kit_centred(tb, 16, 120, &lv_font_montserrat_22, C_TEXT, "");
    kit_button(scr, 264, y2, 56, 56, "+", bpm_cb, (void *)(intptr_t)1);
    kit_text(scr, 346, y2 + 16, &lv_font_montserrat_16, C_DIM, "Grid");
    static const char *const gn[3] = { "Off", "1/8", "1/16" };
    for (int i = 0; i < 3; i++) s_grid[i] = kit_button(scr, 394 + i * 66, y2, 62, 56, gn[i], grid_cb, (void *)(intptr_t)i);
    kit_text(scr, 600, y2 + 16, &lv_font_montserrat_16, C_DIM, "Key");
    s_key[0] = kit_button(scr, 636, y2, 62, 56, "Off", key_cb, (void *)(intptr_t)0);
    s_key[1] = kit_button(scr, 702, y2, 62, 56, "Auto", key_cb, (void *)(intptr_t)1);
    s_click = kit_button(scr, 774, y2, 62, 56, "Click", click_cb, NULL);
    kit_text(scr, 846, y2 - 4, &lv_font_montserrat_12, C_DIM, "Volume");
    player_set_sound(kept("sound", 0));
    player_volume(kept("volume", 70));
    s_click_on = kept("click", 1) != 0;
    lv_obj_t *vs = kit_slider(scr, 846, y2 + 24, 160, 0, 100, player_get_volume(), volume_cb);
    lv_obj_add_event_cb(vs, volume_cb, LV_EVENT_RELEASED, NULL);
    s_mic = kit_text(scr, 16, 600 - 22, &lv_font_montserrat_12, C_DIM, "");
    s_meter = kit_bar(scr, 330, 600 - 19, 120, 8, -60, 0, C_OK);
    kit_text(scr, 470, 600 - 22, &lv_font_montserrat_12, C_DIM,
             "Tap a note to fix it; tap between notes to hear a pitch. The thin line is the humming.");
    show_settings();
    show_tools();
    lv_timer_create(tick_cb, 30, NULL);
    snprintf(s_title, sizeof(s_title), "Demo tune");
    job_start(NULL);                                    /* something to see straight away */
#ifdef ESP_PLATFORM
    ESP_LOGI(TAG, "screen ready");
#endif
}

#ifndef ESP_PLATFORM
/* (the PC's screen test: where on the screen a time and note are on the roll, and the notes shown) */
void ui_test_roll_xy(double t, int note, int *x, int *y)
{
    *x = ROLL_X + t_x(t);
    *y = ROLL_Y + n_y((float)note) + (int)(row_h() / 2);
}
const hum_note_t *ui_test_notes(int *n, int *sel) { *n = s_n; *sel = s_sel; return s_notes; }
#endif
