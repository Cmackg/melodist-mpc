#!/usr/bin/env python3
"""Writes vst/params.json (and appends new keys to vst/params.lock, which keeps host indexes stable).

    python3 tools/make_params.py

The engine's own settings table (PDEF in src/melodist.c) holds the same keys with the same ranges; the phrase seeds
(seed_a.. var_a.. prev_a..) live only in the engine and in the saved state, not as host parameters."""
import json, os
HERE = os.path.dirname(os.path.abspath(__file__))
VST = os.path.join(HERE, "..", "vst")

def enum(key, name, options, default=0):
    return {"key": key, "name": name, "options": options, "default": default, "qlink_ticks": 6}
def num(key, name, lo, hi, default, unit=None):
    p = {"key": key, "name": name, "min": lo, "max": hi, "default": default, "display": "int"}
    if unit: p["unit"] = unit
    return p
def readout(key, name):
    return {"key": key, "name": name, "display": "string", "type": "readout"}
def trigger(key, name):
    return {"key": key, "name": name, "min": 0, "max": 1, "momentary": True}
def stepper(key, name):
    return [trigger(key + "_prev", name + " -") | {"step_of": key, "step_delta": -1},
            trigger(key + "_next", name + " +") | {"step_of": key, "step_delta": 1}]
def tile(key, name):
    return {"key": key, "name": name, "display": "string"}

OCT = ["-2", "-1", "0", "+1", "+2"]
P = [
    # melody: the controls Q-Links reach first
    num("density", "Density", 0, 100, 55, "%"),
    enum("contour", "Contour", ["Free", "Rise", "Fall", "Arch", "Dip", "Wave"]),
    enum("range", "Range", ["1 Oct", "1.5 Oct", "2 Oct"], 1),
    enum("register", "Register", OCT, 2),
    enum("length", "Length", ["1 Bar", "2 Bars", "4 Bars"], 1),
    enum("grid", "Grid", ["1/8", "1/16"], 1),
    num("sync", "Syncopation", 0, 100, 25, "%"),
    num("swing", "Swing", 50, 75, 50, "%"),
    num("gate", "Gate", 10, 100, 85, "%"),
    num("smooth", "Smooth", 0, 100, 70, "%"),
    num("chord_tones", "Chord Tones", 0, 100, 55, "%"),
    num("repeat", "Repeat", 0, 100, 50, "%"),
    num("velocity", "Velocity", 1, 127, 100),
    num("accent", "Accent", 0, 100, 40, "%"),
    enum("phrase", "Phrase", ["A", "B", "C", "D"]),
    enum("mute", "Mute", ["Off", "On"]),
    # chords
    enum("key", "Key", ["C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"]),
    enum("scale", "Scale", ["Major", "Minor", "Harm Minor", "Mel Minor", "Dorian", "Phrygian", "Lydian", "Mixolydian", "Locrian"]),
    enum("source", "Chords From", ["Scale", "Custom"]),
    enum("extension", "Chord Type", ["Triad", "7th", "9th", "Sus2", "Sus4"], 1),
    num("edit", "Edit Pad", 0, 7, 0), *stepper("edit", "Edit Pad"), readout("edit_name", "Edit Pad Name"),
    num("edit_root", "Root", 0, 11, 0), *stepper("edit_root", "Root"), readout("edit_root_name", "Root Name"),
    num("edit_qual", "Chord", 0, 42, 0), *stepper("edit_qual", "Chord"), readout("edit_qual_name", "Chord Name"),
    enum("chord_out", "Chord Out", ["Off", "On"]),
    num("chord_ch", "Chord Ch", 1, 16, 3), *stepper("chord_ch", "Chord Ch"),
    enum("chord_oct", "Chord Octave", OCT, 1),
    # setup
    enum("hold", "Chord Hold", ["Latch", "Held"]),
    num("pad_base", "Pad 1 Note", 0, 112, 36), *stepper("pad_base", "Pad 1 Note"), readout("pad_base_name", "Pad 1 Name"),
    num("channel", "MIDI Ch", 1, 16, 2), *stepper("channel", "MIDI Ch"),
    enum("sound", "Preview Synth", ["Off", "On"], 1),
    num("synth_level", "Preview Level", 0, 100, 70, "%"),
    # triggers, tiles, readouts
    trigger("generate", "Generate"), trigger("vary", "Vary"), trigger("back", "Back"), trigger("stop", "Stop"),
    trigger("panic", "All Notes Off"),
    *[tile("chord_%d" % i, "Chord %d" % i) for i in range(1, 9)],
    *[tile("phr_%d" % i, "Phrase %s" % "ABCD"[i - 1]) for i in range(1, 5)],
    readout("now", "Now"), readout("output", "Output"), readout("status", "MIDI Out"), readout("version", "Version"),
    # the phrase roll: one bar, a meter a 16th (0 rest, 1-24 a note's height, 25-48 held); the playhead under it
    *[num("roll_%d" % i, "Roll %d" % i, 0, 48, 0) for i in range(1, 17)],
    *[num("head_%d" % i, "Step %d" % i, 0, 1, 0) for i in range(1, 17)],
]
for p in P:
    if p.get("display") == "int" and "unit" not in p and p["key"].startswith(("roll_", "head_")): p.pop("display")
json.dump({"name": "Melodist", "params": P}, open(os.path.join(VST, "params.json"), "w"), indent=2)
lock = os.path.join(VST, "params.lock")
have = open(lock).read().split() if os.path.exists(lock) else []
with open(lock, "a") as f:
    for p in P:
        if p["key"] not in have: f.write(p["key"] + "\n")
print(len(P), "params")
