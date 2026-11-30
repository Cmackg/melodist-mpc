# Installing Melodist

Needs **MPC OS 3.10.1** or later, with **Preferences → Enhancements → Enable Enhancements** and **External Plugin
Support** on. One folder runs on 64-bit (MPC Live III, XL, ...) and 32-bit MPCs.

1. Copy the folder **`Cmackg - VST - Melodist`** itself into a `VST2 Plugins` folder at the top of a drive, so that
   `plugin.json` is at `VST2 Plugins/Cmackg - VST - Melodist/plugin.json` (not one folder deeper). Keep only one copy
   across all drives: MPC may load another copy's skin or code. SETUP shows the version running (top right).
2. Restart the MPC, add a **Plugin** track and pick **Melodist** (External VST Plugins). Set the track's pads to
   plain chromatic notes from 36 (C1), or set PAD 1 NOTE on SETUP to match them.
3. **Hear it right away:** PREVIEW SYNTH is on, so pad 1 plays a melody on Melodist's own track.
4. **Play an instrument with it:** Preferences → MIDI, turn **Track** on for **Melodist MIDI Out** (and **Melodist
   Chord Out** if you use CHORD OUT). On the instrument's track set MIDI input to that port, channel **Any**, and
   monitoring on. Then turn PREVIEW SYNTH off. If a port doesn't show or nothing arrives after an install or update,
   reset the port in Preferences → MIDI (↺), turn Track back on, and restart or start a new project.
