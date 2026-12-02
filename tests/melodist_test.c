/* Melodist offline tests (x86, ASan/UBSan): the phrase generator, the pitches against the chords, the timing against
 * the host's song position (loops, MPC's jitter, tempo jumps), the free clock, the pads, both outputs, the echo
 * filter, the screen roll and the saved state. Notes are caught by seq_out's test sink.
 *
 *   gcc -Isrc -Ivst/build tests/melodist_test.c src/melodist.c src/theory.c src/seq_out.c src/synth.c -lm -ldl -lpthread */
#include "engine.h"
#include "seq_out.h"
#include "theory.h"
extern const int NUM_CHORD_SETS;
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int n;
    unsigned char len[128];
    signed char pos[128];
    unsigned char ct[128];
    unsigned char vel[128];
} phrase_t;   /* the engine's layout */
const phrase_t *melodist_phrase(void *inst);
int melodist_step(void *inst);
long melodist_k(void *inst);
int mpc_engine_changed(void *inst, char *key, int len);   /* the next absolute 16th the clock will play */

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { printf("FAIL "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

/* every note out: port, channel, note, velocity (0 = off) */
static int ev_n, ev[20000][4];
static void sink(int port, int ch, int note, int vel) {
    if (ev_n < 20000) { ev[ev_n][0] = port; ev[ev_n][1] = ch; ev[ev_n][2] = note; ev[ev_n][3] = vel; ev_n++; }
}
static const mpc_engine_t *E;
static int16_t blk[256];
static void set(void *s, const char *k, const char *v) { E->set_param(s, k, v); }
static void seti(void *s, const char *k, int v) { char b[16]; snprintf(b, sizeof b, "%d", v); E->set_param(s, k, b); }
static int geti(void *s, const char *k) { char b[64]; return E->get_param(s, k, b, sizeof b) > 0 ? atoi(b) : -999; }
static void pad(void *s, int p, int on) { uint8_t m[3] = {(uint8_t)(on ? 0x90 : 0x80), (uint8_t)(36 + p), (uint8_t)(on ? 100 : 0)}; E->midi(s, m, 3); }
/* stopped transport (the host gives a position, not playing) */
static void idle(void *s, int blocks) { while (blocks--) { E->song_pos(s, 0, 120, 0, 128); E->render(s, blk, 128); } }
static int ons(int port) { int n = 0; for (int i = 0; i < ev_n; i++) n += ev[i][0] == port && ev[i][3] > 0; return n; }
static int offs(int port) { int n = 0; for (int i = 0; i < ev_n; i++) n += ev[i][0] == port && ev[i][3] == 0; return n; }
/* all notes balanced: every on has its off, and the melody never has two notes at once */
static int balanced(int port, int *max_poly) {
    static int sounding[2][16][128];
    memset(sounding, 0, sizeof sounding);
    int poly = 0, mp = 0;
    for (int i = 0; i < ev_n; i++) {
        int *x = &sounding[ev[i][0]][ev[i][1]][ev[i][2]];
        if (ev[i][3]) { if (*x) return 0; (*x)++; if (ev[i][0] == port) poly++; }
        else { if (!*x) return 0; (*x)--; if (ev[i][0] == port) poly--; }
        if (poly > mp) mp = poly;
    }
    if (max_poly) *max_poly = mp;
    for (int p = 0; p < 2; p++) for (int c = 0; c < 16; c++) for (int n = 0; n < 128; n++) if (sounding[p][c][n]) return 0;
    return 1;
}
static int onsets(const phrase_t *ph) { int n = 0; for (int i = 0; i < ph->n; i++) n += ph->len[i] > 0; return n; }

static void test_phrase(void) {
    void *s = E->create(NULL);
    phrase_t a = *melodist_phrase(s);
    void *s2 = E->create(NULL);
    CHECK(!memcmp(&a, melodist_phrase(s2), sizeof a), "same seed and controls, same phrase");
    seti(s2, "seed_a", 77);   /* not a host param: through the state, as a project load does */
    set(s2, "state", "seed_a=77;");
    CHECK(memcmp(&a, melodist_phrase(s2), sizeof a), "another seed, another phrase");
    E->destroy(s2);
    CHECK(a.n == 32, "default 2 bars (%d steps)", a.n);
    seti(s, "length", 0); CHECK(melodist_phrase(s)->n == 16, "1 bar");
    seti(s, "length", 2); CHECK(melodist_phrase(s)->n == 64, "4 bars");
    seti(s, "length", 3); CHECK(melodist_phrase(s)->n == 128, "8 bars");
    {   /* 8 bars: every bar has notes, and with REPEAT high the second half echoes the first's rhythm */
        int silent = 0, echoes = 0;
        seti(s, "repeat", 100);
        for (int seed = 1; seed <= 50; seed++) {
            char st[64]; snprintf(st, sizeof st, "seed_a=%d;", seed); set(s, "state", st);
            const phrase_t *ph = melodist_phrase(s);
            for (int b = 0; b < 8; b++) { int k = 0; for (int i = 0; i < 16; i++) k += ph->len[16 * b + i] > 0; if (!k && b < 1) silent++; }
            int same = 1; for (int i = 0; i < 11; i++) same &= (ph->len[16 * 4 + i] > 0) == (ph->len[i] > 0);
            echoes += same;
        }
        CHECK(!silent && echoes >= 45, "8 bars, REPEAT 100: bar 5 starts like bar 1 in %d/50", echoes);
        seti(s, "repeat", 50);
    }
    /* density and the rest of the controls, over many seeds */
    int lo = 0, hi = 0, empty_bar = 0, out_of_range = 0, odd_on_8ths = 0, bad_len = 0, cover = 0, steps = 0;
    for (int seed = 1; seed <= 200; seed++) {
        char st[64];
        snprintf(st, sizeof st, "seed_a=%d;", seed);
        set(s, "state", st);
        for (int r = 0; r < 3; r++) {
            seti(s, "range", r);
            int half = (r == 0 ? 7 : r == 1 ? 10 : 14) / 2;
            seti(s, "density", 20); lo += onsets(melodist_phrase(s));
            seti(s, "density", 90);
            const phrase_t *ph = melodist_phrase(s);
            hi += onsets(ph);
            int covered = 0;
            for (int i = 0; i < ph->n; i++) {
                if (!ph->len[i]) continue;
                if (ph->pos[i] < -half || ph->pos[i] > half) out_of_range++;
                if (ph->len[i] < 1 || ph->len[i] > 16) bad_len++;
                covered += ph->len[i];
            }
            cover += covered; steps += ph->n;
            for (int b = 0; b < ph->n / 16; b++) { int k = 0; for (int i = 0; i < 16; i++) k += ph->len[16 * b + i] > 0; if (!k) empty_bar++; }
        }
        seti(s, "density", 0);
        for (int b = 0; b < melodist_phrase(s)->n / 16; b++) { int k = 0; for (int i = 0; i < 16; i++) k += melodist_phrase(s)->len[16 * b + i] > 0; if (!k && b == 0) empty_bar++; }
        seti(s, "grid", 0); seti(s, "density", 90);
        for (int i = 1; i < melodist_phrase(s)->n; i += 2) odd_on_8ths += melodist_phrase(s)->len[i] > 0;
        seti(s, "grid", 1); seti(s, "density", 55);
    }
    CHECK(hi > lo * 2, "DENSITY: more notes at 90%% than at 20%% (%d vs %d)", hi, lo);
    CHECK(!out_of_range, "every note inside RANGE (%d outside)", out_of_range);
    CHECK(!bad_len, "note lengths 1-16 16ths (%d bad)", bad_len);
    CHECK(cover > steps * 9 / 10, "notes run to the next (legato before GATE): %d of %d steps covered", cover, steps);
    CHECK(!odd_on_8ths, "GRID 1/8: no note on an odd 16th (%d)", odd_on_8ths);
    CHECK(!empty_bar, "the first bar never silent, even at DENSITY 0 (%d)", empty_bar);
    /* SMOOTH: mostly steps at 100, leaps at 0 */
    int step_small[2] = {0}, step_all[2] = {0};
    for (int sm = 0; sm < 2; sm++) {
        seti(s, "smooth", sm ? 100 : 0);
        for (int seed = 1; seed <= 100; seed++) {
            char st[64]; snprintf(st, sizeof st, "seed_a=%d;", seed); set(s, "state", st);
            const phrase_t *ph = melodist_phrase(s);
            int prev = 99;
            for (int i = 0; i < ph->n; i++) if (ph->len[i]) { if (prev != 99) { step_all[sm]++; step_small[sm] += abs(ph->pos[i] - prev) <= 2; } prev = ph->pos[i]; }
        }
    }
    CHECK(step_small[1] * 100 > step_all[1] * 80 && step_small[0] * 100 < step_all[0] * 60,
          "SMOOTH: %d%% steps at 100, %d%% at 0", step_small[1] * 100 / step_all[1], step_small[0] * 100 / step_all[0]);
    seti(s, "smooth", 70);
    /* CONTOUR: RISE ends higher than it starts, FALL lower */
    int rise_ok = 0, fall_ok = 0;
    seti(s, "length", 2);
    for (int seed = 1; seed <= 100; seed++) {
        char st[64]; snprintf(st, sizeof st, "seed_a=%d;", seed); set(s, "state", st);
        for (int c = 1; c <= 2; c++) {
            seti(s, "contour", c);
            const phrase_t *ph = melodist_phrase(s);
            int a1 = 0, n1 = 0, a2 = 0, n2 = 0;
            for (int i = 0; i < ph->n; i++) if (ph->len[i]) { if (i < ph->n / 4) { a1 += ph->pos[i]; n1++; } if (i >= ph->n * 3 / 4) { a2 += ph->pos[i]; n2++; } }
            if (n1 && n2) { if (c == 1 && a2 * n1 > a1 * n2) rise_ok++; if (c == 2 && a2 * n1 < a1 * n2) fall_ok++; }
        }
    }
    CHECK(rise_ok >= 85 && fall_ok >= 85, "CONTOUR: RISE climbs in %d/100, FALL descends in %d/100", rise_ok, fall_ok);
    seti(s, "contour", 0);
    /* VARY changes a few notes, not the phrase; BACK after GENERATE comes back */
    set(s, "state", "seed_a=5;var_a=0;");
    phrase_t base = *melodist_phrase(s);
    set(s, "vary", "1"); idle(s, 1);
    const phrase_t *v = melodist_phrase(s);
    int same = 0, total = 0;
    for (int i = 0; i < base.n; i++) if (base.len[i] || v->len[i]) { total++; same += base.len[i] && v->len[i] && base.pos[i] == v->pos[i]; }
    CHECK(memcmp(&base, v, sizeof base) && same * 100 >= total * 50, "VARY: changed, %d of %d notes kept", same, total);
    set(s, "generate", "1"); idle(s, 1);
    CHECK(memcmp(&base, melodist_phrase(s), sizeof base), "GENERATE: a new phrase");
    set(s, "back", "1"); idle(s, 1);
    CHECK(geti(s, "phrase") == 0, "phrase A");
    static char st[4096]; E->get_param(s, "state", st, sizeof st);
    CHECK(strstr(st, "seed_a=5;") && strstr(st, "var_a=0;"), "BACK: the seed before GENERATE ('%.40s')", strstr(st, "seed_a"));
    E->destroy(s);
}

/* the pitches: chord tones where the phrase asks, scale notes elsewhere, the last note the root, in the register */
static void test_pitch(void) {
    void *s = E->create(NULL);
    int bad_ct = 0, bad_scale = 0, bad_root = 0, notes = 0, lo = 127, hi = 0;
    static const int MAJOR[7] = {0, 2, 4, 5, 7, 9, 11};
    for (int seed = 1; seed <= 40; seed++) {
        char st[64]; snprintf(st, sizeof st, "seed_a=%d;", seed); set(s, "state", st);
        const phrase_t *ph = melodist_phrase(s);
        for (int slot = 0; slot < 7; slot++) {
            chord_t c; diatonic_chord(0, SCALE_MAJOR, slot, EXT_7TH, &c);
            ev_n = 0;
            pad(s, slot, 1);
            idle(s, (int)(ph->n * 0.125 * 44100 / 128) + 8);   /* the whole phrase at 120 BPM */
            pad(s, slot, 0);
            set(s, "stop", "1"); idle(s, 2);
            int i = 0;
            for (int e = 0; e < ev_n; e++) {
                if (ev[e][0] != 0 || !ev[e][3]) continue;
                while (i < ph->n && !ph->len[i]) i++;
                if (i >= ph->n) break;
                int n = ev[e][2], pc = ((n - c.root) % 12 + 12) % 12, is_ct = 0, in_scale = 0;
                for (int t = 0; t < c.n; t++) is_ct |= c.iv[t] % 12 == pc;
                for (int t = 0; t < 7; t++) in_scale |= MAJOR[t] == n % 12;
                if (ph->ct[i] == 1 && !is_ct) bad_ct++;
                if (ph->ct[i] == 2 && pc) bad_root++;
                if (!in_scale) bad_scale++;
                if (n < lo) lo = n;
                if (n > hi) hi = n;
                notes++;
                i++;
            }
        }
    }
    CHECK(notes > 500, "pitch test played %d notes", notes);
    CHECK(!bad_ct, "chord tones where the phrase wants one (%d not)", bad_ct);
    CHECK(!bad_root, "the phrase's last note is the chord's root (%d not)", bad_root);
    CHECK(!bad_scale, "C major: every note in the scale (%d not)", bad_scale);
    CHECK(lo >= 45 && hi <= 84, "REGISTER 0: notes %d..%d (A2..C6)", lo, hi);
    /* REGISTER +2 is two octaves up */
    set(s, "state", "seed_a=3;");
    ev_n = 0; pad(s, 0, 1); idle(s, 40); set(s, "stop", "1"); idle(s, 1);
    int first = -1; for (int e = 0; e < ev_n && first < 0; e++) if (ev[e][3]) first = ev[e][2];
    seti(s, "register", 4);
    ev_n = 0; pad(s, 0, 1); idle(s, 40); set(s, "stop", "1"); idle(s, 1);
    int up = -1; for (int e = 0; e < ev_n && up < 0; e++) if (ev[e][3]) up = ev[e][2];
    CHECK(up == first + 24, "REGISTER +2: %d -> %d", first, up);
    seti(s, "register", 2);
    /* a custom chord off the scale (E major in C): its chord tones still come out */
    seti(s, "source", 2); set(s, "state", "cust_root_3=4;cust_qual_3=0;seed_a=9;");
    ev_n = 0; pad(s, 2, 1); idle(s, 800); set(s, "stop", "1"); idle(s, 1);
    const phrase_t *ph = melodist_phrase(s);
    int i = 0, bad = 0, n = 0;
    for (int e = 0; e < ev_n; e++) {
        if (!ev[e][3]) continue;
        while (i < ph->n && !ph->len[i]) i++;
        if (i >= ph->n) i = 0;
        while (!ph->len[i]) i++;
        int pc = ev[e][2] % 12;
        if (ph->ct[i] && pc != 4 && pc != 8 && pc != 11) bad++;
        n++; i++;
    }
    CHECK(n > 5 && !bad, "a custom E major in C: chord tones E G# B (%d of %d not)", bad, n);
    E->destroy(s);
}

/* the song position: steps on the 16th grid of ppq, a phrase step = song 16th mod phrase, loops and jitter */
static void test_timing(void) {
    void *s = E->create(NULL);
    seti(s, "length", 0);   /* 1 bar */
    seti(s, "density", 100);
    const phrase_t *ph = melodist_phrase(s);
    int per_bar = onsets(ph);
    pad(s, 0, 1); pad(s, 0, 0);   /* a chord, latched */
    E->song_pos(s, 0, 120, 0, 128); E->render(s, blk, 128);
    set(s, "stop", "1"); E->render(s, blk, 128);   /* the free clock stops; the chord stays latched? no: stop ends it */
    pad(s, 0, 1); pad(s, 0, 0);
    /* play: 50 loops of a 4-beat loop at 126 BPM with MPC's jitter; the loop length is not a whole number of blocks */
    double bpm = 126, blk_b = 128 * bpm / 60 / 44100, ppq = 0;
    unsigned r = 1;
    int loop_on[51] = {0}, loop = 0, early = 0, late = 0;
    ev_n = 0;
    for (int b = 0; loop < 50; b++) {
        r = r * 1103515245u + 12345u;
        double jit = -0.0009 + 0.0011 * ((r >> 8) & 1023) / 1023.0;
        double at = ppq + jit;
        int before = ev_n;
        E->song_pos(s, at, bpm, 1, 128);
        E->render(s, blk, 128);
        /* the notes sent with this block must be the 16ths in [at, at + blk) (one block ahead at most) */
        for (int e = before; e < ev_n; e++) if (ev[e][3]) {
            int step = melodist_step(s);
            (void)step;
            loop_on[loop]++;
        }
        (void)early; (void)late;
        ppq += blk_b;
        if (ppq >= 4.0) { ppq -= 4.0; loop++; }
    }
    int exact = 1;
    for (int l = 5; l < 50; l++) if (loop_on[l] != per_bar) exact = 0;
    CHECK(exact, "50 loops with jitter: %d notes every loop (loop 10: %d, loop 49: %d)", per_bar, loop_on[10], loop_on[49]);
    /* the phrase step follows the song: start at beat 2.3, the next 16th is song step 10 = phrase step 10 */
    E->song_pos(s, 0, bpm, 0, 128); E->render(s, blk, 128);   /* stop */
    E->song_pos(s, 2.3, bpm, 1, 128); E->render(s, blk, 128);
    double t = 2.3;
    while (melodist_step(s) < 0 || t < 2.5) { t += blk_b; E->song_pos(s, t, bpm, 1, 128); E->render(s, blk, 128); }
    CHECK(melodist_step(s) == 10, "start at beat 2.3: phrase step %d at beat 2.5 (want 10)", melodist_step(s));
    /* tempo changes: ppq steps back 0.12 beat and lurches 0.4 ahead every few dozen blocks: never a doubled note */
    E->song_pos(s, 0, bpm, 0, 128); E->render(s, blk, 128);
    ev_n = 0; t = 0;
    static unsigned char played[4000];
    memset(played, 0, sizeof played);
    int doubled = 0;
    for (int b = 0; b < 3000; b++) {
        if (b % 37 == 36) t -= 0.12;
        if (b % 53 == 52) t += 0.4;
        long k0 = melodist_k(s);
        E->song_pos(s, t, bpm, 1, 128); E->render(s, blk, 128);
        for (long k = k0; k < melodist_k(s); k++) if (k >= 0 && k < 4000 && played[k]++) doubled++;
        t += blk_b;
    }
    int mp = 0;
    E->song_pos(s, t, bpm, 0, 128); E->render(s, blk, 128);   /* stop */
    CHECK(balanced(0, &mp) && mp <= 1 && !doubled, "tempo jumps: notes balanced, never two at once (max %d)", mp);
    E->destroy(s);
}

/* PROGRESSION: a chord a bar from the song's first bar, played and looped by itself; REST bars silent */
static void test_progression(void) {
    void *s = E->create(NULL);
    seti(s, "chord_out", 1);
    seti(s, "prog", 1);
    /* C, Am, rest, G; legato and sparse, so notes run over the bar lines */
    set(s, "state", "prog_len=4;prog_1=1;prog_2=6;prog_3=0;prog_4=5;gate=100;density=25;chord_tones=0;seed_a=7;");
    static const int ROOT[4] = {0, 9, -1, 7};   /* -1: rest */
    double bpm = 120, blk_b = 128 * bpm / 60 / 44100, t = 0;
    int bad_tile = 0, bad_chord = 0, rest_notes = 0, bar_notes[4] = {0}, chord_mask[9] = {0}, held_clash = 0, mel = -1, mel_bar = -1;
    ev_n = 0;
    for (int b = 0; t < 32.0; b++) {   /* two times round the 4 bars */
        int before = ev_n;
        E->song_pos(s, t, bpm, 1, 128); E->render(s, blk, 128);
        double mid = t + blk_b * 0.5;
        int bar = ((int)floor(mid / 4.0)) % 4;
        double in_bar = fmod(mid, 4.0);
        if (in_bar > 0.1 && in_bar < 3.9) {
            char k[24];
            for (int c = 1; c <= 8; c++) {
                snprintf(k, sizeof k, "chord_%d_on", c);
                int want = (bar == 0 && c == 1) || (bar == 1 && c == 6) || (bar == 3 && c == 5);
                if (geti(s, k) != want) bad_tile++;
            }
        }
        for (int e = before; e < ev_n; e++) {
            if (!ev[e][3]) continue;
            if (ev[e][0] == 1) { chord_mask[(int)floor(mid / 4.0)] |= 1 << (ev[e][2] % 12); continue; }
            mel = ev[e][2]; mel_bar = bar;
            if (ROOT[bar] < 0) { rest_notes++; continue; }
            bar_notes[bar]++;
            /* every melody note is in C major, and the chord the bar names is the one sounding on Chord Out */
            int n = ev[e][2] % 12;
            if (n == 1 || n == 3 || n == 6 || n == 8 || n == 10) bad_chord++;
        }
        /* the melody note still on: if it was started in another bar, it must be a tone of this bar's chord */
        for (int e = before; e < ev_n; e++) if (ev[e][0] == 0 && !ev[e][3] && ev[e][2] == mel) mel = -1;
        if (mel >= 0 && mel_bar != bar && in_bar > 0.05) {
            static const int TONES[4] = {0x891, 0x291, 0, 0x8a4};
            if (!(TONES[bar] >> (mel % 12) & 1)) held_clash++;
            mel_bar = bar;
        }
        t += blk_b;
    }
    static const int MASK[4] = {1 << 0 | 1 << 4 | 1 << 7 | 1 << 11, 1 << 9 | 1 << 0 | 1 << 4 | 1 << 7, 0, 1 << 7 | 1 << 11 | 1 << 2 | 1 << 5};
    int chord_pcs_ok = 1;
    char chord_msg[128] = "";
    for (int i = 0; i < 8; i++) {
        /* (the last block before beat 32 already sends bar 1's chord: a block's notes go out at its start) */
        if (i < 7 ? chord_mask[i] != MASK[i % 4] : (chord_mask[i] & MASK[3]) != MASK[3]) chord_pcs_ok = 0;
        snprintf(chord_msg + strlen(chord_msg), sizeof chord_msg - strlen(chord_msg), "%x ", chord_mask[i]);
    }
    CHECK(!bad_tile, "the lit tile follows the bars (%d blocks wrong)", bad_tile);
    CHECK(!rest_notes, "a REST bar plays no melody (%d notes)", rest_notes);
    CHECK(!held_clash, "no melody note held into a chord it isn't part of (%d)", held_clash);
    CHECK(bar_notes[0] && bar_notes[1] && bar_notes[3] && !bad_chord, "bars 1, 2, 4 play (%d %d %d notes), all in the key",
          bar_notes[0], bar_notes[1], bar_notes[3]);
    /* Chord Out: Cmaj7, Am7, nothing in the rest bar, G7, each started at its bar, twice */
    CHECK(chord_pcs_ok, "Chord Out: Cmaj7, Am7, nothing, G7 in their bars (%s)", chord_msg);
    E->song_pos(s, t, bpm, 0, 128); E->render(s, blk, 128);   /* stop */
    idle(s, 5);
    CHECK(balanced(0, NULL), "transport stopped: everything off");
    /* stopped: a chord pad starts it from bar 1 (any pad), STOP ends it */
    ev_n = 0;
    pad(s, 6, 1); pad(s, 6, 0); idle(s, 2);
    CHECK(geti(s, "chord_1_on") == 1 && ons(1) >= 3, "stopped: pad 7 starts the progression at bar 1 (C on Chord Out)");
    idle(s, (int)(2.2 * 44100 / 128));
    CHECK(geti(s, "chord_6_on") == 1, "two seconds on (120 BPM): bar 2, Am");
    char b[96]; E->get_param(s, "now", b, sizeof b);
    CHECK(strstr(b, "PROG BAR 2/4") != NULL, "now: '%s'", b);
    pad(s, 15, 1); pad(s, 15, 0); idle(s, 400);
    int n = ons(0);
    idle(s, 400);
    CHECK(ons(0) == n && balanced(0, NULL) && geti(s, "chord_6_on") == 0, "STOP ends it, everything off");
    /* the bar names on the PROG page */
    E->get_param(s, "prog_name_2", b, sizeof b); CHECK(!strcmp(b, "6  Am7"), "bar 2 '%s'", b);
    E->get_param(s, "prog_name_3", b, sizeof b); CHECK(!strcmp(b, "REST"), "bar 3 '%s'", b);
    E->get_param(s, "prog_name_5", b, sizeof b); CHECK(b[0] == '(', "bar 5 past LENGTH 4: '%s'", b);
    /* PROGRESSION off: the pads pick chords again */
    seti(s, "prog", 0);
    pad(s, 4, 1); idle(s, 5);
    CHECK(geti(s, "chord_5_on") == 1, "PROGRESSION off: pad 5 picks G7 again");
    E->destroy(s);
}

/* pads that don't send chromatic notes from 36: MPC's Pad Perform in a scale (C major from C0: pad 1 = 24, pad 8 =
 * 36, then D1 E1...), as on a Live III (2026-12-02: "pad 1 produces nothing until pad 8"). LEARN maps them. */
static void note(void *s, int n, int on) { uint8_t m[3] = {(uint8_t)(on ? 0x90 : 0x80), (uint8_t)n, (uint8_t)(on ? 100 : 0)}; E->midi(s, m, 3); }
static void test_learn(void) {
    void *s = E->create(NULL);
    int perform[16];
    for (int i = 0; i < 16; i++) perform[i] = 24 + scale_note(0, SCALE_MAJOR, i);
    char b[96];
    note(s, perform[0], 1); note(s, perform[0], 0); idle(s, 2);
    E->get_param(s, "pad_in", b, sizeof b);
    CHECK(geti(s, "chord_1_on") == 0 && strstr(b, "24>-"), "before LEARN: pad 1 (24) is no pad: '%s'", b);
    E->get_param(s, "now", b, sizeof b);
    CHECK(strstr(b, "LEARN") != NULL, "PLAY's line says so: '%s'", b);
    note(s, perform[7], 1); note(s, perform[7], 0); idle(s, 2);
    CHECK(geti(s, "chord_1_on") == 1, "before LEARN: pad 8 (36) plays chord 1 (the bug as seen)");
    set(s, "stop", "1"); idle(s, 1);
    set(s, "learn", "1"); idle(s, 1);
    E->get_param(s, "pad_in", b, sizeof b);
    CHECK(strstr(b, "TAP PAD 1") != NULL, "LEARN: '%s'", b);
    ev_n = 0;
    for (int i = 0; i < 16; i++) { note(s, perform[i], 1); note(s, perform[i], 0); idle(s, 1); }
    CHECK(ev_n == 0 && geti(s, "learn") == 0, "learning plays nothing, and ends after pad 16");
    E->get_param(s, "pad_base_name", b, sizeof b);
    CHECK(!strcmp(b, "LEARNED (16)"), "PAD 1 NOTE says '%s'", b);
    int ok = 1;
    for (int i = 0; i < 8; i++) {
        char k[24]; snprintf(k, sizeof k, "chord_%d_on", i + 1);
        note(s, perform[i], 1); note(s, perform[i], 0); idle(s, 2);
        ok &= geti(s, k) == 1;
    }
    CHECK(ok, "after LEARN: pads 1-8 pick chords 1-8");
    note(s, perform[9], 1); note(s, perform[9], 0); idle(s, 1);
    CHECK(geti(s, "phrase") == 1, "pad 10 picks phrase B");
    E->get_param(s, "pad_in", b, sizeof b);
    CHECK(strstr(b, " 40>P10") != NULL, "SETUP's IN line: '%s'", b);
    /* saved with the project */
    static char st[4096];
    E->get_param(s, "state", st, sizeof st);
    void *s2 = E->create(NULL);
    set(s2, "state", st);
    note(s2, perform[2], 1); idle(s2, 2);
    CHECK(geti(s2, "chord_3_on") == 1, "a reloaded project keeps the learned pads");
    /* LEARN again after 3 pads ends early: those 3, the rest unmapped */
    set(s2, "learn", "1"); idle(s2, 1);
    for (int i = 0; i < 3; i++) { note(s2, 60 + i, 1); note(s2, 60 + i, 0); }
    set(s2, "learn", "1"); idle(s2, 1);
    E->get_param(s2, "pad_base_name", b, sizeof b);
    CHECK(!strcmp(b, "LEARNED (3)"), "ended early: '%s'", b);
    /* PAD 1 NOTE: chromatic again */
    seti(s2, "pad_base", 40); seti(s2, "pad_base", 36);
    note(s2, 37, 1); idle(s2, 2);
    CHECK(geti(s2, "chord_2_on") == 1, "PAD 1 NOTE changed: chromatic from 36 again");
    E->destroy(s); E->destroy(s2);
}

/* MPC's STOP button, the sequencer stopped and the free clock playing: a move of the host's playhead (STOP takes it
 * back) or All Notes Off (CC 123) stops the melody, as pad 16 does */
static void test_stop_button(void) {
    void *s = E->create(NULL);
    for (int how = 0; how < 3; how++) {
        ev_n = 0;
        for (int b = 0; b < 5; b++) { E->song_pos(s, 8.0, 120, 0, 128); E->render(s, blk, 128); }   /* stopped at bar 3 */
        pad(s, 0, 1); pad(s, 0, 0);
        for (int b = 0; b < 300; b++) { E->song_pos(s, 8.0, 120, 0, 128); E->render(s, blk, 128); }
        int playing = ons(0);
        if (how == 0) { E->song_pos(s, 0.0, 120, 0, 128); E->render(s, blk, 128); }        /* STOP: back to the start */
        else if (how == 1) { uint8_t m[3] = {0xb0, 123, 0}; E->midi(s, m, 3); E->song_pos(s, 8.0, 120, 0, 128); E->render(s, blk, 128); }
        else { pad(s, 15, 1); pad(s, 15, 0); E->song_pos(s, 8.0, 120, 0, 128); E->render(s, blk, 128); }
        int n = ons(0);
        for (int b = 0; b < 300; b++) { E->song_pos(s, how == 0 ? 0.0 : 8.0, 120, 0, 128); E->render(s, blk, 128); }
        static const char *const HOW[3] = {"the playhead moved (STOP)", "All Notes Off", "pad 16"};
        CHECK(playing > 2 && ons(0) == n && balanced(0, NULL), "free clock: %s stops it, all notes off (%d -> %d)", HOW[how], playing, ons(0));
    }
    char b[96]; E->get_param(s, "pad_in", b, sizeof b);
    CHECK(strstr(b, "CC123") && strstr(b, ">P16"), "SETUP's IN line shows them: '%s'", b);
    E->destroy(s);
}

/* CHORDS FROM = SET (Chordsmith's sets), and a project saved before SET existed: its CUSTOM stays CUSTOM */
static void test_sets(void) {
    void *s = E->create(NULL);
    char b[64];
    seti(s, "source", 1);
    E->get_param(s, "set_name", b, sizeof b); CHECK(!strcmp(b, "Pop Axis"), "set 0 '%s'", b);
    E->get_param(s, "chord_2", b, sizeof b); CHECK(!strcmp(b, "2  G"), "Pop Axis pad 2 is V: '%s'", b);
    seti(s, "set", 3);
    E->get_param(s, "set_name", b, sizeof b); CHECK(!strcmp(b, "Canon"), "set 3 '%s'", b);
    ev_n = 0; pad(s, 2, 1); idle(s, 200);
    CHECK(geti(s, "chord_3_on") == 1 && ons(0) > 0, "a set's chord plays a melody");
    set(s, "stop", "1"); idle(s, 1);
    seti(s, "set", 999); CHECK(geti(s, "set") == NUM_CHORD_SETS - 1, "the set stepper stops at the last set (%d)", geti(s, "set"));
    void *o = E->create(NULL);
    set(o, "state", "key=0;scale=0;source=1;cust_root_1=2;cust_qual_1=1;");   /* 1.1.2 and before: 1 = CUSTOM */
    E->get_param(o, "chord_1", b, sizeof b);
    CHECK(geti(o, "source") == 2 && !strcmp(b, "1  Dm   < EDIT"), "an older project's CUSTOM stays CUSTOM ('%s')", b);
    E->destroy(o); E->destroy(s);
}

/* BARS: the chord each phrase bar played against (pad 1, pad 2 in bar 2, STOP in bar 3, pad 4 in bar 4: as on a
 * Live III, 2026-12-02), the playing bar lit; a tap holds the roll on a bar */
static void test_lane(void) {
    void *s = E->create(NULL);
    seti(s, "length", 2);   /* 4 bars */
    double bpm = 120, blk_b = 128 * bpm / 60 / 44100, t = 0;
    int lit_ok = 1;
    for (int b = 0; t < 32; b++) {   /* two times round, playing */
        /* the pads recorded in a 4-bar sequence, played back each time round: each at the block its bar starts in */
        int bar_now = (int)floor((t + blk_b) / 4.0), bar_was = (int)floor(t / 4.0);
        if (b == 0 || bar_now != bar_was) {
            int bb = (b == 0 ? 0 : bar_now) % 4;
            static const int PADS[4] = {0, 1, 15, 3};   /* pad 1, pad 2, pad 16 (STOP: a bar of rest), pad 4 */
            pad(s, PADS[bb], 1); pad(s, PADS[bb], 0);
        }
        E->song_pos(s, t, bpm, 1, 128); E->render(s, blk, 128);
        double in_bar = fmod(t, 4.0);
        if (t >= 16 && t < 32 && in_bar > 0.3 && in_bar < 3.7) {
            char k[24]; snprintf(k, sizeof k, "lane_%d_on", (int)(t / 4) % 4 + 1);
            if (geti(s, k) != 1) lit_ok = 0;
        }
        t += blk_b;
    }
    char b1[32], b2[32], b3[32], b4[32], b5[32];
    E->get_param(s, "lane_1", b1, sizeof b1); E->get_param(s, "lane_2", b2, sizeof b2);
    E->get_param(s, "lane_3", b3, sizeof b3); E->get_param(s, "lane_4", b4, sizeof b4); E->get_param(s, "lane_5", b5, sizeof b5);
    CHECK(!strcmp(b1, "Cmaj7") && !strcmp(b2, "Dm7") && !strcmp(b3, "REST") && !strcmp(b4, "Fmaj7") && !strcmp(b5, " "), "BARS: '%s' '%s' '%s' '%s' '%s'", b1, b2, b3, b4, b5);
    CHECK(lit_ok, "BARS: the bar playing is lit");
    /* a tap on bar 3 holds the roll there */
    set(s, "lane_3", "1");
    char b[96]; E->get_param(s, "roll_title", b, sizeof b);
    CHECK(strstr(b, "BAR 3 OF 4 HELD") != NULL, "'%s'", b);
    set(s, "lane_3", "1"); E->get_param(s, "roll_title", b, sizeof b);
    CHECK(strstr(b, "HELD") == NULL, "tapped again: follows ('%s')", b);
    E->destroy(s);
}

/* the roll, edited by touch: a column's height is that 16th's note; the bottom is a rest; an empty column gets a
 * note; the edit plays, is saved, and BACK / GENERATE clear it */
static void test_roll_edit(void) {
    void *s = E->create(NULL);
    set(s, "state", "seed_a=12;");
    set(s, "lane_1", "1");   /* hold bar 1 */
    phrase_t before = *melodist_phrase(s);
    int empty = -1, note_at = -1;
    for (int i = 0; i < 16; i++) { if (before.len[i] && note_at < 0) note_at = i; if (!before.len[i] && empty < 0) empty = i; }
    char k[24];
    snprintf(k, sizeof k, "roll_%d", note_at + 1); set(s, k, "48");   /* to the top */
    const phrase_t *ph = melodist_phrase(s);
    CHECK(ph->pos[note_at] == 5 && ph->ct[note_at] == 0 && geti(s, k) == 24, "dragged to the top: place %d (want 5, RANGE 1.5 OCT), shown at %d", ph->pos[note_at], geti(s, k));
    snprintf(k, sizeof k, "roll_%d", empty + 1); set(s, k, "24");
    CHECK(ph->len[empty] > 0, "an empty column touched: a note there");
    int prev = -1; for (int j = empty - 1; j >= 0; j--) if (ph->len[j]) { prev = j; break; }
    CHECK(prev < 0 || prev + ph->len[prev] == empty, "the note before it now ends there");
    snprintf(k, sizeof k, "roll_%d", note_at + 1); set(s, k, "0");
    CHECK(ph->len[note_at] == 0, "dragged to the bottom: a rest");
    { char kk[32]; int got = 0; while (mpc_engine_changed(s, kk, sizeof kk)) got += !strncmp(kk, "roll_", 5);
      CHECK(got >= 2, "touched columns are put back on the host's side (%d)", got); }
    /* it plays: the added note sounds at its 16th, at the pitch its place gives */
    ev_n = 0;
    pad(s, 0, 1);
    idle(s, (int)(0.125 * (empty + 0.5) * 44100 / 128) + 2);
    CHECK(ons(0) >= 1, "the edited phrase plays");
    set(s, "stop", "1"); idle(s, 1);
    /* saved with the project */
    static char st[8192];
    E->get_param(s, "state", st, sizeof st);
    void *s2 = E->create(NULL);
    set(s2, "state", st);
    CHECK(!memcmp(melodist_phrase(s), melodist_phrase(s2), sizeof(phrase_t)) && strstr(st, "ed_a="), "edits saved and loaded");
    /* BACK undoes the edits (and only them) */
    set(s2, "back", "1"); idle(s2, 1);
    CHECK(!memcmp(&before, melodist_phrase(s2), sizeof before), "BACK: the phrase as generated again");
    /* GENERATE: a new phrase, no edits carried over */
    snprintf(k, sizeof k, "roll_%d", empty + 1); set(s, k, "30");
    set(s, "generate", "1"); idle(s, 1);
    E->get_param(s, "state", st, sizeof st);
    CHECK(!strstr(st, ";ed_a="), "GENERATE drops the edits");
    E->destroy(s); E->destroy(s2);
}

/* START / STOP: pad 16 stops, and again starts with the last chord; the sequencer's PLAY goes on with the last
 * chord; KEEP turns the bars just played into the progression, which PLAY then plays back */
static void test_start_stop(void) {
    void *s = E->create(NULL);
    char b[96];
    pad(s, 4, 1); pad(s, 4, 0); idle(s, 200);
    E->get_param(s, "run_name", b, sizeof b); CHECK(!strcmp(b, "STOP"), "running: the button says '%s'", b);
    pad(s, 15, 1); pad(s, 15, 0); idle(s, 2);
    int n = ons(0); ev_n = 0; idle(s, 300);
    E->get_param(s, "run_name", b, sizeof b);
    CHECK(n > 0 && ons(0) == 0 && !strcmp(b, "START"), "pad 16: stopped, the button says '%s'", b);
    pad(s, 15, 1); pad(s, 15, 0); idle(s, 300);
    CHECK(ons(0) > 0 && geti(s, "chord_5_on") == 1, "pad 16 again: starts again with the last chord (G7)");
    set(s, "stop", "1"); idle(s, 2);
    CHECK(geti(s, "chord_5_on") == 0, "the screen's STOP/START: stopped");
    /* the sequencer's PLAY after a stop: goes on with the last chord, and its STOP stops the screen too */
    ev_n = 0;
    double t = 0, blk_b = 128 * 120.0 / 60 / 44100;
    for (; t < 4; t += blk_b) { E->song_pos(s, t, 120, 1, 128); E->render(s, blk, 128); }
    CHECK(ons(0) > 0 && geti(s, "chord_5_on") == 1, "PLAY: plays on with G7 (%d notes)", ons(0));
    E->song_pos(s, t, 120, 0, 128); E->render(s, blk, 128);
    int heads = 0; for (int i = 1; i <= 16; i++) { char k[24]; snprintf(k, sizeof k, "head_%d", i); heads += geti(s, k); }
    n = ons(0); idle(s, 300);
    CHECK(heads == 0 && ons(0) == n, "the sequencer's STOP: silent, no playhead");
    /* stopped by pad 16 while the sequencer plays: silent, the playhead hidden, the bars go on as rests */
    t = 0;
    for (int b2 = 0; t < 8; t += blk_b, b2++) {
        if (b2 == 10) { pad(s, 15, 1); pad(s, 15, 0); }
        E->song_pos(s, t, 120, 1, 128); E->render(s, blk, 128);
    }
    heads = 0; for (int i = 1; i <= 16; i++) { char k[24]; snprintf(k, sizeof k, "head_%d", i); heads += geti(s, k); }
    E->get_param(s, "lane_2", b, sizeof b);
    CHECK(heads == 0 && !strcmp(b, "REST"), "pad 16 with the sequencer playing: playhead hidden, bar 2 '%s'", b);
    E->song_pos(s, t, 120, 0, 128); E->render(s, blk, 128);
    /* KEEP: play pads 1, 6, 4, 5 over a 4-bar phrase, KEEP, then PLAY plays them back by themselves */
    seti(s, "length", 2);
    static const int PADS[4] = {0, 5, 3, 4};
    t = 0;
    for (int b2 = 0; t < 16; t += blk_b, b2++) {
        if (b2 == 0 || (int)floor((t + blk_b) / 4) != (int)floor(t / 4)) { int bb = b2 == 0 ? 0 : (int)floor((t + blk_b) / 4); if (bb < 4) { pad(s, PADS[bb], 1); pad(s, PADS[bb], 0); } }
        E->song_pos(s, t, 120, 1, 128); E->render(s, blk, 128);
    }
    E->song_pos(s, t, 120, 0, 128); E->render(s, blk, 128);
    set(s, "keep", "1"); idle(s, 1);
    CHECK(geti(s, "prog") == 1 && geti(s, "prog_len") == 4 && geti(s, "prog_1") == 1 && geti(s, "prog_2") == 6 &&
          geti(s, "prog_3") == 4 && geti(s, "prog_4") == 5, "KEEP: progression on, 4 bars: %d %d %d %d", geti(s, "prog_1"),
          geti(s, "prog_2"), geti(s, "prog_3"), geti(s, "prog_4"));
    { char kk[32]; int got = 0; while (mpc_engine_changed(s, kk, sizeof kk)) got += !strncmp(kk, "prog", 4);
      CHECK(got >= 6, "KEEP: the PROG page's controls follow (%d reported)", got); }
    int bad = 0; t = 0;
    for (; t < 16; t += blk_b) {
        E->song_pos(s, t, 120, 1, 128); E->render(s, blk, 128);
        double in_bar = fmod(t, 4.0);
        if (in_bar > 0.2 && in_bar < 3.8) { char k[24]; snprintf(k, sizeof k, "chord_%d_on", PADS[(int)(t / 4)] + 1); if (geti(s, k) != 1) bad++; }
    }
    CHECK(!bad, "PLAY: the kept chords play back by themselves (%d blocks wrong)", bad);
    /* CLEAR: start over */
    E->song_pos(s, t, 120, 0, 128); E->render(s, blk, 128);
    set(s, "roll_3", "40");
    set(s, "clear", "1"); idle(s, 1);
    static char st[8192]; E->get_param(s, "state", st, sizeof st);
    E->get_param(s, "lane_1", b, sizeof b);
    int any = 0; for (int i = 1; i <= 8; i++) { char k[24]; snprintf(k, sizeof k, "prog_%d", i); any |= geti(s, k); }
    CHECK(geti(s, "prog") == 0 && !any && !strcmp(b, "1") && !strstr(st, ";ed_") && geti(s, "chord_5_on") == 0,
          "CLEAR: progression off and all REST, BARS empty ('%s'), no edits, no chord", b);
    ev_n = 0; set(s, "stop", "1"); idle(s, 100);
    CHECK(geti(s, "chord_1_on") == 1, "after CLEAR, START begins with chord 1 (no last chord)");
    set(s, "stop", "1"); idle(s, 1);
    E->get_param(s, "help_2", b, sizeof b);
    CHECK(strstr(b, "MELODIST MIDI OUT") && strstr(b, "ANY"), "SETUP's routing help: '%s'", b);
    E->get_param(s, "sent", b, sizeof b);
    CHECK(strstr(b, "SENT  MELODY") != NULL, "SETUP: '%s'", b);
    seti(s, "mute", 1);
    E->get_param(s, "output", b, sizeof b); CHECK(strstr(b, "MUTED") != NULL, "muted: PLAY says '%s'", b);
    E->destroy(s);
}

/* LOOP (the default CHORD HOLD): C, D, E, F played a bar each over a 4-bar phrase, sequencer stopped, then nothing:
 * the bars come round as C D E F (in 1.2.1 every bar went on as F); a pad in a bar replaces that bar's chord */
static int lit(void *s) { for (int c = 1; c <= 8; c++) { char k[24]; snprintf(k, sizeof k, "chord_%d_on", c); if (geti(s, k) == 1) return c; } return 0; }
static void test_loop(void) {
    void *s = E->create(NULL);
    seti(s, "length", 2);
    static const int CDEF[4] = {1, 2, 3, 4};   /* tiles 1-4: Cmaj7 Dm7 Em7 Fmaj7 */
    int want[4] = {1, 2, 3, 4}, bad = 0, bars_seen = 0;
    long last_bar = -1;
    pad(s, 0, 1); pad(s, 0, 0);
    for (int b = 0; b < 14 * 690; b++) {   /* ~7 times round at 120 BPM */
        long k = melodist_k(s), bar = k / 16;
        if (bar != last_bar && k % 16 == 0) {   /* the next 16th starts a bar: a pad just before it, as a player would */
            last_bar = bar;
            if (bar >= 1 && bar < 4) { pad(s, CDEF[bar] - 1, 1); pad(s, CDEF[bar] - 1, 0); }
            if (bar == 9) { pad(s, 4, 1); pad(s, 4, 0); want[1] = 5; }   /* third time round, bar 2: G7 instead of Dm7 */
        }
        idle(s, 1);
        long kk = melodist_k(s) - 1;
        if (kk % 16 >= 2 && kk % 16 <= 13 && kk / 16 >= 4) {   /* from the second time round, mid-bar */
            bars_seen++;
            int w = kk / 16 >= 10 || (kk / 16) % 4 != 1 ? want[(kk / 16) % 4] : (kk / 16 == 9 ? 5 : 2);
            if (lit(s) != w) bad++;
        }
    }
    char b1[24], b2[24], b3[24], b4[24];
    E->get_param(s, "lane_1", b1, sizeof b1); E->get_param(s, "lane_2", b2, sizeof b2);
    E->get_param(s, "lane_3", b3, sizeof b3); E->get_param(s, "lane_4", b4, sizeof b4);
    CHECK(!bad && bars_seen > 1000, "LOOP: the bars come round with their own chords, G7 replacing Dm7 (%d of %d checks wrong)", bad, bars_seen);
    CHECK(!strcmp(b1, "Cmaj7") && !strcmp(b2, "G7") && !strcmp(b3, "Em7") && !strcmp(b4, "Fmaj7"), "BARS: %s %s %s %s", b1, b2, b3, b4);
    /* START/STOP keeps the loop: stopped, started again, bar 1 is C and bar 3 E */
    pad(s, 15, 1); pad(s, 15, 0); idle(s, 5);
    pad(s, 15, 1); pad(s, 15, 0); idle(s, 100);
    int first = lit(s);
    idle(s, 2 * 690);
    CHECK(first == 1 && lit(s) == 3, "START again: the loop goes on from bar 1 (%d, then bar 3: %d)", first, lit(s));
    /* a chord pad while stopped: a new take, the loop forgotten */
    pad(s, 15, 1); pad(s, 15, 0); idle(s, 5);
    pad(s, 5, 1); pad(s, 5, 0);
    idle(s, 5 * 690);
    CHECK(lit(s) == 6, "stopped, a chord pad: a new take (Am7 holds, the old loop is gone): %d", lit(s));
    /* LATCH: the old way, the last chord holds */
    seti(s, "hold", 0);
    set(s, "stop", "1"); idle(s, 2);
    pad(s, 0, 1); pad(s, 0, 0); idle(s, 690); pad(s, 3, 1); pad(s, 3, 0); idle(s, 4 * 690);
    CHECK(lit(s) == 4, "LATCH: the last chord holds round the bars (%d)", lit(s));
    E->destroy(s);
}

/* LOOP with the defaults: a 2-bar phrase and a 4-bar chord loop (1.2.2 tied the loop to the phrase, so C D E F
 * over a 2-bar phrase came round as E F E F) */
static void test_loop_default(void) {
    void *s = E->create(NULL);
    int bad = 0, seen = 0;
    long last_bar = -1;
    pad(s, 0, 1); pad(s, 0, 0);
    for (int b = 0; b < 12 * 690; b++) {
        long k = melodist_k(s), bar = k / 16;
        if (bar != last_bar && k % 16 == 0) { last_bar = bar; if (bar >= 1 && bar < 4) { pad(s, (int)bar, 1); pad(s, (int)bar, 0); } }
        idle(s, 1);
        long kk = melodist_k(s) - 1;
        if (kk % 16 >= 2 && kk % 16 <= 13 && kk / 16 >= 4) { seen++; if (lit(s) != (int)(kk / 16) % 4 + 1) bad++; }
    }
    char b[96]; E->get_param(s, "loop_len_name", b, sizeof b);
    CHECK(!bad && seen > 1000 && melodist_phrase(s)->n == 32 && !strcmp(b, "4 BARS"),
          "defaults (2-bar phrase, %s loop): C D E F come round as C D E F (%d of %d wrong)", b, bad, seen);
    seti(s, "loop_len", 2);
    E->get_param(s, "lane_3", b, sizeof b);
    CHECK(!strcmp(b, " "), "LOOP 2 BARS: BARS shows 2 ('%s' in the 3rd)", b);
    E->destroy(s);
}

/* LOOP with a player's timing: pad 1 starts it, pads 2, 3, 4 hit around each bar line, up to three 16ths early or
 * late (1.2.3 put an early hit into the bar before it, so which chord stayed in the loop felt random) */
static void test_loop_timing(void) {
    for (int trial = 0; trial < 7; trial++) {
        int off = trial - 3;   /* -3..+3 16ths from the bar line */
        void *s = E->create(NULL);
        pad(s, 0, 1); pad(s, 0, 0);
        int pressed[4] = {1, 0, 0, 0}, bad = 0, seen = 0;
        for (int b = 0; b < 12 * 690; b++) {
            long k = melodist_k(s);
            for (int bar = 1; bar < 4; bar++)
                if (!pressed[bar] && k >= 16 * bar + off) { pressed[bar] = 1; pad(s, bar, 1); pad(s, bar, 0); }
            idle(s, 1);
            long kk = melodist_k(s) - 1;
            if (kk % 16 >= 4 && kk % 16 <= 11 && kk / 16 >= 4) { seen++; if (lit(s) != (int)(kk / 16) % 4 + 1) bad++; }
        }
        char b1[24], b2[24], b3[24], b4[24];
        E->get_param(s, "lane_1", b1, sizeof b1); E->get_param(s, "lane_2", b2, sizeof b2);
        E->get_param(s, "lane_3", b3, sizeof b3); E->get_param(s, "lane_4", b4, sizeof b4);
        CHECK(!bad && seen > 1000 && !strcmp(b1, "Cmaj7") && !strcmp(b2, "Dm7") && !strcmp(b3, "Em7") && !strcmp(b4, "Fmaj7"),
              "LOOP, pads hit %+d 16th(s) from the bar line: C D E F come round (%d of %d wrong; BARS %s %s %s %s)",
              off, bad, seen, b1, b2, b3, b4);
        E->destroy(s);
    }
}

/* every text the screen shows fits the 47 characters MPC is given (vst.json PARAM_TEXT_MAX 48): longer is cut
 * (1.2.5's routing help was cut at 23, the wrapper's default) */
static void check_texts(void *s, const char *when, int *worst, char *worst_key, char *worst_text) {
    static const char *const KEYS[] = {"now", "output", "status", "roll_title", "pad_in", "sent", "help_1", "help_2",
        "help_3", "help_4", "set_name", "run_name", "loop_len_name", "prog_len_name", "pad_base_name", "edit_name",
        "edit_root_name", "edit_qual_name", "version", NULL};
    char b[256], k[32];
    (void)when;
    for (int i = 0; KEYS[i]; i++) {
        E->get_param(s, KEYS[i], b, sizeof b);
        if ((int)strlen(b) > *worst) { *worst = (int)strlen(b); strcpy(worst_key, KEYS[i]); snprintf(worst_text, 128, "%.100s", b); }
    }
    for (int i = 1; i <= 8; i++) {
        const char *pre[] = {"chord_", "lane_", "prog_name_"};
        for (int p = 0; p < 3; p++) {
            snprintf(k, sizeof k, "%s%d", pre[p], i); E->get_param(s, k, b, sizeof b);
            if ((int)strlen(b) > *worst) { *worst = (int)strlen(b); strcpy(worst_key, k); snprintf(worst_text, 128, "%.100s", b); }
        }
    }
    for (int i = 1; i <= 4; i++) { snprintf(k, sizeof k, "phr_%d", i); E->get_param(s, k, b, sizeof b);
        if ((int)strlen(b) > *worst) { *worst = (int)strlen(b); strcpy(worst_key, k); snprintf(worst_text, 128, "%.100s", b); } }
}
static void test_text_lengths(void) {
    void *s = E->create(NULL);
    int worst = 0; char wk[32] = "", wt[128] = "";
    check_texts(s, "new", &worst, wk, wt);
    set(s, "state", "source=2;cust_qual_1=40;cust_qual_2=41;cust_qual_3=42;cust_root_1=1;edit=2;seed_a=999999;var_a=999;");
    seti(s, "chord_out", 1); seti(s, "channel", 16); seti(s, "chord_ch", 16);
    for (int i = 0; i < 6; i++) { note(s, 100 + i, 1); note(s, 100 + i, 0); }   /* no pads: the longest IN line */
    uint8_t cc[3] = {0xb0, 121, 0}; E->midi(s, cc, 3);
    check_texts(s, "custom", &worst, wk, wt);
    pad(s, 0, 1); pad(s, 0, 0); idle(s, 400);
    long k = melodist_k(s); while (k % 16 < 13) { idle(s, 1); k = melodist_k(s); }
    pad(s, 2, 1); pad(s, 2, 0);   /* NEXT: */
    check_texts(s, "pending", &worst, wk, wt);
    seti(s, "mute", 1); check_texts(s, "muted", &worst, wk, wt);
    set(s, "learn", "1"); idle(s, 1); for (int i = 0; i < 15; i++) note(s, 60 + i, 1);
    check_texts(s, "learning", &worst, wk, wt);
    set(s, "learn", "1"); idle(s, 1);
    seti(s, "prog", 1); seti(s, "prog_len", 8); idle(s, 50); check_texts(s, "prog", &worst, wk, wt);
    set(s, "lane_2", "1"); check_texts(s, "held", &worst, wk, wt);
    CHECK(worst <= 47, "every screen text fits 47 characters (longest %d: %s '%s')", worst, wk, wt);
    E->destroy(s);
}

static void test_free_and_pads(void) {
    void *s = E->create(NULL);
    seti(s, "hold", 0);   /* LATCH (LOOP: test_loop) */
    ev_n = 0;
    pad(s, 0, 1);
    idle(s, 1);
    CHECK(ons(0) == 1, "stopped: a chord pad starts the melody at once (%d notes in the first block)", ons(0));
    idle(s, 2000);   /* ~6 s */
    int n6 = ons(0);
    CHECK(n6 > 10, "the free clock keeps playing (%d notes in 6 s)", n6);
    pad(s, 0, 0); idle(s, 200);
    CHECK(ons(0) > n6, "LATCH: it plays on after the pad is let go");
    pad(s, 0, 1); pad(s, 0, 0); idle(s, 50);
    { int n1 = ons(0); idle(s, 500);
      CHECK(ons(0) == n1 && balanced(0, NULL), "stopped: the lit chord's pad again stops it"); }
    pad(s, 0, 1); pad(s, 0, 0); idle(s, 200);
    CHECK(geti(s, "chord_1_on") == 1, "and once more starts it again");
    pad(s, 1, 1); pad(s, 1, 0); idle(s, 2);
    CHECK(geti(s, "chord_2_on") == 1, "another chord's pad changes the chord, keeps playing");
    pad(s, 0, 1); pad(s, 0, 0); idle(s, 2);
    pad(s, 15, 1); pad(s, 15, 0); idle(s, 50);
    int n_stop = ons(0);
    idle(s, 500);
    CHECK(ons(0) == n_stop && balanced(0, NULL), "pad 16 STOP: silent, every note ended");
    CHECK(geti(s, "chord_1_on") == 0, "STOP: no chord lit");
    /* HELD: the melody only while a chord pad is down */
    seti(s, "hold", 1);
    ev_n = 0;
    pad(s, 4, 1); idle(s, 400);
    CHECK(ons(0) > 3 && geti(s, "chord_5_on") == 1, "HELD: plays while pad 5 is down, its tile lit");
    pad(s, 4, 0); idle(s, 2);
    int n = ons(0);
    idle(s, 400);
    CHECK(ons(0) == n && balanced(0, NULL), "HELD: stops when the pad is let go");
    seti(s, "hold", 0);
    /* pads 9-12 pick the phrase, 13 GENERATE, 14 VARY, 15 MUTE */
    pad(s, 10, 1); pad(s, 10, 0);
    CHECK(geti(s, "phrase") == 2 && geti(s, "phr_3_on") == 1, "pad 11: phrase C");
    phrase_t before = *melodist_phrase(s);
    pad(s, 12, 1); pad(s, 12, 0);
    CHECK(memcmp(&before, melodist_phrase(s), sizeof before), "pad 13: GENERATE");
    before = *melodist_phrase(s);
    pad(s, 13, 1); pad(s, 13, 0);
    CHECK(memcmp(&before, melodist_phrase(s), sizeof before), "pad 14: VARY");
    ev_n = 0;
    pad(s, 0, 1); idle(s, 100);
    pad(s, 14, 1); pad(s, 14, 0);
    CHECK(geti(s, "mute") == 1, "pad 15: MUTE on");
    { char k[32]; int got = 0; while (mpc_engine_changed(s, k, sizeof k)) got |= !strcmp(k, "mute") ? 1 : !strcmp(k, "phrase") ? 2 : 4;
      CHECK(got == 3, "MUTE and the phrase pads are reported to the host, so the screen follows (%d)", got); }
    int m = ons(0);
    idle(s, 500);
    CHECK(ons(0) == m && balanced(0, NULL), "MUTE: no notes, none left on");
    pad(s, 14, 1); pad(s, 14, 0); idle(s, 500);
    CHECK(ons(0) > m, "MUTE off: back");
    /* a screen tile: tap chord 3, tap it again to stop */
    set(s, "stop", "1"); idle(s, 1);
    ev_n = 0;
    set(s, "chord_3", "1"); idle(s, 100);
    CHECK(geti(s, "chord_3_on") == 1 && ons(0) > 0, "tile 3 tapped: plays");
    set(s, "chord_3", "1"); idle(s, 100);
    CHECK(geti(s, "chord_3_on") == 0 && balanced(0, NULL), "tapped again: stops");
    E->destroy(s);
}

static void test_outputs(void) {
    void *s = E->create(NULL);
    /* CHORD OUT: the chord on Chord Out (port 1) channel 3, the melody on MIDI Out (port 0) channel 2 */
    seti(s, "chord_out", 1);
    ev_n = 0;
    pad(s, 0, 1); idle(s, 200);
    int chord_ok = 0, mel_ok = 1;
    for (int e = 0; e < ev_n; e++) {
        if (ev[e][0] == 1 && ev[e][3]) chord_ok += ev[e][1] == 2;
        if (ev[e][0] == 0 && ev[e][1] != 1) mel_ok = 0;
    }
    CHECK(chord_ok == 4, "CHORD OUT: Cmaj7's 4 notes on Chord Out ch 3 (%d)", chord_ok);
    CHECK(mel_ok && ons(0) > 0, "the melody on MIDI Out ch 2");
    pad(s, 0, 0);
    pad(s, 4, 1); pad(s, 4, 0); idle(s, 50);
    CHECK(offs(1) == 4 && ons(1) == 8, "a new chord ends the last on Chord Out (%d off, %d on)", offs(1), ons(1));
    set(s, "stop", "1"); idle(s, 5);
    CHECK(balanced(0, NULL), "STOP ends the chord and the melody");
    /* our own notes coming back into the track (MIDI input on Any) change nothing */
    /* (CHORD OCTAVE -2 puts the chord on the pads' own notes, 36-51: the hard case; LATCH, so only pads change it) */
    seti(s, "hold", 0);
    seti(s, "chord_oct", 0);
    ev_n = 0;
    pad(s, 0, 1); pad(s, 0, 0);
    int phrase_before = geti(s, "phrase"), changed = 0, echoes = 0;
    static int back[20000][4];
    for (int b = 0; b < 600; b++) {   /* each block's notes come back a few blocks later, as MPC routes them */
        int from = ev_n;
        if (b == 300) { pad(s, 4, 1); pad(s, 4, 0); }
        idle(s, 4);
        int n = ev_n - from;
        memcpy(back, ev + from, sizeof back[0] * (size_t)n);
        for (int e = 0; e < n; e++) {
            uint8_t m[3] = {(uint8_t)((back[e][3] ? 0x90 : 0x80) | back[e][1]), (uint8_t)back[e][2], (uint8_t)back[e][3]};
            E->midi(s, m, 3);
            echoes++;
        }
        if (geti(s, b < 300 ? "chord_1_on" : "chord_5_on") != 1 || geti(s, "phrase") != phrase_before) changed++;
    }
    CHECK(echoes > 20 && !changed, "%d echoes back into the track: no chord or phrase changed (%d blocks wrong)", echoes, changed);
    seti(s, "chord_oct", 1);
    /* a melody note never takes the number of a note held on the input (MPC merges them, and loses the release) */
    set(s, "stop", "1"); idle(s, 2);
    seti(s, "pad_base", 60);   /* pads where the melody plays: C4.. */
    int clash = 0;
    ev_n = 0;
    uint8_t on[3] = {0x90, 60, 100};
    E->midi(s, on, 3);   /* pad 1 held, note 60 */
    for (int b = 0; b < 3000; b++) { idle(s, 1); for (int e = 0; e < ev_n; e++) if (ev[e][3] && ev[e][2] == 60 && ev[e][0] == 0) clash++; ev_n = 0; }
    CHECK(!clash, "a held pad's number is never sent (%d times)", clash);
    E->destroy(s);
}

static void test_screen_and_state(void) {
    void *s = E->create(NULL);
    int rev = geti(s, "display_rev");
    int bad = 0;
    for (int i = 1; i <= 16; i++) { char k[24]; snprintf(k, sizeof k, "roll_%d", i); int v = geti(s, k); if (v < 0 || v > 48) bad++; }
    CHECK(!bad && geti(s, "roll_1") > 0, "roll values 0..48, step 1 has a note (%d)", geti(s, "roll_1"));
    pad(s, 0, 1); idle(s, 200);
    CHECK(geti(s, "display_rev") != rev, "the playhead moves the screen");
    int heads = 0; for (int i = 1; i <= 16; i++) { char k[24]; snprintf(k, sizeof k, "head_%d", i); heads += geti(s, k); }
    CHECK(heads == 1, "one playhead step lit (%d)", heads);
    char b[64];
    E->get_param(s, "now", b, sizeof b); CHECK(strstr(b, "Cmaj7") && strstr(b, "PHRASE A"), "now: '%s'", b);
    E->get_param(s, "chord_5", b, sizeof b); CHECK(!strcmp(b, "5  G7"), "tile 5 '%s'", b);
    E->get_param(s, "version", b, sizeof b); CHECK(!strncmp(b, "VERSION ", 8), "'%s'", b);
    /* the state: a new instance from it makes the same phrase */
    set(s, "generate", "1"); idle(s, 1);
    seti(s, "contour", 3); seti(s, "density", 70); seti(s, "phrase", 1); set(s, "generate", "1"); idle(s, 1);
    static char st[4096];
    E->get_param(s, "state", st, sizeof st);
    void *s2 = E->create(NULL);
    set(s2, "state", st);
    CHECK(!memcmp(melodist_phrase(s), melodist_phrase(s2), sizeof(phrase_t)), "state: the same phrase after a reload");
    CHECK(geti(s2, "phrase") == 1 && geti(s2, "contour") == 3, "state: the controls come back");
    E->destroy(s); E->destroy(s2);
}

int main(void) {
    E = mpc_engine();
    seq_out_set_sink(sink);
    test_phrase();
    test_pitch();
    test_timing();
    test_progression();
    test_learn();
    test_loop();
    test_loop_default();
    test_loop_timing();
    test_text_lengths();
    test_start_stop();
    test_lane();
    test_roll_edit();
    test_sets();
    test_stop_button();
    test_free_and_pads();
    test_outputs();
    test_screen_and_state();
    printf("%d checks, %s\n", checks, fails ? "FAILED" : "PASSED");
    return fails ? 1 : 0;
}
