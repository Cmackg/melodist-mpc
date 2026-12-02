# Melodist

Melodies from chords, for Akai MPC standalone hardware (MPC OS 3.10.1 or later; 64-bit and 32-bit MPCs in one
folder). Pick a chord on the pads and Melodist plays a melody over it, in time with the sequencer; pick another and
the same melody follows the new chord. Or set a progression of up to 8 bars and let it play both. Generate new phrases, vary them, and switch between four of them live.

![Melodist](docs/melodist.png)

## Playing it
- **Pads 1-8: chords.** The key's chords I-vii (and I again on pad 8), as triads, 7ths, 9ths or sus chords; one of
  Chordsmith's chord sets (CHORDS → SET: Pop Axis, Canon, ... in your key); or eight chords of your own (CUSTOM). The lit tile is the chord the melody follows.
- **Pads 9-12: phrases A-D.** Four melodies to switch between. **13: GENERATE** a new one in the current slot,
  **14: VARY** it (a few notes change), **15: MUTE**, **16: STOP**. On screen: the same, plus **BACK**, which brings
  back the phrase before the last GENERATE.
- **BARS** is the chord loop: its own length (the stepper under it, 1-8 bars, 4 by default, apart from the melody
  phrase's LENGTH), each bar with its chord last time round, the bar playing lit. CHORD HOLD sits beside it. Tap a bar to hold the roll on it, tap it again to follow playback. **KEEP** turns the bars of
  the last whole time round into the PROGRESSION and switches it on, so the sequencer's PLAY plays those changes
  back by themselves. **CLEAR** starts over: stopped, no chord, BARS empty, PROGRESSION off with every bar REST, and
  no roll edits (the phrases A-D themselves stay).
- **The roll** shows one bar: a column a 16th (beats 1-4 under it), a note's height its place in the range, held
  notes dimmed, the playhead under it. **Drag a column to edit its note**: up or down for its pitch, to the bottom for
  a rest, on an empty column for a new note (edited notes play exactly where you put them, not snapped to the chord).
  Edits are saved with the project; BACK undoes them, GENERATE starts afresh.
- **Any pad layout:** Melodist expects chromatic pads from 36 (C1, SETUP's PAD 1 NOTE). For anything else (a Pad
  Perform scale, a custom note map), SETUP → **LEARN**, then tap pads 1 to 16 in order; the map is saved with the
  project. SETUP's IN line lists what came in last: each pad's note and the pad it counts as ("24>P1"),
  controllers ("CC123") and the transport (PLAY, STOP, LOC).
- **START / STOP:** pad 16 or the screen's START/STOP button stops Melodist, and starts it again with the last chord
  (the progression from bar 1). The sequencer's PLAY also goes on with the last chord, and its STOP stops Melodist.
  The output line on PLAY says when the melody is MUTED (pad 15); SETUP's SENT line counts what went out on each port.
- **Stopping, more:** the lit chord's pad (or tile) again. With the sequencer playing, MPC's
  STOP stops it too; with the sequencer stopped, MPC's STOP button sends a plugin nothing (seen on a Live III), so
  use one of those. (With PROGRESSION on and the sequencer stopped, any chord pad starts or stops it.)
- **CHORD HOLD:** **LOOP** (the default): the chords you play are kept per bar and come round again (C, D, E, F a
  bar each loops as C D E F); a pad in a bar replaces that bar's chord (a pad hit in a bar's last beat is
  for the next bar: it starts on the bar line, PLAY shows NEXT: meanwhile), pad 16 gives a bar of rest with the sequencer
  playing; with the sequencer stopped a chord pad starts a new take and START goes on with the loop. LATCH (the melody plays on after the pad is let go; STOP or the lit tile ends it) or HELD (only
  while a chord pad is down).
- **PROGRESSION** (PROG page): Melodist plays a chord progression by itself, one chord a bar for up to 8 bars (each
  bar one of the eight chord pads' chords, or REST), looping. With the sequencer playing it starts on the song's first
  bar; stopped, any chord pad starts it from bar 1 and STOP ends it. A melody note held over a chord change ends there
  unless it belongs to the new chord.
- **Timing:** with the sequencer playing, the phrase sits on the bars (its step = the song's 16th, so a loop or a
  jump never shifts it) and chord pads recorded into the sequence change the chord on cue. Stopped, a chord pad starts
  it at once at the project tempo.

![The PROG page](docs/melodist-prog.png)

## Shaping the melody (MELODY)
Every control reshapes the phrase on show (the same seed), so turn them while it plays:
- **LENGTH** 1, 2, 4 or 8 bars, **GRID** 1/8 or 1/16, **DENSITY** how many steps get a note, **SYNCOPATION** pushes
  them off the beat, **SWING**, **GATE** how long each note holds.
- **CONTOUR** FREE, RISE, FALL, ARCH, DIP or WAVE; **RANGE** 1, 1.5 or 2 octaves; **SMOOTH** steps (high) or leaps
  (low); **CHORD TONES** how many notes off the beat are chord tones (on the beat they always are, and the phrase
  ends on the root); **REPEAT** how often a bar answers the first one (A A', A A' A B; 8 bars repeat those four with a new
  ending); **REGISTER**, **VELOCITY**,
  **ACCENT** (louder on the beat).

## Where the notes go
The melody leaves on its own MIDI port, **Melodist MIDI Out**; with **CHORD OUT** on, the chord itself on **Melodist
Chord Out** (CHORD CH, CHORD OCTAVE). MPC OS 3.10.1 ignores a track's MIDI input channel for a plugin port's notes,
so route by port: one instrument track on MIDI Out, another on Chord Out, both on channel Any (see
[INSTALL.md](INSTALL.md); the **?** on SETUP's MIDI OUT panel shows it on the MPC). A **preview synth** plays both on Melodist's own track.

Two things learned with Chordsmith on a Live III are built in: a note Melodist sends never has the number of a pad
you're holding (MPC merges them and loses the pad's release), and its own notes coming back into its track (track
input on Any) are recognised and ignored.

## How it works
A phrase is a seed plus the controls: generated as steps on a 16th grid (rhythm from DENSITY and how strong each
16th is, bars repeated and answered by REPEAT, a walk along the scale shaped by CONTOUR and SMOOTH), stored as
positions on the scale ladder from the chord's root plus which notes must be chord tones. It becomes notes as it
plays, against the chord picked at that moment. The seeds are saved with the project, so it reopens with the same
melodies. Timing follows the host's song position block by block (mpc-vst-plugins docs/MIDI_TIMING.md).

## Build and test
Needs [mpc-vst-plugins](https://github.com/3dthc/mpc-vst-plugins) next to this repo at commit
`860807012d78a1b997863fae618f72d0da5945d1`, Python 3 with Pillow and Playwright (Chromium), and Zig (`pip install
ziglang`). No Docker.
```bash
./test.sh                  # engine tests + the toolchain's host test (ASan/UBSan)
./build.sh                 # -> dist/Melodist-<version>-mpc.zip
```
`SDK=<Akai mpc-plugin-builder-sdk checkout> ./build.sh` also runs Akai's validator. `tools/make_params.py` writes the
parameter list, `tools/make_art.py` the roll images and the browser tile.

## Status
Offline: every test passes. Run on an MPC Live III (MPC OS 3.10.1), 1.2.6: see [tested.json](tested.json).

## Licence and credits
MIT, see [LICENSE](LICENSE). Chord theory, the MIDI-out port and the preview synth come from **Chordsmith** (MIT,
Copyright (c) 2026 Jacob Sabella). Built with **mpc-vst-plugins** (MIT): the VST2 wrapper, skin builder and
packaging; its Titillium Web fonts (SIL OFL) draw the tile.
