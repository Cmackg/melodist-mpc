/* Melodist: melodies that follow the chords you pick on the pads.
 *
 * Pads 1-8 pick a chord (the key/scale's chords, or eight of your own). The melody is a phrase of 1, 2 or 4 bars,
 * made from the MELODY controls and a seed: GENERATE rolls a new seed, VARY changes a few notes of it, and every
 * control reshapes the same phrase (the phrase is a function of seed and controls, so a project reopens with the
 * same melody). Four phrases A-D (pads 9-12) can be switched live. The phrase is stored as steps on a 16th grid,
 * each note a position on the scale ladder relative to the chord's root plus whether it must be a chord tone; it is
 * turned into notes as it plays, against the chord picked at that moment, so the same phrase follows every chord.
 *
 * Timing: with the sequencer playing, steps sit on the song position (MPC's ppqPos, wrapper HAS_SONG_POS; see
 * mpc-vst-plugins docs/MIDI_TIMING.md): each block sends the steps it is about to play, phrase step = song 16th mod
 * phrase length, so it is in time with the bars and a loop or locate never shifts it. Stopped, a pad starts a free
 * clock at the host tempo, from step 0.
 *
 * Out: the melody on the "Melodist MIDI Out" ALSA port, the chords (CHORD OUT) on "Melodist Chord Out"; MPC OS
 * ignores VST MIDI output, and its track filter ignores a plugin port's channels (OS 3.10.1), so tracks pick by port.
 * A preview synth plays both on this track. The live phrase roll (16 meters) reaches the screen through display_rev. */
#include "engine.h"
#include "seq_out.h"
#include "synth.h"
#include "theory.h"
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SR 44100
#define MEL_VERSION "1.2.6"
#define MAX_STEPS 128           /* 8 bars of 16ths */
#define LATE_MS 400             /* our own notes coming back into this track, at most this late */
#define ROLL_N 16               /* the phrase roll: one bar, a meter a 16th */
#define ROLL_TOP 24             /* roll heights 1..24 (onset), 25..48 the same height held */

enum { SRC_SCALE, SRC_SET, SRC_CUSTOM };   /* (before 1.1.3: 0 scale, 1 custom; load_state maps it) */
enum { HOLD_LATCH, HOLD_HELD, HOLD_LOOP };   /* LOOP (1.2.2): latched, and the bars' chords come round again */
enum { CT_FREE, CT_RISE, CT_FALL, CT_ARCH, CT_DIP, CT_WAVE, NUM_CONTOURS };

enum {
    P_KEY, P_SCALE, P_SOURCE, P_EXT, P_EDIT, P_CROOT, P_CQUAL = P_CROOT + NUM_SLOTS,
    P_LENGTH = P_CQUAL + NUM_SLOTS, P_GRID, P_DENSITY, P_SYNC, P_SWING, P_GATE,
    P_CONTOUR, P_RANGE, P_REGISTER, P_SMOOTH, P_CTONES, P_REPEAT, P_VELOCITY, P_ACCENT,
    P_PHRASE, P_SEED, P_VAR = P_SEED + 4, P_PREV = P_VAR + 4,
    P_HOLD = P_PREV + 4, P_PAD_BASE, P_CHANNEL, P_CHORD_OUT, P_CHORD_CH, P_CHORD_OCT, P_SOUND, P_LEVEL, P_MUTE,
    P_PROG, P_PROG_LEN, P_PROG1,   /* PROGRESSION: on, its length in bars, each bar's chord (0 rest, 1-8 a chord pad) */
    P_LEARN1 = P_PROG1 + 8,        /* LEARN: the note each of the 16 pads sends (-1 none: PAD 1 NOTE, chromatic) */
    P_SET = P_LEARN1 + 16,         /* CHORDS FROM = SET: which of Chordsmith's chord sets */
    P_LOOP_LEN,                    /* BARS: how many bars the chord loop (and BARS) has, apart from the phrase (1.2.3) */
    P_MIDI_HELP,                   /* SETUP: MIDI OUT shows how to route the ports instead of its controls (screen only) */
    NUM_P
};
static const struct { const char *key; int min, max, def; } PDEF[NUM_P] = {
    {"key", 0, 11, 0}, {"scale", 0, NUM_SCALES - 1, SCALE_MAJOR}, {"source", 0, 2, SRC_SCALE},
    {"extension", 0, NUM_EXTS - 1, EXT_7TH}, {"edit", 0, NUM_SLOTS - 1, 0},
    {"cust_root_1", 0, 11, 0}, {"cust_root_2", 0, 11, 2}, {"cust_root_3", 0, 11, 4}, {"cust_root_4", 0, 11, 5},
    {"cust_root_5", 0, 11, 7}, {"cust_root_6", 0, 11, 9}, {"cust_root_7", 0, 11, 11}, {"cust_root_8", 0, 11, 0},
    {"cust_qual_1", 0, 127, 0}, {"cust_qual_2", 0, 127, 1}, {"cust_qual_3", 0, 127, 1}, {"cust_qual_4", 0, 127, 0},
    {"cust_qual_5", 0, 127, 0}, {"cust_qual_6", 0, 127, 1}, {"cust_qual_7", 0, 127, 2}, {"cust_qual_8", 0, 127, 0},
    {"length", 0, 3, 1}, {"grid", 0, 1, 1}, {"density", 0, 100, 55}, {"sync", 0, 100, 25}, {"swing", 50, 75, 50},
    {"gate", 10, 100, 85},
    {"contour", 0, NUM_CONTOURS - 1, CT_FREE}, {"range", 0, 2, 1}, {"register", 0, 4, 2}, {"smooth", 0, 100, 70},
    {"chord_tones", 0, 100, 55}, {"repeat", 0, 100, 50}, {"velocity", 1, 127, 100}, {"accent", 0, 100, 40},
    {"phrase", 0, 3, 0},
    {"seed_a", 0, 999999, 1}, {"seed_b", 0, 999999, 2}, {"seed_c", 0, 999999, 3}, {"seed_d", 0, 999999, 4},
    {"var_a", 0, 999, 0}, {"var_b", 0, 999, 0}, {"var_c", 0, 999, 0}, {"var_d", 0, 999, 0},
    {"prev_a", -1, 999999, -1}, {"prev_b", -1, 999999, -1}, {"prev_c", -1, 999999, -1}, {"prev_d", -1, 999999, -1},
    {"hold", 0, 2, HOLD_LOOP}, {"pad_base", 0, 112, 36}, {"channel", 1, 16, 2},
    {"chord_out", 0, 1, 0}, {"chord_ch", 1, 16, 3}, {"chord_oct", 0, 4, 1},
    {"sound", 0, 1, 1}, {"synth_level", 0, 100, 70}, {"mute", 0, 1, 0},
    {"prog", 0, 1, 0}, {"prog_len", 1, 8, 4},
    {"prog_1", 0, 8, 1}, {"prog_2", 0, 8, 6}, {"prog_3", 0, 8, 4}, {"prog_4", 0, 8, 5},
    {"prog_5", 0, 8, 1}, {"prog_6", 0, 8, 3}, {"prog_7", 0, 8, 4}, {"prog_8", 0, 8, 5},
    {"learn_1", -1, 127, -1}, {"learn_2", -1, 127, -1}, {"learn_3", -1, 127, -1}, {"learn_4", -1, 127, -1},
    {"learn_5", -1, 127, -1}, {"learn_6", -1, 127, -1}, {"learn_7", -1, 127, -1}, {"learn_8", -1, 127, -1},
    {"learn_9", -1, 127, -1}, {"learn_10", -1, 127, -1}, {"learn_11", -1, 127, -1}, {"learn_12", -1, 127, -1},
    {"learn_13", -1, 127, -1}, {"learn_14", -1, 127, -1}, {"learn_15", -1, 127, -1}, {"learn_16", -1, 127, -1},
    {"set", 0, 255, 0}, {"loop_len", 1, 8, 4}, {"midi_help", 0, 1, 0},
};

/* one phrase: per 16th step, a note starts there (len > 0) or not */
typedef struct {
    int n;                          /* steps: 16, 32, 64 or 128 */
    unsigned char len[MAX_STEPS];   /* 0: no note starts here; else its length in 16ths, to the next note */
    signed char pos[MAX_STEPS];     /* scale steps above (below) the chord's root, around the register */
    unsigned char ct[MAX_STEPS];    /* 0: any scale note, 1: a chord tone, 2: the root (the phrase's last note) */
    unsigned char vel[MAX_STEPS];
} phrase_t;

typedef struct {
    int p[NUM_P];
    phrase_t ph;
    int dirty;                      /* a control changed: generate the phrase again before the next step */
    /* chords */
    int slot;                       /* the chord the melody follows, -1 none */
    int last_slot;                  /* the last chord picked (pad 16 / PLAY start again with it), -1 none */
    long sent_mel, sent_chord;      /* note-ons sent on MIDI Out and Chord Out, for SETUP */
    unsigned char pend_report[NUM_P];   /* settings the engine changed itself, to report to the host (screen follows) */
    unsigned held_pads;             /* bit i: chord pad i held */
    unsigned char held_in[128];     /* input notes down (a melody note never takes their number: MPC merges them) */
    /* time */
    long now;                       /* frames rendered */
    float bpm;
    int playing;                    /* the host transport, as song_pos last said */
    int song;                       /* song_pos has been called (the host gives a position) */
    int running;                    /* the melody is stepping (transport, or the free clock) */
    int prog_stopped;               /* PROGRESSION, transport playing: STOP pressed (a chord pad starts it again) */
    int prog_bar;                   /* the progression bar last played, -1 none */
    int free_clock;                 /* stopped transport: a pad started our own clock */
    double sent_to;                 /* everything before this beat was sent */
    double free_pos;                /* free clock position, beats */
    long k_next;                    /* the next 16th to play (absolute) */
    long k_base;                    /* phrase step = (k - k_base) mod n */
    int step;                       /* the phrase step last played, -1 none (the roll's playhead) */
    /* sounding */
    int mel_note, mel_ch;           /* -1: none */
    double mel_off;                 /* beat the melody note ends */
    int chord_n, chord_note[MAX_VOICE];   /* CHORD OUT notes sounding */
    voicing_t prev_chord;
    unsigned char ref[32][128];     /* notes sounding per output (0-15 MIDI Out channels, 16-31 Chord Out) */
    unsigned char pend_on[16][128], pend_off[16][128];   /* echo filter: notes we sent that may come back */
    long on_at[16][128], off_at[16][128];
    int port_ok;
    synth_t synth;
    float mix[256], lim;
    unsigned rng;
    /* screen */
    atomic_uint taps;               /* screen taps, handled on the audio thread */
    atomic_int display_rev;
    int roll[ROLL_N], roll_bar, head;   /* what the roll shows (bar shown, playhead 0..15 or -1) */
    char now_text[64];
    int last_pitch;
    unsigned changed;               /* (unused since 1.2.1: pend_report) */
    int learning;                   /* LEARN: the pad to tap next (0-15), -1 not learning */
    int last_in, last_pad;          /* the last note-on in, and the pad it is (-1 none), for SETUP's readout */
    char hist[6][12];               /* what came in last, for SETUP: "24>P1" a pad, "CC123" a controller, PLAY/STOP/LOC */
    int hist_n;
    double idle_ppq;                /* the host's position while stopped: a move is STOP (or a locate) */
    /* the roll, edited by touch: per phrase A-D and 16th, 0 as generated, 1 a rest, 64 + p a note at ladder place p */
    signed char edit[4][MAX_STEPS];
    int view;                       /* the phrase bar the roll holds (a BARS tap or a touch), -1 follows playback */
    unsigned roll_touched;          /* roll columns the host moved with a touch: reported back (put back) */
    int lane[8];                    /* the chord each loop bar (BARS) had last time round: -2 not yet, -1 rest, a slot */
    int cbar;                       /* the loop bar playing (0..loop_len-1), -1 none */
    int lane_done[8], lane_done_ok; /* lane as the last whole time round left it (KEEP and LOOP take that one) */
    long pad_k;                     /* LOOP: the 16th a chord pad was last pressed for (that bar plays it, not the loop) */
    int resuming;                   /* START (not a chord pad) is starting the free clock: the loop goes on */
    int pad_fresh;                  /* a chord pad came in since the last block (it counts for the sequencer's Start) */
    int pending;                    /* LOOP: a pad pressed in a bar's last beat, for the next bar (-1 none) */
} inst_t;

enum { TAP_GENERATE, TAP_VARY, TAP_BACK, TAP_STOP, TAP_PANIC, TAP_PHRASE0, TAP_CHORD0 = TAP_PHRASE0 + 4, TAP_CLEAR = 28, TAP_KEEP = 29, TAP_LEARN = 30 };

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static int flats(const inst_t *s) { return key_uses_flats(s->p[P_KEY], s->p[P_SCALE]); }

static void slot_chord(const inst_t *s, int slot, chord_t *c) {
    if (s->p[P_SOURCE] == SRC_CUSTOM) chord_from_quality(s->p[P_CROOT + slot], s->p[P_CQUAL + slot], c);
    else if (s->p[P_SOURCE] == SRC_SET) { if (!set_chord(s->p[P_KEY], clampi(s->p[P_SET], 0, NUM_CHORD_SETS - 1), slot, c)) c->n = 0; }
    else if (slot < 7) diatonic_chord(s->p[P_KEY], s->p[P_SCALE], slot, s->p[P_EXT], c);
    else diatonic_chord(s->p[P_KEY], s->p[P_SCALE], 0, s->p[P_EXT], c);   /* pad 8: the tonic again */
}

/* ------------------------------------------------------------------ the phrase */

typedef struct { unsigned x; } rng_t;
static unsigned rnext(rng_t *r) { r->x ^= r->x << 13; r->x ^= r->x >> 17; r->x ^= r->x << 5; return r->x; }
static float runi(rng_t *r) { return (rnext(r) >> 8) / 16777216.0f; }
static int rint_(rng_t *r, int n) { return n > 0 ? (int)(rnext(r) % (unsigned)n) : 0; }
static unsigned mix_seed(unsigned a, unsigned b) {
    unsigned x = a * 0x9e3779b1u ^ (b + 0x7f4a7c15u) * 0x85ebca6bu;
    x ^= x >> 15; x *= 0x2c1b3c6du; x ^= x >> 12;
    return x ? x : 0x1234567u;
}

/* how strong a 16th of the bar is: the downbeat, beats, 8ths, 16ths */
static float weight(int i) {
    i &= 15;
    return i == 0 ? 1.0f : i == 8 ? 0.85f : (i & 3) == 0 ? 0.7f : (i & 1) == 0 ? 0.45f : 0.25f;
}

static int range_steps(int r) { return r == 0 ? 7 : r == 1 ? 10 : 14; }

/* where CONTOUR wants the melody at t (0..1 through the phrase), in scale steps, or 99 for FREE */
static float contour(int c, float t, int half, int bars) {
    const float pi = 3.14159265f;
    switch (c) {
    case CT_RISE: return -half + 2.0f * half * t;
    case CT_FALL: return half - 2.0f * half * t;
    case CT_ARCH: return -half + 2.0f * half * sinf(pi * t);
    case CT_DIP:  return half - 2.0f * half * sinf(pi * t);
    case CT_WAVE: return half * sinf(2 * pi * t * (bars >= 2 ? bars / 2 : 1));
    default:      return 99;
    }
}

/* one note's step from prev: SMOOTH picks steps (0-2) over leaps (3-5), the direction leans to the contour */
static int next_pos(const inst_t *s, rng_t *r, int prev, float target, int half) {
    float smooth = s->p[P_SMOOTH] / 100.0f;
    int size = runi(r) < smooth ? (runi(r) < 0.18f ? 0 : 1 + (runi(r) < 0.3f)) : 3 + rint_(r, 3);
    int dir;
    if (target > 98) {   /* FREE: a walk that leans back toward the middle when it strays */
        float lean = prev > half / 2 ? 0.3f : prev < -half / 2 ? 0.7f : 0.5f;
        dir = runi(r) < lean ? 1 : -1;
    } else {
        float d = target - prev;
        dir = fabsf(d) < 0.75f ? (runi(r) < 0.5f ? 1 : -1) : (runi(r) < 0.8f ? (d > 0 ? 1 : -1) : (d > 0 ? -1 : 1));
        if (size > 2 && fabsf(d) < size) size = (int)(fabsf(d) + 0.5f) > 1 ? (int)(fabsf(d) + 0.5f) : 1;
    }
    int p = prev + dir * size;
    if (p > half) p = prev - size > -half ? prev - size : half;
    if (p < -half) p = prev + size < half ? prev + size : -half;
    return p;
}

/* bar b's rhythm: onsets drawn by DENSITY and how strong each 16th is; SYNC moves the weight off the beat */
static void gen_rhythm(const inst_t *s, rng_t *r, unsigned char *on16) {
    float dens = s->p[P_DENSITY] / 100.0f, sync = s->p[P_SYNC] / 100.0f;
    int g = s->p[P_GRID] == 0 ? 2 : 1, count = 0;
    for (int i = 0; i < 16; i++) {
        on16[i] = 0;
        if (i % g) continue;
        float w = weight(i), ws = w + sync * (0.8f - w) * 1.25f;   /* sync 1: off-beats outweigh the beats */
        if (ws < 0.05f) ws = 0.05f;
        float pr = dens * 1.7f * ws;
        if (pr > 0.97f) pr = 0.97f;
        if (runi(r) < pr) { on16[i] = 1; count++; }
    }
    if (!count) on16[runi(r) < sync ? (g == 2 ? 2 : 3) : 0] = 1;   /* never a silent bar */
}

static void gen_phrase(const inst_t *s, phrase_t *ph) {
    int a = clampi(s->p[P_PHRASE], 0, 3);
    rng_t r = {mix_seed((unsigned)s->p[P_SEED + a], 0)};
    int bars = 1 << clampi(s->p[P_LENGTH], 0, 3), n = 16 * bars;
    int half = range_steps(s->p[P_RANGE]) / 2;
    float rep = s->p[P_REPEAT] / 100.0f, ct = s->p[P_CTONES] / 100.0f, acc = s->p[P_ACCENT] / 100.0f;
    memset(ph, 0, sizeof *ph);
    ph->n = n;
    unsigned char on[MAX_STEPS];
    signed char pos[MAX_STEPS];
    int src[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
    /* bar form: a second bar answers the first (A A'), four go A A' A B, eight repeat those four with a new end: a
     * repeated bar keeps the rhythm and the shape, then its last notes go their own way, so it answers instead of
     * echoing */
    for (int b = 0; b < bars; b++) {
        if (b >= 4) { if (runi(&r) < rep) src[b] = b - 4; continue; }
        if (b > 0 && runi(&r) < rep) src[b] = b == 3 ? 1 : 0;
        if (b == 3 && src[3] >= 0 && runi(&r) < 0.5f) src[3] = -1;   /* the B */
    }
    if (bars == 8 && src[7] >= 0 && runi(&r) < 0.6f) src[7] = -1;   /* the second half ends its own way */
    int prev = (int)contour(s->p[P_CONTOUR], 0, half, bars);
    if (prev > 98) prev = rint_(&r, 3) - 1;
    for (int b = 0; b < bars; b++) {
        unsigned char *o = on + 16 * b;
        if (src[b] >= 0) {
            memcpy(o, on + 16 * src[b], 16);
            int shift = rint_(&r, 3) - 1;   /* the copy moves up or down a step, as a sequence would */
            int last = -1;
            for (int i = 0; i < 16; i++) if (o[i]) { pos[16 * b + i] = (signed char)clampi(pos[16 * src[b] + i] + shift, -half, half); last = i; }
            /* the answer: the last third of the bar's notes are new */
            int from = 11 + rint_(&r, 3);
            for (int i = from; i < 16; i++) if (i > last - 1 || !o[i]) {
                o[i] = (s->p[P_GRID] == 0 && (i & 1)) ? 0 : runi(&r) < s->p[P_DENSITY] / 100.0f * weight(i) * 1.5f;
            }
            for (int i = 0; i < 16; i++) if (o[i] && i >= from) {
                float t = (16.0f * b + i) / n;
                int pv = 16 * b + i > 0 ? pos[16 * b + i - 1] : prev;
                for (int j = 16 * b + i - 1; j >= 0; j--) if (on[j]) { pv = pos[j]; break; }
                pos[16 * b + i] = (signed char)next_pos(s, &r, pv, contour(s->p[P_CONTOUR], t, half, bars), half);
            }
            for (int i = 0; i < 16; i++) if (o[i]) prev = pos[16 * b + i];
        } else {
            gen_rhythm(s, &r, o);
            for (int i = 0; i < 16; i++) {
                if (!o[i]) continue;
                float t = (16.0f * b + i) / n;
                prev = next_pos(s, &r, prev, contour(s->p[P_CONTOUR], t, half, bars), half);
                pos[16 * b + i] = (signed char)prev;
            }
        }
    }
    /* VARY: a few notes move a step or two, a few weak 16ths come or go; var 0 is the phrase as generated */
    int var = s->p[P_VAR + a];
    if (var > 0) {
        rng_t v = {mix_seed((unsigned)s->p[P_SEED + a], (unsigned)var)};
        int g = s->p[P_GRID] == 0 ? 2 : 1;
        for (int i = 0; i < n; i++) {
            if (on[i] && runi(&v) < 0.25f) pos[i] = (signed char)clampi(pos[i] + (runi(&v) < 0.5f ? -1 : 1) * (1 + (runi(&v) < 0.3f)), -half, half);
            if (i % g == 0 && weight(i) < 0.6f && runi(&v) < 0.12f) {
                if (on[i]) on[i] = 0;
                else { on[i] = 1; int pv = 0; for (int j = i - 1; j >= 0; j--) if (on[j]) { pv = pos[j]; break; } pos[i] = (signed char)clampi(pv + (runi(&v) < 0.5f ? -1 : 1), -half, half); }
            }
        }
        if (!memchr(on, 1, (size_t)n)) { on[0] = 1; pos[0] = 0; }
    }
    /* chord tones and accents, drawn for the generated notes in order (so an edit elsewhere changes none of them) */
    unsigned char ctv[MAX_STEPS] = {0}, velv[MAX_STEPS] = {0};
    int first = -1, last = -1;
    for (int i = 0; i < n; i++) if (on[i]) { if (first < 0) first = i; last = i; }
    for (int i = 0; i < n; i++) {
        if (!on[i]) continue;
        float w = weight(i);
        ctv[i] = i == last ? 2 : (w >= 0.7f || runi(&r) < ct) ? 1 : 0;
        float vel = s->p[P_VELOCITY] * (1.0f - acc * 0.45f * (1.0f - w)) + (runi(&r) - 0.5f) * 14.0f * acc;
        velv[i] = (unsigned char)clampi((int)lrintf(vel), 1, 127);
    }
    /* the roll's edits: a rest, or a note at a place on the ladder, played exactly there (no chord-tone snap) */
    for (int i = 0; i < n; i++) {
        int e = s->edit[a][i];
        if (e == 1) on[i] = 0;
        else if (e >= 2) {
            if (!on[i]) velv[i] = (unsigned char)clampi((int)lrintf(s->p[P_VELOCITY] * (1.0f - acc * 0.45f * (1.0f - weight(i)))), 1, 127);
            on[i] = 1;
            pos[i] = (signed char)(e - 64);
            ctv[i] = 0;
        }
    }
    /* lengths: each note to the next; the last runs to the phrase's first (it loops) */
    first = -1;
    for (int i = 0; i < n; i++) if (on[i]) { first = i; break; }
    for (int i = 0; i < n; i++) {
        if (!on[i]) continue;
        int j = i + 1;
        while (j < n && !on[j]) j++;
        int len = j < n ? j - i : n - i + first;
        ph->len[i] = (unsigned char)clampi(len, 1, 16);
        ph->pos[i] = pos[i];
        ph->ct[i] = ctv[i];
        ph->vel[i] = velv[i];
    }
}

/* the note for phrase step i against chord c: the scale ladder from the chord's root, then a chord tone if the
 * step wants one (the nearest, leaning the way the melody moves) */
static int pitch_of(const inst_t *s, const chord_t *c, int i, int prev_pos) {
    int key = s->p[P_KEY], scale = s->p[P_SCALE];
    /* the ladder starts at the chord's root, or for a root off the scale at the scale note just below it */
    int k0 = scale_degree(key, scale, c->root);
    if (k0 < 0) {
        k0 = 0;
        for (int d = 1; d < 7; d++)
            if ((c->root - scale_note(key, scale, d) + 24) % 12 < (c->root - scale_note(key, scale, k0) + 24) % 12) k0 = d;
    }
    /* the root's note in the register: A3..G#4 (57-68) at REGISTER 0, an octave a step */
    int root_note = 60 + c->root - (c->root > 8 ? 12 : 0) + 12 * (s->p[P_REGISTER] - 2);
    int base = scale_note(key, scale, k0), below = (c->root - base + 24) % 12;
    int note = scale_note(key, scale, k0 + s->ph.pos[i]) + (root_note - below - base);
    if (s->ph.ct[i]) {
        int best = -1, bd = 99, up = s->ph.pos[i] >= prev_pos;
        for (int d = 0; d <= 6; d++)
            for (int sg = 0; sg < 2; sg++) {
                int x = note + ((sg ^ up) ? d : -d), pc = ((x - c->root) % 12 + 12) % 12, ok = 0;
                if (s->ph.ct[i] == 2) ok = pc == 0;
                else for (int t = 0; t < c->n; t++) if (c->iv[t] % 12 == pc) ok = 1;
                if (ok && d < bd) { bd = d; best = x; }
            }
        if (best >= 0) note = best;
    }
    while (note > 108) note -= 12;
    while (note < 24) note += 12;
    return note;
}

/* ------------------------------------------------------------------ output */

#define LATE_FRAMES ((long)LATE_MS * SR / 1000)

static void send(inst_t *s, int out, int n, int vel) {
    int ch = out & 15;
    unsigned char *pend = vel ? s->pend_on[ch] : s->pend_off[ch];
    long *at = vel ? s->on_at[ch] : s->off_at[ch];
    if (s->now - at[n] > LATE_FRAMES) pend[n] = 0;
    if (pend[n] < 255) pend[n]++;
    at[n] = s->now;
    seq_out_note(out >> 4, ch, n, vel);
}

static int echoed(inst_t *s, int ch, int n, int on) {
    unsigned char *pend = on ? s->pend_on[ch] : s->pend_off[ch];
    long *at = on ? s->on_at[ch] : s->off_at[ch];
    if (!pend[n] || s->now - at[n] > LATE_FRAMES) return 0;
    pend[n]--;
    return 1;
}

static void note_on(inst_t *s, int out, int n, int vel) {
    if (out >= 16) s->sent_chord++; else s->sent_mel++;
    if (s->ref[out][n]) send(s, out, n, 0);
    if (s->ref[out][n] < 255) s->ref[out][n]++;
    send(s, out, n, vel);
    if (s->p[P_SOUND]) synth_note(&s->synth, n, vel);
}

static void note_off(inst_t *s, int out, int n) {
    if (s->ref[out][n] && --s->ref[out][n] == 0) {
        send(s, out, n, 0);
        synth_note(&s->synth, n, 0);
    }
}

static void mel_stop(inst_t *s) {
    if (s->mel_note >= 0) note_off(s, s->mel_ch, s->mel_note);
    s->mel_note = -1;
}

static void chord_stop(inst_t *s) {
    for (int i = 0; i < s->chord_n; i++) note_off(s, s->chord_note[i] >> 8, s->chord_note[i] & 127);
    s->chord_n = 0;
}

/* a chord change: a melody note still sounding ends unless it is a tone of the new chord (no held clash) */
static void mel_follow(inst_t *s) {
    if (s->mel_note < 0) return;
    if (s->slot >= 0) {
        chord_t c;
        slot_chord(s, s->slot, &c);
        int pc = ((s->mel_note - c.root) % 12 + 12) % 12;
        for (int t = 0; t < c.n; t++) if (c.iv[t] % 12 == pc) return;
    }
    mel_stop(s);
}

/* CHORD OUT: the chord picked, voiced close around CHORD OCTAVE and led from the last one, on Chord Out */
static void chord_start(inst_t *s) {
    chord_stop(s);
    if (!s->p[P_CHORD_OUT] || s->slot < 0) return;
    chord_t c;
    slot_chord(s, s->slot, &c);
    if (c.n <= 0) return;
    voice_opts_t o = {VOICE_CLOSE, 0, s->p[P_CHORD_OCT] - 2, 0, 1};
    voicing_t v;
    voice_chord(&c, &o, &s->prev_chord, &v);
    s->prev_chord = v;
    int out = 16 + clampi(s->p[P_CHORD_CH], 1, 16) - 1, vel = clampi(s->p[P_VELOCITY] * 4 / 5, 1, 127);
    for (int i = 0; i < v.n && s->chord_n < MAX_VOICE; i++) {
        int n = v.note[i];
        for (int t = 0; t < 4 && s->held_in[n]; t++) n += (t & 1) ? -24 : 12;   /* never a held pad's number */
        if (n < 0 || n > 127 || s->held_in[n]) continue;
        note_on(s, out, n, vel);
        s->chord_note[s->chord_n++] = out << 8 | n;
    }
}

/* ------------------------------------------------------------------ the screen's roll */

static void bump(inst_t *s) { atomic_fetch_add(&s->display_rev, 1); }

/* one bar of the phrase as 16 columns: the note's height in the range (1..24), held 16ths at the same height
 * dimmed (25..48), rests 0 */
static void update_roll(inst_t *s, int bar) {
    int half = range_steps(s->p[P_RANGE]) / 2, roll[ROLL_N], h = 0;
    int n = s->ph.n > 0 ? s->ph.n : 16;
    bar = clampi(bar, 0, n / 16 - 1);
    /* a note held over the bar line: find what sounds at the bar's start */
    int left = 0;
    for (int j = 16 * bar - 1, back = 1; j >= 0 && back <= 16; j--, back++)
        if (s->ph.len[j]) { if (s->ph.len[j] > back) { left = s->ph.len[j] - back; h = clampi(1 + (s->ph.pos[j] + half) * (ROLL_TOP - 1) / (2 * half), 1, ROLL_TOP); } break; }
    for (int i = 0; i < ROLL_N; i++) {
        int k = 16 * bar + i;
        if (s->ph.len[k]) {
            h = clampi(1 + (s->ph.pos[k] + half) * (ROLL_TOP - 1) / (2 * half), 1, ROLL_TOP);
            roll[i] = h;
            left = (int)(s->ph.len[k] * (s->p[P_GATE] / 100.0f) + 0.5f) - 1;
        } else if (left > 0) { roll[i] = ROLL_TOP + h; left--; }
        else roll[i] = 0;
    }
    int moved = bar != s->roll_bar;
    for (int i = 0; i < ROLL_N; i++) if (roll[i] != s->roll[i]) { s->roll[i] = roll[i]; moved = 1; }
    s->roll_bar = bar;
    if (moved) bump(s);
}

static void set_head(inst_t *s, int head) {
    if (head != s->head) { s->head = head; bump(s); }
}

/* ------------------------------------------------------------------ stepping */

static void regen(inst_t *s) {
    gen_phrase(s, &s->ph);
    s->dirty = 0;
    if (s->view >= s->ph.n / 16) s->view = -1;
    update_roll(s, s->view >= 0 ? s->view : s->roll_bar);
}

static double step_time(const inst_t *s, long k) {
    double t = k / 4.0, sw = (s->p[P_SWING] - 50) / 50.0;   /* 0..0.5 of a 16th (an 8th on the 1/8 grid) */
    if (s->p[P_GRID] == 0) { if ((k & 3) == 2) t += sw * 0.5; }
    else if (k & 1) t += sw * 0.25;
    return t;
}

/* PROGRESSION: the chord for 16th k, from its bar (bar 1 = the song's first bar, or where the free clock started) */
static int prog_slot(const inst_t *s, long k, int *bar) {
    int len = clampi(s->p[P_PROG_LEN], 1, 8);
    long q = k - s->k_base;
    int b = (int)(((q >= 0 ? q / 16 : -((-q + 15) / 16)) % len + len) % len);
    if (bar) *bar = b;
    return s->p[P_PROG1 + b] - 1;
}

/* the chord loop's bar for 16th k (0..LOOP LENGTH-1) */
static int loop_bar(const inst_t *s, long k) {
    int L = clampi(s->p[P_LOOP_LEN], 1, 8);
    long q = k - s->k_base, b = q >= 0 ? q / 16 : -((-q + 15) / 16);
    return (int)((b % L + L) % L);
}

static void play_step(inst_t *s, long k) {
    if (s->dirty) regen(s);
    if (s->p[P_PROG] && s->running) {
        int slot = prog_slot(s, k, &s->prog_bar);
        if (slot != s->slot) {
            s->slot = slot;
            if (slot >= 0) chord_start(s);
            else chord_stop(s);
            mel_follow(s);
        }
    }
    int n = s->ph.n, i = (int)(((k - s->k_base) % n + n) % n);
    s->step = i;
    /* the chord loop's bars (BARS, LOOP LENGTH): counted from the same start as the phrase, but their own length */
    int L = clampi(s->p[P_LOOP_LEN], 1, 8), cb = loop_bar(s, k), in_bar = (int)(((k - s->k_base) % 16 + 16) % 16);
    if (cb != s->cbar) { s->cbar = cb; bump(s); }
    (void)L;
    if (cb == 0 && in_bar == 0 && s->lane[0] != -2) { memcpy(s->lane_done, s->lane, sizeof s->lane); s->lane_done_ok = 1; }   /* round */
    /* LOOP: a pad pressed in the last beat of the bar before is this bar's chord, from its first 16th */
    if (in_bar == 0 && s->pending >= 0) {
        int was = s->slot;
        s->slot = s->last_slot = s->pending;
        s->pending = -1;
        s->pad_k = k;
        if (s->slot != was || !s->chord_n) chord_start(s);
        if (s->slot != was) mel_follow(s);
    }
    /* LOOP: a bar starting with no pad pressed for it plays the chord it had last time round (a REST stays a rest) */
    if (in_bar == 0 && s->p[P_HOLD] == HOLD_LOOP && !s->p[P_PROG] && s->running && s->lane_done_ok &&
        s->pad_k < k - 2) {
        int want = s->lane_done[cb];
        if (want != -2 && want != s->slot) {
            s->slot = want;
            if (want >= 0) chord_start(s); else chord_stop(s);
            mel_follow(s);
        }
    }
    if (in_bar < 4) {   /* BARS: the chord this bar plays against (a pad pressed late in its first beat too) */
        int was = s->lane[cb];
        s->lane[cb] = s->slot >= 0 && s->running ? s->slot : -1;
        if (was != s->lane[cb]) bump(s);
    }
    if (!s->running) { set_head(s, -1); return; }   /* stopped (pad 16) while the sequencer plays: bars count as rests */
    update_roll(s, s->view >= 0 ? s->view : i / 16);
    set_head(s, i % 16);
    if (s->slot < 0 || !s->ph.len[i]) return;
    mel_stop(s);
    if (s->p[P_MUTE]) return;
    chord_t c;
    slot_chord(s, s->slot, &c);
    if (c.n <= 0) return;
    int prev_pos = 0;
    for (int j = 1; j <= n; j++) { int q = (i - j + n) % n; if (s->ph.len[q]) { prev_pos = s->ph.pos[q]; break; } }
    int note = pitch_of(s, &c, i, prev_pos);
    for (int t = 0; t < 4 && s->held_in[note]; t++) note += (t & 1) ? -24 : 12;   /* off a held pad's number */
    if (s->held_in[note]) return;
    int out = clampi(s->p[P_CHANNEL], 1, 16) - 1;
    note_on(s, out, note, s->ph.vel[i]);
    s->mel_note = note;
    s->mel_ch = out;
    s->mel_off = step_time(s, k) + s->ph.len[i] * 0.25 * (s->p[P_GATE] / 100.0);
    s->last_pitch = note;
}

/* send what falls in [start, end) of the beat clock */
static void span(inst_t *s, double start, double end) {
    if (s->mel_note >= 0 && s->mel_off < end) mel_stop(s);
    if (!s->running && !s->playing) return;   /* (playing but stopped by STOP: the bars still move, as rests) */
    for (int guard = 0; guard < 64; guard++) {
        double t = step_time(s, s->k_next);
        if (t >= end) break;
        if (t >= start - 1e-9) play_step(s, s->k_next);
        s->k_next++;
    }
    if (s->mel_note >= 0 && s->mel_off < end) mel_stop(s);
}

static void anchor(inst_t *s, double at) {
    s->sent_to = at;
    s->k_next = (long)ceil(at * 4.0 - 1e-6);
    if (step_time(s, s->k_next - 1) >= at) s->k_next--;   /* a swung 16th that still lies ahead */
}

/* the free clock: stopped transport, a pad pressed */
static void free_start(inst_t *s) {
    s->free_clock = 1;
    s->running = 1;
    s->free_pos = -0.002;
    s->k_base = 0;
    anchor(s, s->free_pos);
    s->pad_k = s->resuming ? -1000000 : s->k_next;   /* (a new clock: a pad's time from the old one means nothing) */
}

static void stop_all(inst_t *s) {
    mel_stop(s);
    s->running = s->playing && (s->p[P_PROG] ? !s->prog_stopped : s->slot >= 0);
    if (!s->playing) s->free_clock = 0;
    set_head(s, -1);
}

__attribute__((format(printf, 2, 0))) static void hist_add(inst_t *s, const char *fmt, int a, int b) {
    snprintf(s->hist[s->hist_n % 6], sizeof s->hist[0], fmt, a, b);
    s->hist_n++;
    bump(s);
}

static void release_chord(inst_t *s);

static void song_pos_(inst_t *s, double ppq, double bpm, int playing, int frames);
static void song_pos(void *inst, double ppq, double bpm, int playing, int frames) {
    inst_t *s = inst;
    song_pos_(s, ppq, bpm, playing, frames);
    s->pad_fresh = 0;
}

static void song_pos_(inst_t *s, double ppq, double bpm, int playing, int frames) {
    s->song = 1;
    if (bpm > 0) s->bpm = (float)bpm;
    double blk = frames * (s->bpm > 0 ? s->bpm : 120.0) / 60.0 / SR;
    if (playing && ppq >= 0) {
        if (!s->playing) {                          /* Start: the 16th at or after the playhead is the next */
            hist_add(s, "PLAY", 0, 0);
            mel_stop(s);
            s->playing = 1;
            s->free_clock = 0;
            s->prog_stopped = 0;
            s->k_base = 0;
            anchor(s, ppq - 0.002);
            s->pad_k = s->pad_fresh ? s->k_next : -1000000;   /* a pad with the Start (a recorded one) counts for its bar */
            if (!s->p[P_PROG] && s->slot < 0 && s->last_slot >= 0) { s->slot = s->last_slot; chord_start(s); }   /* PLAY: go on */
        } else if (fabs(ppq - s->sent_to) > 1.0) {  /* a loop or a locate */
            mel_stop(s);
            anchor(s, ppq < s->sent_to ? ppq : ppq - 0.002);
        }
        s->running = s->p[P_PROG] ? !s->prog_stopped : s->slot >= 0;
        double end = ppq + blk;
        if (end > s->sent_to) { span(s, s->sent_to, end); s->sent_to = end; }
        return;
    }
    if (s->playing) {                               /* Stop */
        hist_add(s, "STOP", 0, 0);
        s->playing = 0;
        s->free_clock = 0;
        s->running = 0;
        mel_stop(s);
        if (s->p[P_PROG]) { s->slot = -1; chord_stop(s); s->prog_bar = -1; }
        set_head(s, -1);
    }
    /* stopped, the free clock running: MPC's STOP button moves the playhead back (to the start, or where play began),
     * and a locate moves it: either stops the melody, as pad 16 does */
    if (ppq >= 0 && s->idle_ppq >= 0 && fabs(ppq - s->idle_ppq) > 0.01) {
        hist_add(s, "LOC", 0, 0);
        if (s->free_clock && s->running) release_chord(s);
    }
    s->idle_ppq = ppq;
    if (s->free_clock && s->running) {
        double end = s->free_pos + blk;
        span(s, s->sent_to, end);
        s->sent_to = s->free_pos = end;
    }
}

/* ------------------------------------------------------------------ input */

static void pick_chord(inst_t *s, int slot) {
    if (s->p[P_PROG]) {   /* the progression picks the chords: a pad only starts it (again) */
        s->prog_stopped = 0;
        if (s->playing) s->running = 1;
        else if (!s->free_clock) free_start(s);
        return;
    }
    /* LOOP, playing: a pad in the last beat of a bar is meant for the next one (a player hits it a little early): it
     * waits for the bar line, and goes in the loop there */
    if (s->p[P_HOLD] == HOLD_LOOP && s->running && !s->resuming && s->step >= 0) {
        long q = s->k_next - s->k_base;
        int in_bar = (int)((q % 16 + 16) % 16);
        if (in_bar >= 12) {
            long next = s->k_next + (16 - in_bar);
            int cb = loop_bar(s, next);
            s->pending = slot;
            s->pad_fresh = 1;
            if (s->lane[cb] != slot) { s->lane[cb] = slot; bump(s); }
            return;
        }
    }
    s->pending = -1;
    int changed = slot != s->slot;
    s->slot = slot;
    s->last_slot = slot;
    if (!s->resuming) { s->pad_k = s->k_next; s->pad_fresh = 1; }   /* LOOP: the coming bar plays this chord, keeps it */
    if (s->running && !s->resuming) {   /* this bar of the loop now has this chord */
        int cb = loop_bar(s, s->k_next);
        if (s->lane[cb] != slot) { s->lane[cb] = slot; bump(s); }
    }
    if (changed || !s->chord_n) chord_start(s);
    if (changed) mel_follow(s);
    if (s->playing) s->running = 1;
    else if (!s->free_clock) {
        if (!s->resuming) {   /* sequencer stopped, a chord pad starts the clock: a new take, the old loop goes */
            for (int b = 0; b < 8; b++) s->lane[b] = -2;
            s->lane_done_ok = 0;
        }
        free_start(s);
    }
}

static void release_chord(inst_t *s) {
    s->pending = -1;
    if (s->p[P_PROG]) { s->prog_stopped = 1; s->prog_bar = -1; }
    s->slot = -1;
    chord_stop(s);
    stop_all(s);
}

static void new_seed(inst_t *s, int a) {
    s->rng = mix_seed(s->rng, (unsigned)s->now);
    s->p[P_PREV + a] = s->p[P_SEED + a];
    s->p[P_SEED + a] = (int)(s->rng % 1000000u);
    s->p[P_VAR + a] = 0;
    memset(s->edit[a], 0, sizeof s->edit[a]);   /* a new phrase: the old one's edits go */
    s->dirty = 1;
}

static int has_edits(const inst_t *s, int a) {
    for (int i = 0; i < MAX_STEPS; i++) if (s->edit[a][i]) return 1;
    return 0;
}

static void action(inst_t *s, int act) {
    int a = clampi(s->p[P_PHRASE], 0, 3);
    switch (act) {
    case TAP_GENERATE: new_seed(s, a); break;
    case TAP_VARY: s->p[P_VAR + a] = s->p[P_VAR + a] % 999 + 1; s->dirty = 1; break;
    case TAP_BACK:   /* the roll's edits first, then the phrase before the last GENERATE */
        if (has_edits(s, a)) { memset(s->edit[a], 0, sizeof s->edit[a]); s->dirty = 1; break; }
        if (s->p[P_PREV + a] >= 0) { int t = s->p[P_SEED + a]; s->p[P_SEED + a] = s->p[P_PREV + a]; s->p[P_PREV + a] = t; s->p[P_VAR + a] = 0; s->dirty = 1; }
        break;
    case TAP_STOP:   /* STOP / START: stops it, or starts it again with the last chord (the progression from bar 1) */
        if (s->running) release_chord(s);
        else { s->resuming = 1; pick_chord(s, s->last_slot >= 0 ? s->last_slot : 0); s->resuming = 0; }
        break;
    case TAP_CLEAR:   /* start over: stopped, no chord, BARS empty, PROGRESSION off and all REST, no roll edits */
        release_chord(s);
        s->last_slot = -1;
        for (int b = 0; b < 8; b++) { s->lane[b] = -2; s->p[P_PROG1 + b] = 0; s->pend_report[P_PROG1 + b] = 1; }
        s->lane_done_ok = 0;
        if (s->p[P_PROG]) { s->p[P_PROG] = 0; s->prog_stopped = 0; s->pend_report[P_PROG] = 1; }
        memset(s->edit, 0, sizeof s->edit);
        s->view = -1;
        s->dirty = 1;
        bump(s);
        break;
    case TAP_KEEP: {   /* BARS -> PROGRESSION: the chords the bars played become the progression, and it is on */
        int bars = clampi(s->p[P_LOOP_LEN], 1, 8), prev = 0;
        const int *lane = s->lane_done_ok ? s->lane_done : s->lane;   /* the last whole time round, if there was one */
        for (int b = 0; b < bars; b++) {
            int v = lane[b] == -2 ? prev : lane[b] + 1;   /* a bar not heard yet keeps the one before */
            s->p[P_PROG1 + b] = v; prev = v;
            s->pend_report[P_PROG1 + b] = 1;
        }
        s->p[P_PROG_LEN] = bars; s->pend_report[P_PROG_LEN] = 1;
        if (!s->p[P_PROG]) {
            int was_running = s->running;
            mel_stop(s); chord_stop(s); s->slot = -1; s->prog_bar = -1; s->prog_stopped = !was_running;
            s->p[P_PROG] = 1; s->pend_report[P_PROG] = 1;
            if (!s->playing && was_running) { s->free_clock = 0; free_start(s); }   /* stopped, playing: on, from bar 1 */
        }
        bump(s);
        break;
    }
    default:
        if (act >= TAP_PHRASE0 && act < TAP_PHRASE0 + 4) { s->p[P_PHRASE] = act - TAP_PHRASE0; s->dirty = 1; s->pend_report[P_PHRASE] = 1; }
    }
    if (s->dirty) { regen(s); bump(s); }
}

static void panic(inst_t *s) {
    s->slot = -1;
    s->held_pads = 0;
    memset(s->held_in, 0, sizeof s->held_in);
    s->running = 0;
    s->free_clock = 0;
    s->mel_note = -1;
    s->chord_n = 0;
    synth_all_off(&s->synth);
    for (int o = 0; o < 32; o++)
        for (int n = 0; n < 128; n++)
            if (s->ref[o][n]) { s->ref[o][n] = 0; send(s, o, n, 0); }
    set_head(s, -1);
}

/* which pad (0-15) a note is: the learned notes if LEARN was used, else chromatic from PAD 1 NOTE; -1 none */
static int pad_of(const inst_t *s, int note) {
    if (s->p[P_LEARN1] >= 0) {
        for (int i = 0; i < 16; i++) if (s->p[P_LEARN1 + i] == note) return i;
        return -1;
    }
    int d = note - s->p[P_PAD_BASE];
    return d >= 0 && d < 16 ? d : -1;
}

/* LEARN: tap the pads 1, 2, 3... in order; each one's note is kept. LEARN again ends early (pads not tapped do
 * nothing). Works with any pad layout (a Pad Perform scale, a custom note map). */
static void learn_tap(inst_t *s) {
    if (s->learning < 0) { s->learning = 0; bump(s); return; }
    s->learning = -1;   /* ended early: what was tapped is kept (nothing tapped: the map as it was) */
    bump(s);
}

static void learn_note(inst_t *s, int note) {
    if (s->learning == 0) for (int i = 0; i < 16; i++) s->p[P_LEARN1 + i] = -1;   /* a new map */
    for (int i = 0; i < s->learning; i++) if (s->p[P_LEARN1 + i] == note) return;   /* the same pad twice */
    s->p[P_LEARN1 + s->learning] = note;
    if (++s->learning >= 16) s->learning = -1;
    bump(s);
}

static void midi(void *inst, const uint8_t *msg, int len) {
    inst_t *s = inst;
    if (len < 3) return;
    int st = msg[0] & 0xf0, ch = msg[0] & 15, note = msg[1] & 127, vel = msg[2] & 127;
    if (st == 0xb0) hist_add(s, "CC%d", note, 0);
    else if (st != 0x90 && st != 0x80) hist_add(s, "%02X", msg[0], 0);
    if (st == 0xb0 && (note == 123 || note == 120)) { panic(s); return; }
    if (st != 0x90 && st != 0x80) return;
    int on = st == 0x90 && vel > 0;
    if (echoed(s, ch, note, on)) { if (on) hist_add(s, "~%d", note, 0); return; }   /* our own notes, back again */
    s->held_in[note] = (unsigned char)on;
    if (s->learning >= 0) { if (on) learn_note(s, note); return; }
    int d = pad_of(s, note);
    if (on) {
        s->last_in = note; s->last_pad = d;
        if (d >= 0) hist_add(s, "%d>P%d", note, d + 1);
        else hist_add(s, "%d>-", note, 0);
        if (ch) { char *h = s->hist[(s->hist_n - 1) % 6]; size_t l = strlen(h); snprintf(h + l, sizeof s->hist[0] - l, "/%d", ch + 1); }
    }
    if (d < 0) return;
    if (d < NUM_SLOTS) {
        if (on) {
            s->held_pads |= 1u << d;
            /* sequencer stopped, LATCH: the lit chord's pad again stops it (MPC's STOP button sends a plugin nothing
             * while stopped: seen on a Live III, 2026-12-02). Playing, a repeat keeps the chord, as recorded pads do. */
            if (!s->playing && s->free_clock && s->running && s->p[P_HOLD] == HOLD_LATCH &&
                (s->p[P_PROG] ? 1 : d == s->slot)) { release_chord(s); return; }
            pick_chord(s, d);
        }
        else {
            s->held_pads &= ~(1u << d);
            if (s->p[P_HOLD] == HOLD_HELD) {
                if (!s->held_pads) release_chord(s);
                else if (d == s->slot) { int k = 0; while (!(s->held_pads & (1u << k))) k++; pick_chord(s, k); }
            }
        }
        return;
    }
    if (!on) return;
    if (d < 12) action(s, TAP_PHRASE0 + d - 8);
    else if (d == 12) action(s, TAP_GENERATE);
    else if (d == 13) action(s, TAP_VARY);
    else if (d == 14) { s->p[P_MUTE] ^= 1; if (s->p[P_MUTE]) mel_stop(s); s->pend_report[P_MUTE] = 1; bump(s); }
    else action(s, TAP_STOP);
}

/* ------------------------------------------------------------------ lifecycle, render */

static void *create(const char *dir) {
    (void)dir;
    inst_t *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    for (int i = 0; i < NUM_P; i++) s->p[i] = PDEF[i].def;
    s->port_ok = seq_out_acquire();
    s->slot = -1;
    s->mel_note = -1;
    s->step = -1;
    s->head = -1;
    s->prog_bar = -1;
    s->learning = -1;
    s->last_in = s->last_pad = -1;
    s->idle_ppq = -1;
    s->view = -1;
    s->cbar = -1;
    s->last_slot = -1;
    s->pad_k = -1000000;
    s->pending = -1;
    for (int b = 0; b < 8; b++) s->lane[b] = -2;
    s->bpm = 120;
    s->rng = 0x6d2b79f5u;
    s->lim = 1.0f;
    synth_reset(&s->synth);
    regen(s);
    return s;
}

static void destroy(void *inst) {
    inst_t *s = inst;
    panic(s);
    seq_out_release();
    free(s);
}

static void render(void *inst, int16_t *out, int frames) {
    inst_t *s = inst;
    unsigned taps = atomic_exchange(&s->taps, 0);
    if (taps & (1u << TAP_PANIC)) panic(s);
    if (taps & (1u << TAP_LEARN)) learn_tap(s);
    if (taps & (1u << TAP_KEEP)) action(s, TAP_KEEP);
    if (taps & (1u << TAP_CLEAR)) action(s, TAP_CLEAR);
    for (int a = 0; a < TAP_CHORD0; a++) if (a != TAP_PANIC && (taps & (1u << a))) action(s, a);
    for (int c = 0; c < NUM_SLOTS; c++)
        if (taps & (1u << (TAP_CHORD0 + c))) {
            if (s->slot == c && s->p[P_HOLD] == HOLD_LATCH && s->running) release_chord(s);   /* a lit tile tapped again stops */
            else pick_chord(s, c);
        }
    if (!s->song) song_pos(s, -1, 0, 0, frames);   /* no host position (tests, other hosts): the free clock */
    s->song = 0;
    s->now += frames;
    memset(out, 0, (size_t)frames * 2 * sizeof *out);
    if (!s->p[P_SOUND]) { synth_all_off(&s->synth); return; }
    for (int done = 0; done < frames;) {
        int n = frames - done > 128 ? 128 : frames - done;
        memset(s->mix, 0, sizeof s->mix);
        synth_render(&s->synth, s->mix, n, s->p[P_LEVEL] / 100.0f);
        for (int f = 0; f < n; f++) {
            float l = s->mix[2 * f], r = s->mix[2 * f + 1], a = fabsf(l) > fabsf(r) ? fabsf(l) : fabsf(r);
            s->lim += (1.0f - s->lim) * 0.0002f;
            if (a * s->lim > 0.89f) s->lim = 0.89f / a;
            l *= s->lim; r *= s->lim;
            out[2 * (done + f)] = (int16_t)lrintf((l > 1 ? 1 : l < -1 ? -1 : l) * 32767.0f);
            out[2 * (done + f) + 1] = (int16_t)lrintf((r > 1 ? 1 : r < -1 ? -1 : r) * 32767.0f);
        }
        done += n;
    }
}

/* ------------------------------------------------------------------ params */

static int find_param(const char *key) {
    for (int i = 0; i < NUM_P; i++) if (!strcmp(PDEF[i].key, key)) return i;
    return -1;
}

static int indexed(const char *key, const char *prefix, int n) {   /* "chord_3" -> 2 */
    size_t l = strlen(prefix);
    if (strncmp(key, prefix, l)) return -1;
    char *end;
    long v = strtol(key + l, &end, 10);
    return *end || v < 1 || v > n ? -1 : (int)v - 1;
}

/* what changing p reshapes: the phrase, or nothing */
static int shapes_phrase(int i) {
    return (i >= P_LENGTH && i <= P_PREV + 3) || i == P_REGISTER;
}

static void load_state(inst_t *s, const char *st);

static void set_param(void *inst, const char *key, const char *val) {
    inst_t *s = inst;
    int i = find_param(key), k;
    if (i >= 0) {
        int v = clampi((int)lround(atof(val)), PDEF[i].min, i == P_SET ? NUM_CHORD_SETS - 1 : PDEF[i].max);
        if (v == s->p[i]) return;
        int was_len = s->p[P_LENGTH];
        s->p[i] = v;
        if (shapes_phrase(i)) { s->dirty = 1; regen(s); }
        if (i == P_LENGTH && v != was_len) bump(s);
        if (i == P_LOOP_LEN) { for (int b = 0; b < 8; b++) s->lane[b] = -2; s->lane_done_ok = 0; bump(s); }   /* a new loop */
        if (i == P_MUTE && v) mel_stop(s);
        if (i == P_SET || i == P_CHORD_OUT || i == P_CHORD_CH || i == P_CHORD_OCT || i == P_SOURCE || i == P_KEY || i == P_SCALE || i == P_EXT ||
            (i >= P_CROOT && i < P_CQUAL + NUM_SLOTS)) {
            if (s->chord_n || (i == P_CHORD_OUT && v)) chord_start(s);
            bump(s);
        }
        if (i == P_SOUND && !v) synth_all_off(&s->synth);
        if (i == P_PROG) {   /* on: the progression takes over from the next 16th; off: back to the pads, stopped */
            mel_stop(s); chord_stop(s); s->slot = -1; s->prog_bar = -1; s->prog_stopped = 0;
            s->running = 0; s->free_clock = 0; set_head(s, -1);
        }
        if (i >= P_PROG_LEN && i < P_PROG1 + 8) bump(s);
        if (i == P_PAD_BASE) { for (int q = 0; q < 16; q++) s->p[P_LEARN1 + q] = -1; s->learning = -1; bump(s); }   /* chromatic again */
        return;
    }
    if ((k = indexed(key, "chord_", NUM_SLOTS)) >= 0) { if (atof(val) > 0.5) atomic_fetch_or(&s->taps, 1u << (TAP_CHORD0 + k)); if (s->p[P_SOURCE] == SRC_CUSTOM) s->p[P_EDIT] = k; return; }
    if ((k = indexed(key, "phr_", 4)) >= 0) { if (atof(val) > 0.5) atomic_fetch_or(&s->taps, 1u << (TAP_PHRASE0 + k)); return; }
    if ((k = indexed(key, "roll_", ROLL_N)) >= 0) {   /* a finger on the roll: that 16th's note goes to its height */
        int bars = s->ph.n / 16, bar = s->view >= 0 ? s->view : clampi(s->roll_bar, 0, bars - 1);
        s->view = bar;   /* the roll holds this bar while you edit it (a BARS tap lets it follow again) */
        int a = clampi(s->p[P_PHRASE], 0, 3), step = 16 * bar + k;
        int half = range_steps(s->p[P_RANGE]) / 2, h = (int)lrintf((float)atof(val) / 2.0f);   /* 0..48 -> 0..24 */
        int code = h <= 0 ? 1 : 64 + clampi((int)lrintf((h - 1) * 2.0f * half / (ROLL_TOP - 1)) - half, -half, half);
        if (s->edit[a][step] != code) { s->edit[a][step] = (signed char)code; regen(s); }
        s->roll_touched |= 1u << k;   /* the host's copy of the column follows the finger: put it back */
        bump(s);
        return;
    }
    if ((k = indexed(key, "lane_", 8)) >= 0) {   /* a BARS tap: the roll holds the phrase bar playing in that loop bar */
        if (atof(val) > 0.5 && k < s->p[P_LOOP_LEN]) {
            int pb = k % (s->ph.n / 16);
            s->view = s->view == pb ? -1 : pb;
            update_roll(s, s->view >= 0 ? s->view : s->roll_bar);
            bump(s);
        }
        return;
    }
    if (!strcmp(key, "generate")) { if (atof(val) > 0.5) atomic_fetch_or(&s->taps, 1u << TAP_GENERATE); return; }
    if (!strcmp(key, "vary")) { if (atof(val) > 0.5) atomic_fetch_or(&s->taps, 1u << TAP_VARY); return; }
    if (!strcmp(key, "back")) { if (atof(val) > 0.5) atomic_fetch_or(&s->taps, 1u << TAP_BACK); return; }
    if (!strcmp(key, "stop")) { if (atof(val) > 0.5) atomic_fetch_or(&s->taps, 1u << TAP_STOP); return; }
    if (!strcmp(key, "keep")) { if (atof(val) > 0.5) atomic_fetch_or(&s->taps, 1u << TAP_KEEP); return; }
    if (!strcmp(key, "clear")) { if (atof(val) > 0.5) atomic_fetch_or(&s->taps, 1u << TAP_CLEAR); return; }
    if (!strcmp(key, "learn")) { if (atof(val) > 0.5) atomic_fetch_or(&s->taps, 1u << TAP_LEARN); return; }
    if (!strcmp(key, "panic")) { if (atof(val) > 0.5) atomic_fetch_or(&s->taps, 1u << TAP_PANIC); return; }
    if (!strcmp(key, "edit_root")) { s->p[P_CROOT + s->p[P_EDIT]] = clampi((int)lround(atof(val)), 0, 11); if (s->chord_n) chord_start(s); bump(s); return; }
    if (!strcmp(key, "edit_qual")) { s->p[P_CQUAL + s->p[P_EDIT]] = clampi((int)lround(atof(val)), 0, quality_count() - 1); if (s->chord_n) chord_start(s); bump(s); return; }
    if (!strcmp(key, "lfo_bpm")) { float b = (float)atof(val); if (b >= 20 && b <= 400) s->bpm = b; return; }
    if (!strcmp(key, "state")) load_state(s, val);
}

static void load_state(inst_t *s, const char *st) {
    static char buf[8192];
    char *save = NULL;
    snprintf(buf, sizeof buf, "%s", st);
    int old = strstr(st, "source=") && !strstr(st, ";set=") && strncmp(st, "set=", 4);   /* saved before SET existed */
    if (strstr(st, "seed_a=")) memset(s->edit, 0, sizeof s->edit);   /* a whole state (a project): its edits, or none */
    for (char *kv = strtok_r(buf, ";", &save); kv; kv = strtok_r(NULL, ";", &save)) {
        char *eq = strchr(kv, '=');
        if (!eq) continue;
        *eq = 0;
        int i = find_param(kv);
        if (i >= 0) s->p[i] = clampi(atoi(eq + 1), PDEF[i].min, PDEF[i].max);
        else if (!strncmp(kv, "ed_", 3) && kv[3] >= 'a' && kv[3] <= 'd' && !kv[4]) {   /* "ed_b=....-..F.": the roll's edits */
            const char *e = eq + 1;
            for (int q = 0; q < MAX_STEPS && e[q]; q++)
                s->edit[kv[3] - 'a'][q] = (signed char)(e[q] == '-' ? 1 : e[q] >= 'A' && e[q] <= 'A' + 28 ? 64 + e[q] - 'A' - 14 : 0);
        }
    }
    if (old && s->p[P_SOURCE] == 1) s->p[P_SOURCE] = SRC_CUSTOM;   /* 1 was CUSTOM then */
    regen(s);
    bump(s);
}

static const char *const CONTOURS[NUM_CONTOURS] = {"FREE", "RISE", "FALL", "ARCH", "DIP", "WAVE"};

static int get_param(void *inst, const char *key, char *buf, int len) {
    inst_t *s = inst;
    int i = find_param(key), k;
    if (i >= 0) return snprintf(buf, len, "%d", s->p[i]) + 1;
    if ((k = indexed(key, "roll_", ROLL_N)) >= 0) return snprintf(buf, len, "%d", s->roll[k]) + 1;
    if ((k = indexed(key, "head_", ROLL_N)) >= 0) return snprintf(buf, len, "%d", s->head == k) + 1;
    if (!strcmp(key, "display_rev")) return snprintf(buf, len, "%d", atomic_load(&s->display_rev)) + 1;
    {   /* tiles: "chord_3" "3  Em7", "chord_3_on" 1 while it is the chord */
        char tmp[24];
        size_t kl = strlen(key);
        if (kl > 3 && !strcmp(key + kl - 3, "_on") && kl - 3 < sizeof tmp) {
            memcpy(tmp, key, kl - 3); tmp[kl - 3] = 0;
            if ((k = indexed(tmp, "chord_", NUM_SLOTS)) >= 0) return snprintf(buf, len, "%d", s->slot == k) + 1;
            if ((k = indexed(tmp, "phr_", 4)) >= 0) return snprintf(buf, len, "%d", s->p[P_PHRASE] == k) + 1;
            if ((k = indexed(tmp, "lane_", 8)) >= 0) return snprintf(buf, len, "%d", (s->running || s->playing) && s->step >= 0 && s->cbar == k) + 1;
        }
    }
    if ((k = indexed(key, "chord_", NUM_SLOTS)) >= 0) {
        chord_t c;
        char nm[32];
        slot_chord(s, k, &c);
        chord_name(&c, flats(s), nm, sizeof nm);
        return snprintf(buf, len, "%d  %s%s", k + 1, nm, s->p[P_SOURCE] == SRC_CUSTOM && s->p[P_EDIT] == k ? "   < EDIT" : "") + 1;
    }
    if ((k = indexed(key, "phr_", 4)) >= 0)
        return snprintf(buf, len, "%c  #%d%s", 'A' + k, s->p[P_SEED + k], s->p[P_VAR + k] ? "'" : "") + 1;
    if (!strcmp(key, "edit_root")) return snprintf(buf, len, "%d", s->p[P_CROOT + s->p[P_EDIT]]) + 1;
    if (!strcmp(key, "edit_qual")) return snprintf(buf, len, "%d", s->p[P_CQUAL + s->p[P_EDIT]]) + 1;
    if (!strcmp(key, "edit_name")) return snprintf(buf, len, "PAD %d", s->p[P_EDIT] + 1) + 1;
    if (!strcmp(key, "edit_root_name")) return snprintf(buf, len, "%s", pc_name(s->p[P_CROOT + s->p[P_EDIT]], flats(s))) + 1;
    if (!strcmp(key, "edit_qual_name")) { const char *q = quality_name(s->p[P_CQUAL + s->p[P_EDIT]]); return snprintf(buf, len, "%s", q && *q ? q : "maj") + 1; }
    if (!strcmp(key, "chord_ch_name") || !strcmp(key, "channel_name") || !strcmp(key, "pad_base_name")) {
        if (key[1] == 'h' && key[5] == '_') return snprintf(buf, len, "%d", s->p[P_CHORD_CH]) + 1;
        if (key[1] == 'h') return snprintf(buf, len, "%d", s->p[P_CHANNEL]) + 1;
        static const char *const NM[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
        if (s->p[P_LEARN1] >= 0) { int n = 0; for (int q = 0; q < 16; q++) n += s->p[P_LEARN1 + q] >= 0; return snprintf(buf, len, "LEARNED (%d)", n) + 1; }
        return snprintf(buf, len, "%d (%s%d)", s->p[P_PAD_BASE], NM[s->p[P_PAD_BASE] % 12], s->p[P_PAD_BASE] / 12 - 2) + 1;
    }
    if (!strcmp(key, "pad_in")) {   /* LEARN's prompt, or what the last pad sent and which pad Melodist takes it for */
        static const char *const NM[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
        if (s->learning >= 0) return snprintf(buf, len, "LEARN: TAP PAD %d (LEARN AGAIN TO END)", s->learning + 1) + 1;
        if (!s->hist_n) return snprintf(buf, len, "TAP A PAD: ITS NOTE SHOWS HERE") + 1;
        if (s->hist_n) {   /* "IN: 24>P1  26>P2  CC123  STOP", newest last */
            /* the newest that fit the 47 characters MPC is given (PARAM_TEXT_MAX 48) */
            int from = s->hist_n, used = 3;
            while (from > 0 && s->hist_n - from < 6 && used + 2 + (int)strlen(s->hist[(from - 1) % 6]) <= 47)
                used += 2 + (int)strlen(s->hist[--from % 6]);
            int n = snprintf(buf, len, "IN:");
            for (int i = from; i < s->hist_n && n < len; i++) n += snprintf(buf + n, len - n, "  %s", s->hist[i % 6]);
            return n + 1;
        }
        char nm[24];
        snprintf(nm, sizeof nm, "%s%d", NM[s->last_in % 12], s->last_in / 12 - 2);
        if (s->last_pad < 0) return snprintf(buf, len, "IN: %d (%s) = NOT A PAD: USE LEARN", s->last_in, nm) + 1;
        return snprintf(buf, len, "IN: %d (%s) = PAD %d", s->last_in, nm, s->last_pad + 1) + 1;
    }
    if ((k = indexed(key, "prog_name_", 8)) >= 0) {   /* "6  Am7", "REST"; in brackets past LENGTH (not played) */
        int v = s->p[P_PROG1 + k];
        char nm[32] = "REST";
        if (v > 0) { chord_t c; slot_chord(s, v - 1, &c); chord_name(&c, flats(s), nm, sizeof nm); }
        char num[16] = "";
        if (v > 0) snprintf(num, sizeof num, "%d  ", v);
        if (k >= s->p[P_PROG_LEN]) return snprintf(buf, len, "(%s%s)", num, nm) + 1;   /* past LENGTH: not played */
        return snprintf(buf, len, "%s%s", num, nm) + 1;
    }
    if ((k = indexed(key, "lane_", 8)) >= 0) {   /* "Dm7": the chord bar k played against last time round ("2": not yet) */
        if (k >= s->p[P_LOOP_LEN]) return snprintf(buf, len, " ") + 1;
        if (s->lane[k] == -2) return snprintf(buf, len, "%d", k + 1) + 1;
        if (s->lane[k] < 0) return snprintf(buf, len, "REST") + 1;
        chord_t c; char nm[32];
        slot_chord(s, s->lane[k], &c); chord_name(&c, flats(s), nm, sizeof nm);
        return snprintf(buf, len, "%s", nm) + 1;
    }
    if ((k = indexed(key, "help_", 4)) >= 0) {   /* SETUP's routing help (ROUTING HELP on) */
        static const char *const HELP[4] = {
            "ROUTE BY PORT: A TRACK'S CHANNEL DOESN'T FILTER",
            "MELODY TRACK: MELODIST MIDI OUT, CHANNEL ANY",
            "CHORD TRACK: MELODIST CHORD OUT, CHANNEL ANY",
            "PREFS > MIDI: TRACK ON FOR BOTH, NOT ALL PORTS"};
        return snprintf(buf, len, "%s", HELP[k]) + 1;
    }
    if (!strcmp(key, "loop_len_name")) return snprintf(buf, len, "%d BAR%s", s->p[P_LOOP_LEN], s->p[P_LOOP_LEN] > 1 ? "S" : "") + 1;
    if (!strcmp(key, "run_name")) return snprintf(buf, len, "%s", s->running ? "STOP" : "START") + 1;
    if (!strcmp(key, "sent")) {   /* what Melodist has sent, per port and channel (SETUP) */
        if (s->p[P_CHORD_OUT])
            return snprintf(buf, len, "SENT  MELODY %ld CH %d%s  CHORDS %ld CH %d", s->sent_mel % 100000,
                            s->p[P_CHANNEL], s->p[P_MUTE] ? " MUTED" : "", s->sent_chord % 100000, s->p[P_CHORD_CH]) + 1;
        return snprintf(buf, len, "SENT  MELODY %ld CH %d%s  (NO CHORD OUT)", s->sent_mel % 100000, s->p[P_CHANNEL],
                        s->p[P_MUTE] ? " MUTED" : "") + 1;
    }
    if (!strcmp(key, "roll_title")) {
        int bars = s->ph.n / 16, shown = s->view >= 0 ? s->view : s->roll_bar;
        if (s->view >= 0) return snprintf(buf, len, "PHRASE BAR %d OF %d HELD: TAP AGAIN TO FOLLOW", shown + 1, bars) + 1;
        return snprintf(buf, len, "PHRASE BAR %d OF %d   DRAG A NOTE TO EDIT", shown + 1, bars) + 1;
    }
    if (!strcmp(key, "set_name")) return snprintf(buf, len, "%s", CHORD_SETS[clampi(s->p[P_SET], 0, NUM_CHORD_SETS - 1)].name) + 1;
    if (!strcmp(key, "prog_len_name")) return snprintf(buf, len, "%d BAR%s", s->p[P_PROG_LEN], s->p[P_PROG_LEN] > 1 ? "S" : "") + 1;
    if (!strcmp(key, "now")) {   /* "Am7  >  PHRASE B  >  BAR 2/4" */
        char nm[32] = "-";
        if (s->slot >= 0) { chord_t c; slot_chord(s, s->slot, &c); chord_name(&c, flats(s), nm, sizeof nm); }
        int bars = s->ph.n / 16;
        if (s->p[P_MUTE]) return snprintf(buf, len, "%s   MUTED   PHRASE %c", nm, 'A' + s->p[P_PHRASE]) + 1;
        if (s->p[P_PROG] && s->running && s->prog_bar >= 0)
            return snprintf(buf, len, "%s   PROG BAR %d/%d   PHRASE %c", s->slot >= 0 ? nm : "REST", s->prog_bar + 1,
                            s->p[P_PROG_LEN], 'A' + s->p[P_PHRASE]) + 1;
        if (s->p[P_PROG]) return snprintf(buf, len, "PROGRESSION: PLAY, OR A CHORD PAD   PHRASE %c", 'A' + s->p[P_PHRASE]) + 1;
        if (s->slot < 0 && s->last_in >= 0 && s->last_pad < 0)
            return snprintf(buf, len, "PAD NOTE %d IS NOT A PAD: SETUP > LEARN", s->last_in) + 1;
        if (s->slot < 0) return snprintf(buf, len, "PICK A CHORD (PADS 1-8)   PHRASE %c", 'A' + s->p[P_PHRASE]) + 1;
        if (s->pending >= 0) {   /* a pad hit in a bar's last beat: it starts on the bar line */
            chord_t c; char nx[32];
            slot_chord(s, s->pending, &c); chord_name(&c, flats(s), nx, sizeof nx);
            return snprintf(buf, len, "%s   NEXT: %s   PHRASE %c", nm, nx, 'A' + s->p[P_PHRASE]) + 1;
        }
        return snprintf(buf, len, "%s   PHRASE %c   BAR %d/%d%s", nm, 'A' + s->p[P_PHRASE], s->roll_bar + 1, bars,
                        s->playing ? "" : s->free_clock ? "   FREE" : "") + 1;
    }
    if (!strcmp(key, "status")) return snprintf(buf, len, "%s", seq_out_status()) + 1;
    if (!strcmp(key, "output")) {
        int ch = clampi(s->p[P_CHANNEL], 1, 16);
        if (!s->port_ok) return snprintf(buf, len, "%s", s->p[P_SOUND] ? "PREVIEW SYNTH ONLY (NO MIDI PORT)" : "SILENT: NO MIDI PORT") + 1;
        const char *co = s->p[P_CHORD_OUT] ? " + CHORD OUT" : "";
        if (s->p[P_MUTE]) return snprintf(buf, len, "MELODY MUTED (PAD 15)%s", co) + 1;
        return snprintf(buf, len, "%sMIDI OUT CH %d%s", s->p[P_SOUND] ? "SYNTH + " : "", ch, co) + 1;
    }
    if (!strcmp(key, "version")) return snprintf(buf, len, "VERSION %s", MEL_VERSION) + 1;
    if (!strcmp(key, "contour_name")) return snprintf(buf, len, "%s", CONTOURS[s->p[P_CONTOUR]]) + 1;
    if (!strcmp(key, "learn")) return snprintf(buf, len, "%d", s->learning >= 0) + 1;
    if (!strcmp(key, "generate") || !strcmp(key, "vary") || !strcmp(key, "back") || !strcmp(key, "stop") || !strcmp(key, "panic") || !strcmp(key, "keep") || !strcmp(key, "clear"))
        return snprintf(buf, len, "0") + 1;
    if (!strcmp(key, "state")) {
        int n = 0;
        for (int q = 0; q < NUM_P && n < len; q++) n += snprintf(buf + n, len - n, "%s=%d;", PDEF[q].key, s->p[q]);
        for (int a = 0; a < 4 && n < len; a++) {   /* the roll's edits: '.' as generated, '-' a rest, 'A'+14+p a note at p */
            if (!has_edits(s, a)) continue;
            n += snprintf(buf + n, len - n, "ed_%c=", 'a' + a);
            for (int q = 0; q < MAX_STEPS && n < len - 1; q++) {
                int e = s->edit[a][q];
                buf[n++] = (char)(e == 0 ? '.' : e == 1 ? '-' : 'A' + clampi(e - 64 + 14, 0, 28));
            }
            if (n < len - 1) buf[n++] = ';';
            buf[n < len ? n : len - 1] = 0;
        }
        return n < len ? n + 1 : 0;
    }
    return 0;
}

static const mpc_engine_t ENGINE = {create, destroy, midi, set_param, get_param, render, NULL, song_pos};
const mpc_engine_t *mpc_engine(void) { return &ENGINE; }

/* what the engine changed itself (MUTE from pad 15, the phrase from pads 9-12): the wrapper tells the host, so the
 * screen follows */
int mpc_engine_changed(void *inst, char *key, int len) {
    inst_t *s = inst;
    if (!s) return 0;
    for (int i = 0; i < NUM_P; i++)
        if (s->pend_report[i]) { s->pend_report[i] = 0; snprintf(key, (size_t)len, "%s", PDEF[i].key); return 1; }
    for (int i = 0; i < ROLL_N; i++)
        if (s->roll_touched & (1u << i)) { s->roll_touched &= ~(1u << i); snprintf(key, (size_t)len, "roll_%d", i + 1); return 1; }
    return 0;
}

/* tests: the phrase and the clock */
const phrase_t *melodist_phrase(void *inst) { return &((inst_t *)inst)->ph; }
int melodist_step(void *inst) { return ((inst_t *)inst)->step; }
long melodist_k(void *inst) { return ((inst_t *)inst)->k_next; }
