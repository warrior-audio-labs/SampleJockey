# Sample Jockey - Module Specifications

## Module Identity

- **Plugin:** Sample Jockey
- **Brand:** Warrior Audio Labs
- **Module slug:** SampleJockey
- **Model:** SampleJockey
- **Panel size and layout (locked arrangement, builder-invented grid):** Single ultra-wide panel at standard 3U height, approximately 60 HP as a starting target only. Standard VCV control sizes only; no control shrinks or is hidden to fit, and any two control footprints keep at least 2 mm clear gap horizontally and vertically. Arrangement: status field in a full-width row at the top; sixteen slot columns in one contiguous block on the left, numbered 1–16 left to right with Group A (Slots 1–8) and Group B (Slots 9–16) labelled above their columns, each column top-to-bottom Trigger, Audio In, CV 1, CV 2, CV 3, Pitch CV, Level, Pan; right block top-to-bottom selected-slot editor (Selected Slot, Slot Pitch, Slot Play Mode, then FX 1, FX 2, FX 3 blocks each Type, Mix, Edit 1, Edit 2, Edit 3 left-to-right), Group section, Master section, then outputs in paired order; plain-text section headings for editor, groups, and master; four corner screws. Exact coordinates, row pitches, and label positions are invented by the builder in Phase 6 within these constraints. If the spacing proof needs more width, the panel grows to the next whole HP rather than shrinking controls, and the final exact HP is recorded in this document and the README after the SVG layout is drawn. As built: **66 HP** (990 px widget units).
- **Status:** Implemented, swept, and compiled 2026-12-09 from these specs at user direction, using the vendored pinned shared port v3 (`kFxRackPortVersion = 3`) snapshot with all 18 port types selectable (selector 0 = Off, selectors 1–18 map to port types 0–17) and no stub processors. The vendored snapshot's `prepare()` also releases buffers for types no longer selected, matching the locked prepare-current-type-only memory strategy below. Packaged as plain-named `SampleJockey-mac-arm64.vcvplugin` in the Sample Jockey test-builds folder and clean-installed into Rack's `plugins-mac-arm64/SampleJockey` folder at user request 2026-12-09.

## Slots and Groups

- **Slots:** 16. Group A is Slots 1–8. Group B is Slots 9–16.
- **Per-slot panel column:** Trigger input, Audio input (mono), CV 1 input, CV 2 input, CV 3 input, Pitch CV input, Level knob, Pan knob.
- **Slot source priority:** If the slot Audio input is patched, the live audio is the slot source and any loaded sample is not heard from that slot. If unpatched, the loaded sample is the source. Switching is automatic by patch detection; there is no source switch.
- **Slot Editor:** a shared selected-slot editor (Slot selector plus Pitch, Play Mode, and three processor blocks) edits one slot at a time, following the Crossfire Selected Channel and Tracker Seq focused-cell patterns. Per-slot performance controls are dedicated per slot.

## Sample Loading

- Samples load from context-menu items, following Drum Sampler: **Load Sample** submenu grouped by crossfader group (Group A slots 1–8, Group B slots 9–16), each item opening a standard WAV file dialog. Item labels show `Slot NN: Load sample...` when empty, `Slot NN: <name> (replace...)` when loaded, or `Slot NN: <name> (missing...)` when a path is retained but the file is missing. **Clear Sample** submenu grouped the same way unloads a slot and erases its retained path(s) (it does not delete audio files from disk).
- Decoding uses the vendored single-header **dr_wav** decoder, wrapped by `src/SampleDecoder.hpp` in this plugin. macOS AudioToolbox must not be used, for cross-machine compatibility. The wrapper returns the decoded buffer plus, on failure, one of the three status categories: unsupported WAV format, file too long, or could not read file.
- Accepted files, exactly: WAV container, PCM 16-bit or 24-bit or IEEE float 32-bit or 64-bit, any sample rate above 0, 1 or 2 channels, 1 to 2,000,000 frames. Decoding converts to float32. Mono files duplicate to stereo storage at decode time (native channel count 1 is retained for display); stereo files play as stereo. Playback resamples from the file's native rate to the Rack engine rate with cubic interpolation (below), so pitch is correct at any file rate. There is no time-stretching.
- Rejected as unsupported: non-WAV files, compressed formats, 8-bit and 32-bit-integer WAV, more than 2 channels, zero channels, zero frames, zero sample rate, and RF64/W64 files (dr_wav does not read them). A file whose data ends before its header frame count is rejected as could not read file, not silently truncated.
- Per-slot limit: 2,000,000 frames. Longer files are rejected as file too long and the previous contents of the slot (if any) are unchanged. This per-slot limit is the only memory cap in v1 (no global cap; sixteen maximum-size stereo slots would total about 256 MB, paid only for files actually loaded). Load attempts report one of three failure categories for the status display: unsupported WAV format, file too long, or could not read file.
- Decoding happens on the UI thread. The decoded buffer is swapped into the slot under lock; voices never decode or allocate on the audio thread.

### Portable patch-folder samples (cross-machine)

This feature keeps patches portable without embedding audio data in the `.vcv` patch JSON.

- **Recommended layout (per patch):** keep each patch in its own folder. The patch file and a `Samples` folder sit together in that folder.
  - Example: `Jungle Breaks/Jungle Breaks.vcv`
  - Example: `Jungle Breaks/Samples/` (contains the sample files used by that patch)
- **On patch save (when the patch has a known saved path):** for each slot that has a loaded sample, Sample Jockey ensures a copy of that sample file exists in `<patch folder>/Samples/`. The copy is used as the portable patch-folder sample.
  - The `Samples/` folder is created if needed.
  - The original sample file is copied **as-is** (byte-for-byte copy, no re-encoding/conversion).
  - If the source sample is already inside that patch’s `Samples/` folder, it is not copied again.
  - If a different source file has the same basename as an existing file in `Samples/`, Sample Jockey saves the copy with a deterministic disambiguated name (original basename plus a short stable hash of the source path, e.g. `kick__a1b2c3.wav`) so it does not overwrite a different file.
  - If the same source is already copied to the expected destination, skip the copy.
  - If the patch has not been saved yet (no patch path), Sample Jockey cannot know the patch folder; it skips copying and keeps the normal absolute path.
  - Copy failures (missing source file, permissions, disk error) must not crash or corrupt the patch save; the module falls back to the stored absolute path.
  - File copy/resolve uses Rack/system path APIs (`system::join`, `system::getDirectory`) and forward-slash relative paths in JSON for cross-platform portability.
- **Patch JSON storage (backward compatible):**
  - `samplePaths` (existing): absolute path per slot (kept as fallback).
  - `sampleRelativePaths` (new): relative path per slot, relative to the patch folder (for example `Samples/kick.wav`), empty string when none.
  - No audio data is embedded in JSON.
- **On patch load / sample resolve order:**
  1. If `sampleRelativePaths[slot]` is present, resolve it against the current patch folder and try to load it.
  2. If that fails or is absent, try `samplePaths[slot]` (absolute fallback).
  3. If both fail, the slot has no buffer but **retains its stored path(s)** in JSON (missing-file state). Restoring the file or moving the patch+Samples folder together recovers it on reload.
- **Missing/clear behavior (unchanged):** missing-file is distinct from empty. Only deliberate **Clear Sample** and module **Reset** clear stored path(s). A rejected manual load never changes stored paths. Clear/Reset do not delete sample files from disk.
- **Portability note:** moving the whole patch folder (patch `.vcv` + `Samples/`) to another Mac preserves the samples. Existing patches that only contain absolute paths continue to load as before when the absolute path exists.

## Parameter IDs

Real-unit readouts are used wherever a meaningful unit exists. Normalized values are internal only.

### Per-Slot Parameters (repeated for slots 1-16)

| Param ID | Type | Range (displayed) | Default | Name | Description |
|---|---|---|---|---|---|
| `SLOT_X_LEVEL` | GainDbParamQuantity | -90 to +90 dB | 0 dB | Slot X Level | Slot gain into its group bus, -inf at minimum |
| `SLOT_X_PAN` | RoundBlackKnob | 100% left to 100% right | Center | Slot X Pan | Stereo placement of the slot signal |

Level quantities (per-slot, Group, Master) use a copy of FD16's `GainDbParamQuantity` from `/Users/studiomac/Documents/open code projects/fd16/src/Fd16.cpp:14-30`, including its exact display strings (`-inf` with unit ` dB` at the minimum, otherwise 1-decimal dB; −90 dB maps to 0 linear). Pan quantities use a copy of FD16's `PanParamQuantity` from the same file, lines 32–42, including its exact display strings (`Center`, `<n>% left`, `<n>% right`).

### Selected-Slot Editor Parameters

Editor parameters are aliases for the selected slot's stored values. Changing the Slot selector loads that slot's stored values; editing writes back to that slot. Synchronisation is locked as follows: a single `syncEditorParams()` runs once at the start of each `process()` sample under the data lock, before any slot DSP. If the clamped selector differs from the last-synced slot tracker, the module's selected slot is updated first, that slot's stored Pitch, Play Mode, and processor values are loaded into the editor params, every last-value tracker is set to the loaded values, and the function returns without writing back — so the previous slot's values can never be written into the new slot. If the selection is unchanged, each editor param is compared against its tracker (integer trackers for snapped values, float trackers for continuous knobs, non-finite values sanitised to the tracker); any difference, from knob, MIDI-Map, ConFlyp, preset, or randomise, is stored into the selected slot's arrays. Type changes update the stored type first, so the dynamic Edit quantities immediately format for the new type. On patch load the custom stored arrays are the authority over Rack-restored editor param values (see JSON section), and trackers are reset on load and on Reset so the next sync reloads cleanly. Sync loads use direct `setValue` with no undo history.

| Param ID | Type | Range (displayed) | Default | Name | Description |
|---|---|---|---|---|---|
| `SLOT_SELECT_PARAM` | RoundBlackSnapKnob | Slot 1 to Slot 16 | Slot 1 | Selected Slot | Slot edited by the editor section |
| `SLOT_PITCH_PARAM` | RoundBlackSnapKnob | -24 to +24 semitones | 0 | Slot Pitch | Playback pitch shift by resampling rate |
| `SLOT_PLAY_MODE_PARAM` | RoundBlackSnapKnob | One-shot / Loop / Gate | One-shot | Slot Play Mode | Sample playback behaviour for the selected slot |

### Effect Processor Editor Parameters (repeated for processors 1-3 of the selected slot)

| Param ID | Type | Range (displayed) | Default | Name | Description |
|---|---|---|---|---|---|
| `FX_X_TYPE_PARAM` | RoundBlackSnapKnob | Off plus 18 effect types | Off | FX X Type | Effect type for this processor on the selected slot |
| `FX_X_MIX_PARAM` | RoundBlackKnob | 0% to 100% | 50% | FX X Mix | Dry/wet mix for this processor |
| `FX_X_EDIT1_PARAM` | RoundBlackKnob | Per-type range/unit | 64/127 (about 0.504) | FX X Edit 1 | First effect parameter (quantity remaps per type) |
| `FX_X_EDIT2_PARAM` | RoundBlackKnob | Per-type range/unit | 64/127 (about 0.504) | FX X Edit 2 | Second effect parameter (quantity remaps per type) |
| `FX_X_EDIT3_PARAM` | RoundBlackKnob | Per-type range/unit | 0.5 | FX X Edit 3 | Third effect parameter, used by Stutter (quantity remaps per type) |

Effect types (Off plus these 18 — the 16 ESX types plus Stutter and Reverse from the shared port v3, names and Edit specifications from the Electribe FX Rack Port project): Chorus/Flanger, Phaser, Ring Modulator, Compressor, Decimator, EQ, Low Pass Filter, High Pass Filter, Reverb, Modulation Delay, Grain Shifter, Talking Modulator, Pitch Shifter, Distortion, BPM Sync Delay, Short Delay, Stutter, Reverse. All 18 port types are usable in Sample Jockey. Stutter uses all three edits (Division, Length, Amount); Reverse uses Edit 1 (Length) and Edit 2 (Mode), leaving Edit 3 unused.

Edit parameters store normalized positions. Each type's quantity displays its real range, unit, or tempo-note value from the shared-port specifications. Switching type keeps knob positions and redisplays them in the new type's range, as on the ESX hardware. On a fresh module and on Reset, every processor is Off with Mix 50%, Edit 1 and Edit 2 at the Chorus/Flanger default normalised position 64/127 (about 0.504), and Edit 3 at 0.5. Patch JSON stores the selector index 0–18 per processor (0 = Off, 1–18 map to port types 0–17), clamped to 0–18 on load. Type and edits are set on the processor together through the port's `setParams(portTypeIndex, edit1Normalized, edit2Normalized, edit3Normalized)`; `setType` is not called separately.

Processor buffers are prepared for the processor's current type only (locked allocation strategy): `prepare(typeIndex, sampleRate)` is called on the UI thread — at construction, when a type change is drained (below), and on sample-rate change — never on the audio thread. Off processors are prepared as Chorus/Flanger (port type 0) and bypassed, so construction allocates nothing large. A type change detected by editor sync during `process()` only sets a per-processor pending-prepare flag with the desired type; the processor keeps running its previous type until the widget `step()` on the UI thread drains the flag under the data lock and calls `prepare` for that processor only, which allocates its buffers and resets it. Sample-rate changes flag all 48 processors for reprepare at their current types, drained the same way. Memory therefore grows only for types actually selected (the pathological all-48-Reverse case is about 270 MB at 44.1 kHz; typical use with most processors Off stays small). Edit, Mix, and BPM changes never allocate or reprepare.

#### Edit Quantity Table (locked)

VoiceOver readouts use the real-world values below. Normalised positions are internal only and are never displayed, except for the plain canonical Off/unused-edit readout defined after the table. Let `p` be the normalised position. Displayed values are rounded for display only; the DSP always uses the exact `p`, through exactly the linear or exponential mappings in the vendored port code. Spec-default displayed values are reference values from the port specifications; switching type never loads them (knob positions are kept, per above).

- Percent quantities display `round(p × 100)` followed by `%`. Talking Modulator Offset displays the signed `round((p − 0.5) × 100)` followed by `%`.
- Tempo-note Time (Modulation Delay, BPM Sync Delay) displays the port label at index `round(p × 9)` from: `1/64`, `1/32`, `1/16`, `1/8`, `1/6`, `1/4`, `1/3`, `1/2`, `3/4`, `1/1`. The spec default position 32/127 therefore displays `1/16`. This follows the formula note in the port specifications and supersedes the erroneous `1/6` parenthetical in the port table rows.
- EQ gains display −18 to +18 dB, following the port detail document and code mapping. This supersedes the source label “dB-ish”.
- Short Delay Time displays milliseconds at the engine sample rate: delay samples are `10 + p × (0.2 × sampleRate − 10)`, displayed as milliseconds to 1 decimal place below 10 ms and as integer milliseconds at or above 10 ms (maximum 200 ms).
- While Type is Off, and for Edit 3 on every type except Stutter (Edit 3 is unused there), the quantity displays the plain canonical number `round(p × 127)` with no unit. The knob still moves and stores its position. On switching to a real type, the quantity swaps to that type's row below, so the next query announces the new parameter's real value.

| Type | Edit | Displayed range and format | Spec default displayed | Normalised spec-default position |
|---|---|---|---|---|
| Chorus/Flanger | Edit 1 Speed | 0.1–5 Hz, 1 decimal | 2.6 Hz | 64/127 |
| Chorus/Flanger | Edit 2 Depth | 0–100% | 50% | 64/127 |
| Phaser | Edit 1 Speed | 0.1–10 Hz, 1 decimal | 5.1 Hz | 64/127 |
| Phaser | Edit 2 Depth | 0–100% | 50% | 64/127 |
| Ring Modulator | Edit 1 OSC Freq | 20–2000 Hz, integer | 1018 Hz | 64/127 |
| Ring Modulator | Edit 2 Balance | 0–100% | 50% | 64/127 |
| Compressor | Edit 1 Sensitivity | Threshold 0 to −40 dB (1 decimal) and ratio 1.2–8 (1 decimal), combined as `<threshold> dB, <ratio>:1` | −20.2 dB, 4.6:1 | 64/127 |
| Compressor | Edit 2 Attack | 1–100 ms, 1 decimal | 25.9 ms | 32/127 |
| Decimator | Edit 1 Frequency | Hold length 1–64 samples, integer (`1 + 63p`) | 33 samples | 64/127 |
| Decimator | Edit 2 Bit Depth | 16–3 bits, integer rounded | 9 bits | 64/127 |
| EQ | Edit 1 Low Gain | −18 to +18 dB, integer | 0 dB | 0.5 |
| EQ | Edit 2 High Gain | −18 to +18 dB, integer | 0 dB | 0.5 |
| Low Pass Filter | Edit 1 Cutoff | 40–18000 Hz, integer | 14182 Hz | 100/127 |
| Low Pass Filter | Edit 2 Resonance | Q 0.3–12, 1 decimal | Q 1.2 | 10/127 |
| High Pass Filter | Edit 1 Cutoff | 20–12000 Hz, integer | 963 Hz | 10/127 |
| High Pass Filter | Edit 2 Resonance | Q 0.3–12, 1 decimal | Q 1.2 | 10/127 |
| Reverb | Edit 1 Time | 0–100% room size | 50% | 64/127 |
| Reverb | Edit 2 Level | 0–100% | 50% | 64/127 |
| Modulation Delay | Edit 1 Time | Tempo-note label (see above) | 1/16 | 32/127 |
| Modulation Delay | Edit 2 Depth | 0–100% | 50% | 64/127 |
| Grain Shifter | Edit 1 Speed | Capture interval 500–20 ms, integer, inverted (higher knob, shorter interval) | 260 ms | 0.5 |
| Grain Shifter | Edit 2 Balance | 0–100% | 50% | 64/127 |
| Talking Modulator | Edit 1 Formant | Vowel letter (A, E, I, O, U by `round(4p)`), space, canonical integer 0–127 | I 64 | 64/127 |
| Talking Modulator | Edit 2 Offset | −50 to +50%, signed integer | 0% | 0.5 |
| Pitch Shifter | Edit 1 Pitch | −2400 to +2400 cents, integer | 0 cents | 0.5 |
| Pitch Shifter | Edit 2 Balance | 0–100% | 50% | 64/127 |
| Distortion | Edit 1 Gain | ×1.0–×20.0, 1 decimal | ×10.6 | 64/127 |
| Distortion | Edit 2 Level | 0–120%, integer | 60% | 64/127 |
| BPM Sync Delay | Edit 1 Time | Tempo-note label (see above) | 1/16 | 32/127 |
| BPM Sync Delay | Edit 2 Depth | 0–100% | 50% | 64/127 |
| Short Delay | Edit 1 Time | Milliseconds (see above), maximum 200 ms | About 51 ms (50.6 ms at 44.1 kHz) | 32/127 |
| Short Delay | Edit 2 Depth | 0–100% | 50% | 64/127 |
| Stutter | Edit 1 Division | Stepped label plus `beat`: 1/4, 1/8, 1/16, 1/32 beat (index `round(3p)`) | 1/16 beat | 2/3 (step 2) |
| Stutter | Edit 2 Length | 0.25–4 beats exponential (`0.25 × 16^p`), 2 decimals | 1.01 beats | 64/127 |
| Stutter | Edit 3 Amount | 0–100% | 100% | 1.0 |
| Reverse | Edit 1 Length | Stepped label plus `beat`: 1/16, 1/8, 1/4, 3/8, 1/2, 3/4, 1, 2, 4 beats (index `round(8p)`) | 1 beat | 0.75 (step 6) |
| Reverse | Edit 2 Mode | `Buffer-based` below 0.5, `Granular` at or above 0.5 | Buffer-based | 0 |
| Reverse | Edit 3 | Unused: plain canonical 0–127 (see above) | — (reset position 0.5 displays 64) | 0.5 reset position |

Depth readouts on Chorus/Flanger, Phaser, and the three delays display the depth position as a percentage. In the port code each Depth also drives coupled internal mappings (modulation amount and mix or feedback and wet level); those coupled values are documented in the port detail document and are not separately displayed.

### Group and Master Parameters

| Param ID | Type | Range (displayed) | Default | Name | Description |
|---|---|---|---|---|---|
| `GROUP_A_LEVEL_PARAM` | GainDbParamQuantity | -90 to +90 dB | 0 dB | Group A Level | Group A bus level |
| `GROUP_B_LEVEL_PARAM` | GainDbParamQuantity | -90 to +90 dB | 0 dB | Group B Level | Group B bus level |
| `GROUP_CROSSFADER_PARAM` | RoundBlackKnob | 0% to 100% A-to-B | 0% | Group Crossfader | A at 0%, B at 100%, silence at centre |
| `GROUP_CROSSFADER_CV_MODE_PARAM` | CKSSThree | Off / Attenuator / Attenuverter | Off | Group Crossfader CV Mode | Crossfader CV behaviour |
| `GROUP_CROSSFADER_CV_AMOUNT_PARAM` | RoundBlackKnob | 0% to 100% | 100% | Group Crossfader CV Amount | Crossfader CV depth |
| `MASTER_LEVEL_PARAM` | GainDbParamQuantity | -90 to +90 dB | 0 dB | Master Level | Final master gain, -inf at minimum |
| `MASTER_MUTE_PARAM` | CKSS | Off / On | Off | Master Mute | Mute master |
| `MASTER_PROTECTION_PARAM` | CKSS | Off / On | On | Master Output Protection | FD16 tanh soft limiting, applied last |
| `TEMPO_CLOCK_DIVISION_PARAM` | RoundBlackSnapKnob | Quarter / 8ths / 8th triplet / 16ths / 16th triplet / 32nds / 32nd triplet / 64ths | 16ths | Tempo Clock Division | Pulses per beat of the Tempo Clock Input for derived BPM calculation (1, 2, 3, 4, 6, 8, 12, 16 pulses per beat) |

There are no group mute switches, no master compressor, warmth, or DJ filter, and no per-slot mute switches.

## Input IDs

### Per-Slot Inputs (repeated for slots 1-16)

| Input ID | Name |
|---|---|
| `SLOT_X_TRIGGER_INPUT` | Slot X Trigger Input |
| `SLOT_X_AUDIO_INPUT` | Slot X Audio Input |
| `SLOT_X_CV1_INPUT` | Slot X CV 1 Input |
| `SLOT_X_CV2_INPUT` | Slot X CV 2 Input |
| `SLOT_X_CV3_INPUT` | Slot X CV 3 Input |
| `SLOT_X_PITCH_CV_INPUT` | Slot X Pitch CV Input |

### Group and Tempo Inputs

| Input ID | Name |
|---|---|
| `GROUP_CROSSFADER_CV_INPUT` | Group Crossfader CV Input |
| `TEMPO_CLOCK_INPUT` | Tempo Clock Input |

## Output IDs

| Output ID | Name |
|---|---|
| `GROUP_A_LEFT_OUTPUT` | Group A Left Output |
| `GROUP_B_LEFT_OUTPUT` | Group B Left Output |
| `GROUP_A_RIGHT_OUTPUT` | Group A Right Output |
| `GROUP_B_RIGHT_OUTPUT` | Group B Right Output |
| `MASTER_LEFT_OUTPUT` | Master Left Output |
| `MASTER_RIGHT_OUTPUT` | Master Right Output |

Group outputs are taps after Group Level and before the group crossfader. There are no per-slot outputs.

Output ID enum order above is the code listing order. Widget-add (tab) order for outputs is explicitly paired and differs from enum order: Group A Left, Group A Right, Group B Left, Group B Right, Master Left, Master Right.

## Read-Only Status Display

- A tabbable read-only `ui::TextField` following the Map23/EasyCords pattern, first in tab order. Placeholder `Current Slot`.
- Selected-slot text format (locked): `Slot NN: <name>, <duration> s, <mono|stereo>, <native rate> kHz | FX1 <type> FX2 <type> FX3 <type>`. Example: `Slot 03: kick.wav, 2.4 s, stereo, 44.1 kHz | FX1 Distortion FX2 Off FX3 Off`. Duration is file length in seconds at the native rate to 1 decimal place. Channel layout is the file's native mono/stereo (mono files are duplicated internally for playback but still display as mono). Native rate displays in kHz (for example `44.1 kHz`, `48 kHz`). Effect type names always use the full selector names, never abbreviations. Basenames longer than 40 characters display as their first 37 characters plus `...`. An empty slot displays `Slot NN: No sample loaded | ...` with the same FX type list.
- Missing-file text format: a slot with a retained path but no buffer displays `Slot NN: Missing sample: <name> | FX1 <type> FX2 <type> FX3 <type>` instead of the duration format.
- Transient load-result message: after any Load/Replace/Clear menu action, for whichever slot was acted on, the status field displays the result message instead of the selected-slot format: `Loaded Slot NN: <name>, <duration> s, <mono|stereo>, <native rate> kHz`, `Cleared Slot NN`, or `Load failed Slot NN: <unsupported WAV format|file too long|could not read file>`. The message persists until the Selected Slot selector changes, another load/clear action occurs, or the module is reset, then the selected-slot format returns. Successful loads never change the Selected Slot. Patch-load missing files produce no transient message; affected slots show the missing-file format when selected.
- The widget updates its locked text from module state in `step()` only when the text changes.

## Signal Flow and DSP Behaviour

### Per-Slot Processing

For each slot, in this order:

1. **Source selection.** If the Audio input is patched, the source is the live mono audio duplicated to both stereo sides. Otherwise the source is sample playback.
2. **Sample playback (sample slots).** Trigger behaviour follows the slot Play Mode:
   - **One-shot:** rising trigger edge starts playback from the beginning; retriggering restarts it. Playback ends naturally at the sample end (playing flag clears, position resets to 0).
   - **Loop:** rising trigger edge toggles looping playback on and off. Toggle-off stops immediately, mid-pass, and resets position to 0, so the next toggle-on starts from the beginning.
   - **Gate:** sample loops while the trigger gate is high (at or above 1 V) and stops when it goes low. A rising gate starts the sample from the beginning; holding the gate high loops without restarting; the gate falling stops immediately and resets position to 0, even mid-sample, so a gate pulse shorter than the sample plays only its start and the next rise restarts from the beginning.
   Playback uses the cubic Catmull-Rom interpolation accessor pattern from DrumSampler's `Sample.hpp` (`/Users/studiomac/Documents/open code projects/warrior audio drum sampler project/src/Sample.hpp:37-60`: `cubicInterp`, `sampleLHQ`, `sampleRHQ`), always on, with neighbour indices clamped to the first and last frames. Per engine sample: read at the current double position, then advance by `(nativeRate / engineRate) × pitchRate`, where pitchRate is defined in step 3 below. Looping wraps by frame-count remainder (fmod-equivalent), preserving overshoot even when one advance wraps more than once (for example at +48 semitones). One-shot and Gate stop when the advanced position reaches the frame count. There is no loop crossfade and no end fade in v1; boundary reads use the clamped-neighbour cubic above, so discontinuities in the recording itself remain audible as recorded.
   Sample lifecycle rules (locked):
   - **Replace while playing:** a successful load resets position to 0 and clears all playing flags (playback stops), except in Gate mode with the gate currently high, where the new sample starts from the beginning immediately. A rejected load changes nothing, including position and flags.
   - **Clear while playing:** position and flags clear and the sample source is silent from the next block. Patched live audio on the slot is unaffected.
   - **Live audio patched:** the sample voice suspends silently — position and flags freeze and do not advance. Trigger edges while live-patched retrigger effects only (step 7) and do not change sample position, playing, or Loop toggle state.
   - **Live audio unpatched:** the sample voice resumes from the frozen position and flags (a looping slot keeps looping, a mid-sample One-shot continues, a Gate slot sounds only if the gate is still high).
   - **Play Mode change:** stops playback immediately (position 0, flags cleared) and the new mode applies from that moment: entering Gate mode while the gate is high starts from the beginning, entering One-shot with the trigger already high waits for the next rising edge, entering Loop waits for a toggle-on edge.
   - **Empty slot triggers:** no sample state changes (effects still retrigger per step 7).
   - **Patch load:** all positions and flags start cleared.
   Pitch, Level, and Pan changes never affect playback state.
3. **Pitch.** Effective pitch in semitones is the stored Pitch knob value plus Pitch CV voltage multiplied by 12, clamped to -48 to +48. Playback rate ratio is `2^(semitones/12)`. Pitch CV is read continuously per sample; stored knob values are never overwritten.
4. **Effect chain.** The source passes through Processor 1, then 2, then 3 in series. A processor with Type Off passes audio unchanged. Each active processor blends its dry input against its wet output by its Mix value.
5. **Effect modulation.** CV 1, CV 2, and CV 3 modulate Processor 1, 2, and 3 Edit 1 respectively: effective Edit 1 normalized position is the stored editor position plus CV/10 when connected, clamped to 0–1, read continuously. Unpatched or 0 volts leaves the knob value unchanged. Edit 2 and Edit 3 are not CV-modulated; their stored positions pass to the processor unchanged.
6. **Slot output.** Apply Slot Level (dB gain) and Slot Pan (Centre/% left/right display, gains by the global pan law below) and sum into the slot's Group bus.
7. **Trigger timing.** On every rising slot trigger edge, the port's `retrigger()` is called once on each of the slot's three processors. This applies in One-shot mode, in Loop mode on both the toggle-on and toggle-off edges, and for live-audio slots (where the trigger does not gate the audio; it only retriggers effect timing). It also applies on an empty slot. In Gate mode, `retrigger()` is called only on the rising edge, never repeatedly while the gate stays high. Per-type behaviour inside `retrigger()` follows the shared port's `Effect_Detail.md`: modulation phases reset, grain capture restarts, Stutter and Reverse capture afresh, Talking Modulator and BPM Sync Delay do not rephase, and delay and reverb buffers are never cleared (rephase only, so echoes and tails keep sounding). No other event calls `retrigger()`: changing Play Mode, patching or unpatching live audio, and loading or clearing samples do not retrigger effects.

### Group Summing

- Group A bus sums Slots 1–8 after their level and pan. Group B bus sums Slots 9–16.
- Group Level (dB) applies to each bus. Group outputs tap the bus after Group Level, before the crossfader.

### Group Crossfader and Curves

- Position 0.5 is silence. Let `d` be normalized distance from centre (0 at centre, 1 at the active side extreme). Only the active side is audible.
- **Linear:** active gain = `d`
- **Logarithmic:** active gain = `sqrt(d)`
- **Cut:** active gain rises smoothly from 0 at centre to 1 at `d = 0.25` (smoothstep over the inner quarter), then stays 1.
- The curve is a global context-menu state, default Linear.
- Crossfader CV follows the Crossfire system, exactly: `raw = clamp(V/10, -1, 1)`, `scaled = raw × amount`; Attenuator uses the positive part of `scaled` only, Attenuverter uses bipolar `scaled`; target position is `clamp(knob + contribution, 0, 1)` (unpatched CV contributes 0). The smoothed crossfader state advances per sample with coefficient `clamp(sampleTime × 50, 0, 1)` toward the target, and the curve gains above read the smoothed state. The state initialises to its target at construction, patch load, and Reset. The Group Crossfader quantity displays `<round(p × 100)>% A-to-B`, except at exactly 0.5, where it displays `50% A-to-B, silence at centre`.
- Default knob position is 0% (full Group A), so Group A is audible immediately; Group B is silent until the crossfader moves.

### Pan Law (global, context menu, default Linear)

Pan position `p` runs -1 to 1 left to right, applied per slot:

- **Linear:** `p < 0`: L = 1, R = 1 + p. `p >= 0`: L = 1 - p, R = 1.
- **-3 dB:** theta = (p + 1) × π/4. L = cos(theta), R = sin(theta).
- **-6 dB:** L = cos²(theta), R = sin²(theta).

### Master Section

1. Group crossfader output (Group A and Group B buses blended by curve gains).
2. Master Level and Master Mute, combined in one smoothed gain state: per sample the state advances with coefficient `clamp(sampleTime × 50, 0, 1)` (FD16, `fd16/src/Fd16.cpp:700`) toward the target linear gain (Master Level dB-to-linear where −90 dB is exactly 0, multiplied by 0 when Muted). The state initialises to its target at construction, patch load, and Reset (never to 1.0).
3. Master Output Protection: `10 × tanh(signal / 10)` per side, default On, applied last.
4. Outputs sanitized.

### Tempo Source

- Default tempo is global Rack BPM. As-built note (2026-12-09): the Rack SDK version this project builds against exposes no public transport-BPM call (verified in the SDK headers, as with Crossfire), so the global fallback currently resolves to the locked 120 BPM guard value whenever no valid derived tempo clock is active. Surfacing the real transport BPM is a one-line change if a future SDK exposes it; the derived-clock path is unaffected.
- The shared **Tempo Clock Input** has a **Tempo Clock Division** selector knob (snap positions Quarter, 8ths, 8th triplet, 16ths, 16th triplet, 32nds, 32nd triplet, 64ths pulses per beat, default 16ths) placed immediately after it in tab order; the label strings are locked verbatim exactly as listed. With the default 16ths setting, ordinary sequencer clocks need no setting.
- Tempo-clock state machine (locked): edges are standard Rack Schmitt-trigger rising edges on channel 1 only (a polyphonic cable uses channel 1; other channels are ignored). The first edge only records the time; no interval exists yet and global Rack BPM remains in effect. Each later edge measures the interval since the previous edge. Derived BPM is `60 / (interval seconds × pulses per beat)`, clamped to 30–300, held until the next valid edge, with no averaging (jitter passes through for one interval).
- Validity: the held derived BPM remains valid while the time since the last edge is no more than twice the last measured interval. After that the clock is treated as stopped and global Rack BPM applies. If a new interval is more than twice the previous interval, that gap interval is discarded: the edge only re-records the time, derived tempo stays invalid, and the following edge measures a fresh interval.
- Changing the Tempo Clock Division recomputes the held BPM immediately from the last interval with the new pulses-per-beat value, if a valid interval exists and is still inside its window; otherwise the next edge sets it. Unpatching the Tempo Clock Input clears derived state immediately; the first edge after repatching only records the time.
- Delivery: once per process block, before the processors run, the effective BPM is pushed with `setTempo`. The effective BPM is the valid derived value if one exists, otherwise global Rack BPM. The delivered value is clamped to 30–300 from either source; a non-finite or zero global BPM is treated as 120. Each tied effect applies a new BPM at its own next timing boundary or tap, as the port code defines; a BPM change does not restart a Stutter or Reverse cycle already in progress. Slot triggers do not affect tempo derivation.
- Used by tempo-synced effects. Slot trigger retriggering follows the uniform rising-edge rule in Trigger timing above, independently of the global tempo phase. Detailed per-effect divisions come from the Electribe FX Rack Port specifications.

## Context Menu

Menu order:

1. **Load Sample** submenu: Group A submenu (Slots 1–8), Group B submenu (Slots 9–16). Each item opens the WAV file dialog for that slot. Labels show the loaded sample name with `(replace...)`, or `Load sample...` when empty.
2. **Clear Sample** submenu: Group A and Group B submenus with one Clear item per slot.
3. **Group Crossfader Curve** submenu: **Linear**, **Logarithmic**, **Cut**. The current choice is the checked item. Default Linear.
4. **Pan Law** submenu: **Linear**, **-3 dB**, **-6 dB**. The current choice is the checked item. Default Linear.
5. **Reset module to defaults**.

Curve and Pan Law persist in patch JSON, reset to Linear on Reset module to defaults, and menu changes are wrapped in undo history like other menu state changes.

Chord-style factory presets are not part of this module. Rack's built-in Preset menu still provides full-module user presets via Save As.

## JSON Save/Load (Patch)

Parameter values are saved by Rack automatically. Custom state saved by the module:

- Per-slot sample paths (16 absolute path strings; empty only after deliberate Clear or Reset, retained when the file is missing)
- Per-slot sample relative paths (16 strings, relative to the patch folder, e.g. `Samples/kick.wav`; empty when none). New field; old patches may not have it.
- Per-slot play modes and pitch values (editor aliases write back to these arrays)
- Per-slot, per-processor effect data: selector index 0–18 (0 = Off, 1–18 map to port types 0–17), mix, Edit 1, Edit 2, and Edit 3 normalized positions (16 × 3 × 5 values)
- Global crossfade curve and pan law
- Group crossfader mode/amount are parameters, saved by Rack

On patch save: when the patch has a known saved path, Sample Jockey copies loaded slot samples into `<patch folder>/Samples/` as needed (portable copy) and writes `sampleRelativePaths` plus the absolute `samplePaths` fallback. No audio is embedded in JSON. If the patch is unsaved or a copy fails, save still completes and the absolute path fallback remains.

On patch load: Rack restores saved param values first, then validate and clamp all custom values. For each slot, try `sampleRelativePaths` resolved against the current patch folder first, then fall back to `samplePaths` (absolute). Missing files retain their stored path(s) with no buffer loaded. Then overwrite the editor params from the custom stored arrays for the restored selected slot (the stored arrays are the authority), reset all sync trackers so the first sync reloads cleanly, and refresh the status field.

On reset: restore every locked default, unload all samples and clear retained sample paths/relative paths, clear all effect assignments to Off, set Slot selector to 1, and reset all sync trackers. Reset does not delete sample files from disk.

## Defaults

- All slots empty, Play Mode One-shot, Pitch 0 semitones
- All processors Type Off, Mix 50%, Edit 1 and Edit 2 at 64/127 (about 0.504), Edit 3 at 0.5
- Slot Levels and Pans 0 dB / Centre for every slot
- Group Crossfader full Group A, curve Linear, pan law Linear, Crossfader CV Off at 100% amount
- Group A and Group B Levels 0 dB
- Master Level 0 dB, Master Mute Off, Master Output Protection On
- Tempo from global Rack BPM, no tempo clock patched
- Selected Slot 1

## Accessibility (RackAccess)

- Standard Rack widgets, params, ports, and menus only for controls. The status display is a read-only `ui::TextField` following Map23.
- Explicit names throughout: `Slot 3 Trigger Input`, `Slot 3 Pitch CV Input`, `FX 1 Type` in the selected-slot editor, `Group A Level`, `Group Crossfader CV Mode`, and equivalents.
- Tab order: Status field, Slots 1–16 each complete (Trigger, Audio In, CV 1, CV 2, CV 3, Pitch CV, Level, Pan), Selected-slot editor (Slot, Pitch, Play Mode, FX 1–3 Type/Mix/Edit 1/Edit 2/Edit 3), Group section (Group A Level, Group B Level, Group Crossfader, Crossfader CV Input/Mode/Amount, Tempo Clock Input, Tempo Clock Division), Master section (Level, Mute, Master Output Protection), Outputs (Group A Left, Group A Right, Group B Left, Group B Right, Master Left, Master Right).
- Sample loading and clearing are standard menu items opening standard file dialogs. No drag-and-drop or hidden-gesture loading.
- All parameters are MIDI-mappable via MIDI-Map and ConFlyp-compatible. CV and trigger inputs are ordinary Rack ports.
- No visual-only information: there is no waveform display, and sample/effect state is readable from the status field, editor params, and context menu labels.

## Not Included (Out of Scope for v1)

- Tempo-synced time-stretching or loop slicing to BPM
- Per-slot audio outputs
- A physical MIDI input or MIDI device selection
- Clipboard/Finder paste loading (macOS-specific)
- Per-effect DSP algorithms beyond porting the Electribe FX specifications in the following effects session

## Amendment — Polyphony (2026-12-14, design ready, not queued)

See `SampleJockey_Polyphony_Amendment.md`: global poly allocation
(Distribute/Broadcast) across the 16 mono slots via appended Poly
Pitch/Gate inputs, mono-override exclusion, Play-Mode rules under
poly, `polyRouting` JSON. Written and ready for the build queue;
**not queued and not authorised for build yet**.

## Amendment — Play Buttons, Trigger Groups, MIDI (2026-12-14)

See `SampleJockey_Buttons_MIDI_Amendment.md`: 16 appended slot
play-button params and 8 trigger-group button params in a widened
right-end panel bank, 8 assignable trigger groups (multiple
membership, menu checklists, `triggerGroups` JSON masks), group CV
trigger jacks, and fixed MIDI mapping (notes 36–43 groups,
44–59 slots) with ConFlyp/MIDI-Map override via the button
parameters. Design ready; **not queued yet**.

## Amendment — Record, Speed, Slicing, Sequencing (2026-12-14)

See `SampleJockey_Record_Slicing_Sequencing_Amendment.md`: record
live audio into slots (threshold/overdub/monitoring), independent
Speed + Link, Reverse playback, loop trim, clipboard paste loading,
Break-Mangler-style slicing (Equal/Transient/Manual, Slice CV per
slot, pitch-selected vs trigger-stepping live selection), and a
single-pattern-per-slot sequencer (64 steps, focused step editor).
Design ready; **not queued yet**.

## Amendment — Global Slot Crossfade A/B (2026-12-20)

See `SampleJockey_Slot_Crossfade_Amendment.md`: one global post-effects
slot crossfade pair (Crossfade Slot A/B, Position, CV Input/Mode/Amount)
with selected-slot context-menu assignment, routed through normal
Group/Master output path with no double-mixing. Design ready; **not queued
yet** (build only on explicit owner go-ahead).
