# Sample Jockey

This is sample jockey, a VCV Rack  plugin. The idea of this plugin being that you load samples into it and move between them and play them with a CV controlled  crossfader. The crossfader also has effects which can be applied to the samples in interesting ways. I came up with the idea for this plugin after thinking about how DJs interact with their musical ideas. It is completely compatible with the rack access accessibility solution and should be fully accessible to blind users using screen readers. It was vibe-coded with AI, open code specifically. I am not a software developer and I do not claim to be one. If you are a user, feel free to enjoy the plugin and if you notice any bugs or errors, feel free to report them. If you are a developer and feel that you can make a meaningful contribution to the plugin, feel free to submit your contributions for review.

An accessible 16-slot sample player and effects module for VCV Rack 2, built
with RackAccess compatibility first. Each slot can play a loaded WAV sample or
process live audio patched into that slot, through up to three assignable
effects in series. Slots are grouped — Group A (Slots 1–8) and Group B (Slots
9–16) — and a CV-controllable group crossfader moves between the groups with
silence at centre, in the Crossfire style.

## Using Sample Jockey with VoiceOver and RackAccess

Sample Jockey uses a focused-editor pattern: the 16 slot rows constantly
dedicated controls come first in tab order, then a Selected Slot editor section
edits whichever slot you choose.

**Status field** — tabbable read-only text showing the selected slot’s sample
and effects.

**Slots 1–16 (each complete, in order):** Trigger input, Audio input, CV 1–3
(one per effect processor, modulating that processor’s Edit 1), Pitch CV input
(1V/octave, added to the slot Pitch knob), **Slot N Level** (spoken in dB,
−90 to +90 dB), and **Slot N Pan** (spoken left/centre/right).

WAV samples load from the context menu, grouped by crossfader group. Decoding
is flexible: 16-bit, 24-bit, or float WAV at any sample rate, resampled at
playback; mono files duplicate to stereo. Sample references are stored in
patch JSON (portable relative path plus absolute-path fallback); when the patch
is saved, Sample Jockey copies loaded samples into a `Samples` folder next to
the patch file (recommended layout: keep each patch in its own folder). On load
it tries the patch-folder `Samples/` copy first, then the absolute path. No
audio is embedded in the patch JSON. When an audio cable is patched into a
slot, that slot processes the live source instead of its sample; unplug it and
the sample plays again.

**Selected Slot editor:**

- **Selected Slot** — chooses the slot you are editing (1–16).
- **Slot Pitch** — −24 to +24 semitones with playback-rate resampling, spoken
  in semitones; Pitch CV adds at 1 volt per octave.
- **Slot Play Mode** — One-shot, Loop (trigger toggles), or Gate (loops while
  the gate is high).
- **FX 1–3 Type / Mix / Edit 1 / Edit 2 / Edit 3** for the selected slot’s
  three processors in series. Types are Off plus all 18 shared-port types (16
  Electribe-style effects from Chorus/Flanger through Short Delay, plus
  Stutter and Reverse), spoken by name. Mix is percent; edits speak percent
  (or their per-type named ranges). A rising slot trigger retriggers each
  processor once (Gate mode: rising edge only).

**Groups and master:**

- **Group A Level** / **Group B Level** — spoken in dB (−90 to +90 dB).
- **Group Crossfader** with **Group Crossfader CV Mode** (Off / Attenuator /
  Attenuverter), **Group Crossfader CV Amount** (percent), and a **Tempo Clock
  Input** with **Tempo Clock Division** (Quarter to 64ths, default 16ths)
  overriding global Rack BPM for tempo-synced effects. The crossfader curve
  (Linear default, Logarithmic, Cut) is in the context menu.
- **Master Level** (dB), **Master Mute**, and **Master Output Protection**
  (tanh limiting, applied last).

Defaults: all slots empty, One-shot, Pitch 0, all processors Off at 50% mix,
crossfader at full Group A, group and master levels 0 dB, Master Mute Off,
Master Output Protection On.

## Controls reference

Per-slot (×16): Level (dB), Pan. Selected-slot editor: Selected Slot, Slot
Pitch (semitones), Slot Play Mode, and FX 1–3 Type/Mix/Edit 1/Edit 2/Edit 3.
Groups: Group A/B Level (dB), Group Crossfader, Crossfader CV Mode, Crossfader
CV Amount (%), Tempo Clock Division. Master: Master Level (dB), Master Mute,
Master Output Protection.

## Ports

Per slot (×16): Trigger Input, Audio Input, CV 1 Input, CV 2 Input, CV 3 Input,
Pitch CV Input, Slice CV Input. Shared: Tempo Clock Input, Group Crossfader CV
Input, Poly Pitch Input, Poly Gate Input, Trigger Group 1–8 CV Inputs.
Outputs: Group A Left/Right and Group B Left/Right (pre-crossfader taps after
Group Level), and Master Left/Right (after the group crossfader and master
section).

## Polyphony, buttons, groups, and MIDI (new in 2.1.0)

- **Poly Pitch/Gate inputs** play notes across the 16 slots: the
  context-menu **Poly Routing** mode Distribute (default: lowest free
  loaded slot, stealing the earliest when full) or Broadcast (every
  loaded slot at once). Slots with mono Trigger/Pitch cables patched
  or live audio patched sit the poly pool out, exactly as before.
- **Button bank** (right-end panel column, wider panel): eight
  **Trigger Group** toggle switches with CV jacks, and sixteen
  **Slot Play Buttons**. Groups are assignable slot sets (context-menu
  checklists, multiple membership allowed); pressing a group toggle
  fires every assigned slot. **Group Toggle Mode** (context menu,
  default Exclusive) forces other groups off when one turns on;
  Independent layers freely. Every button is a standard switch
  parameter, so ConFlyp or MIDI-Map can drive them from any pad.
- **MIDI input** (context-menu device/channel): notes 36–43 trigger
  Trigger Groups 1–8, notes 44–59 trigger Slots 1–16.

## Recording, slicing, and sequencing (new in 2.1.0)

- **Record live audio into a slot:** Slot Record switch captures the
  slot’s Audio Input (threshold-armed with pre-roll so attacks are
  preserved) and commits it as the slot’s sample. Global Record
  Threshold, Overdub, Input Monitoring, and **Auto Record**
  (default off: auto-capture on signal, auto-commit after silence).
  Recorded takes are runtime-only and do not survive patch reload.
- **Speed** (×0.25–×4) independent of Pitch, with Link Speed/Pitch;
  **Reverse** playback; **Loop Start/End/Crossfade** trim.
- **Slicing:** per-slot Slice Count (2–64) and Slice Mode (Equal,
  Transient, Manual) chop the sample; play slices by Pitch CV/poly
  note selection, by stepping on each trigger, or by the per-slot
  **Slice CV** input (0–10 V across the slice range).
- **Pattern sequencer:** one pattern per slot (up to 64 steps,
  Tempo Clock synced) with a focused step editor — slice, pitch,
  volume, reverse, repeat, probability, and mute per step.
- **Beat Quantize Record** (global switch, default Off, added v2.3.0):
  with Record Length Beats (1–32, default 4), threshold still starts
  the take (pre-roll preserved), and capture auto-commits at exactly
  that many beats — or earlier on 500 ms of silence, trimmed back to
  the last audio above threshold −6 dB so no silent tail is baked in.
- **Clipboard loading:** sample menus also offer Paste file path
  from clipboard (guarded cross-platform helper).

## Building from source

Requirements: [VCV Rack](https://vcvrack.com/) 2.x and the
[Rack SDK](https://vcvrack.com/downloads/) for your platform, plus GNU Make and a
C++11 compiler. This plugin has no extra dependencies.

```
export RACK_DIR=/path/to/Rack-SDK
make            # build plugin.dylib / plugin.dll / plugin.so
make dist       # create dist/SampleJockey-<version>-<os>-<cpu>.vcvplugin
make install    # build and install into your Rack user plugins folder
```

On Windows, build inside MSYS2 (mingw64 shell) with the Windows Rack SDK.
GitHub Actions builds all four packages (macOS x64 and ARM64, Windows x64,
Linux x64) on every push; pushing a tag such as `v1.0.0` publishes them as a
GitHub Release (the tag must match the version in `plugin.json`).

Design notes live in `docs/` (`Module_Specs.md`, `Accessibility_Notes.md`,
`Implementation_Plan.md`).

## Installation

Manual install: unzip the `.vcvplugin` package into Rack’s user plugins folder
(`Documents/Rack2/plugins-mac-arm64/` on macOS ARM64, `plugins-win-x64/` on
Windows, `plugins-lin-x64/` on Linux), then restart Rack. Or use `make install`
when building from source.

## Licence and origins

Sample Jockey is free software under the **GNU General Public License v3.0 or
later** (see the `LICENSE` file). Bundled components: the vendored pinned
Electribe FX Rack Port v3 snapshot in `src/FxRackPort.hpp/.cpp` (the author’s
own per-sample ports of the Electribe SX effects, plus Stutter and Reverse),
and `src/dr_wav.h` (dr_libs WAV loader, public domain or MIT-0; see the
licence statements at the end of that file).
