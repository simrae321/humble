/* Fixing notes, on the PC: hits, pitch, move, length, delete, add, the order kept, undo; on the grid and off.
 *   cc -O2 -Wall -I../core -I../main edit_test.c ../main/notes_edit.c ../core/hum.c -lm -o edit_test && ./edit_test */
#include "notes_edit.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main(void)
{
    hum_settings_t s;
    hum_default_settings(&s);
    s.bpm = 120; s.grid = 4;                            /* a step: 0.125 s */
    const double b1 = 1.0;
    hum_note_t nt[8];
    int n = 3;
    memset(nt, 0, sizeof(nt));
    for (int i = 0; i < 3; i++) {                       /* C4, E4, G4 a beat each, on beats 0, 1, 2 */
        nt[i].note = 60 + 4 * i - (i == 2);
        nt[i].q_on = 4 * i; nt[i].q_len = 4;
        nt[i].on = b1 + 0.5 * i; nt[i].off = nt[i].on + 0.5; nt[i].vel = 90;
    }
    /* the note under a tap: on it, just off its end, on another row, between notes */
    CHECK(ned_hit(nt, n, &s, b1, 1.6, 64, 0.03) == 1);
    CHECK(ned_hit(nt, n, &s, b1, 2.02, 64, 0.03) == 1);
    CHECK(ned_hit(nt, n, &s, b1, 1.6, 65, 0.03) == -1);
    CHECK(ned_hit(nt, n, &s, b1, 2.6, 64, 0.03) == -1);
    /* pitch */
    ned_undo_clear();
    ned_undo_push(nt, n);
    CHECK(ned_pitch(nt, n, 1, 1) == 1 && nt[1].note == 65);
    /* move E (now F) past G: it goes after G in the list, and where it plays moves with it */
    ned_undo_push(nt, n);
    int i = ned_move(nt, n, 1, 6, &s, b1);
    CHECK(i == 2 && nt[2].note == 65 && nt[2].q_on == 10 && nt[1].note == 67);
    double on, off;
    hum_note_place(&nt[2], &s, b1, &on, &off);
    CHECK(fabs(on - (b1 + 10 * 0.125)) < 1e-9 && fabs(off - on - 0.5) < 1e-9);
    /* length: longer, shorter, never under a step */
    ned_undo_push(nt, n);
    CHECK(ned_length(nt, n, 2, 2, &s) == 2 && nt[2].q_len == 6);
    CHECK(ned_length(nt, n, 2, -10, &s) == 2 && nt[2].q_len == 1);
    /* a move before the start stops at step 0 */
    CHECK(ned_move(nt, n, 0, -3, &s, b1) == 0 && nt[0].q_on == 0);
    /* add a missed note: on the step under the tap, a beat long, in its place in the list */
    ned_undo_push(nt, n);
    i = ned_add(nt, &n, 8, b1 + 0.30, 62, &s, b1);      /* 0.30 s in: step 2 */
    CHECK(n == 4 && i == 1 && nt[1].note == 62 && nt[1].q_on == 2 && nt[1].q_len == 4 && nt[1].vel == 100);
    /* delete */
    ned_undo_push(nt, n);
    CHECK(ned_delete(nt, &n, 0) == -1 && n == 3 && nt[0].note == 62);
    /* undo, back to the start: 5 changes kept */
    CHECK(ned_undo_depth() == 5);
    while (ned_undo_pop(nt, &n, 8)) { }
    CHECK(n == 3 && nt[0].note == 60 && nt[1].note == 64 && nt[2].note == 67 && nt[1].q_on == 4);
    /* off the grid: moves and lengths by a 16th of a beat (0.125 s at 120) */
    s.grid = 0;
    i = ned_move(nt, n, 0, 2, &s, b1);
    CHECK(i == 0 && fabs(nt[0].on - (b1 + 0.25)) < 1e-9);
    CHECK(ned_length(nt, n, 0, -9, &s) == 0 && fabs(nt[0].off - nt[0].on - 0.125) < 1e-9);
    i = ned_add(nt, &n, 8, 0.2, 55, &s, b1);
    CHECK(i == 0 && fabs(nt[0].on - 0.2) < 1e-9 && fabs(nt[0].off - 0.7) < 1e-9);
    /* full */
    while (n < 8) ned_add(nt, &n, 8, 3.0, 70, &s, b1);
    CHECK(ned_add(nt, &n, 8, 3.0, 70, &s, b1) == -1);
    /* undo keeps NED_UNDO at most */
    ned_undo_clear();
    for (int k = 0; k < NED_UNDO + 5; k++) ned_undo_push(nt, n);
    CHECK(ned_undo_depth() == NED_UNDO);
    ned_undo_clear();
    CHECK(ned_undo_depth() == 0);
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
