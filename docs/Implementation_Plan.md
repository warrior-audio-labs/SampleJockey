# Sample Jockey - Implementation Plan

This plan implements `docs/Module_Specs.md`. Detailed per-effect DSP (the 18 shared-port algorithms — the 16 ESX types plus Stutter and Reverse — ported to per-sample Rack processing, exact Edit ranges, and per-effect trigger behaviour) is implemented in the following effects session from `/Users/studiomac/Documents/open code projects/Electribe FX Rack Port` specifications, vendoring pinned port v2 (`kFxRackPortVersion = 3`). This plan covers the complete module architecture with effect processors as defined interfaces.

## Phase 1: Project Scaffold

1. Create plugin project directory `Sample Jockey/` with `src/`, `res/`, `docs/`.
2. Create `src/plugin.hpp`, `src/plugin.cpp`, `src/SampleJockey.cpp`.
3. Create `res/SampleJockey.svg` targeted in Phase 6.
4. Create `Makefile` following FD16 conventions (includes `presets` distributable wildcard for future use; no factory presets ship in v1).
5. Create `plugin.json`: slug `SampleJockey`, brand Warrior Audio Labs, one module `SampleJockey`.
6. Verify `make -j4 RACK_DIR="$HOME/Rack-SDK"` compiles with an empty module.

## Phase 2: Portable WAV Decoding and Sample Buffers

1. Vendor the single-header **dr_wav** decoder in `src/`, wrapped by `src/SampleDecoder.hpp` (pinned; no substitute decoder). Do not use macOS AudioToolbox, following the cross-machine requirement and departing from the older sampler projects' loaders for this reason. The wrapper returns the decoded buffer or one failure category (unsupported WAV format / file too long / could not read file) for the status display.
2. Define `SampleBuffer` following DrumSampler's pattern in `/Users/studiomac/Documents/open code projects/warrior audio drum sampler project/src/Sample.hpp` (struct lines 8–16, cubic accessor lines 37–60), adapted: storage is always stereo float `left`/`right` vectors of equal frame count, plus native `sampleRate`, native channel count (1 or 2, for status), `path`, `name`, and `loaded()`. Playback always uses the cubic Catmull-Rom accessors from that reference (endpoint-clamped neighbours), never the linear pair and never a toggle.
3. `loadSlot(slot, path)` runs on the UI thread from the context menu: decode via the wrapper and validate exactly per `Module_Specs.md` Sample Loading (WAV, PCM16/24 or float32/64, any rate above 0, 1–2 channels, 1–2,000,000 frames; compressed, 8-bit, 32-bit-integer, over-2-channel, zero-frame, zero-rate, RF64/W64, and truncated-before-header-count files rejected with the matching category), then swap the buffer into the slot under the module mutex. Rejected files leave the previous buffer and all playback state unchanged. On a successful swap, reset that slot's position to 0 and clear its playing flags (in Gate mode with the gate currently high, the new sample restarts from the beginning immediately; the audio thread picks this up from the gate level). Clearing a slot (menu) likewise resets position and flags; patched live audio is unaffected.
4. Voices read the current buffer through a locked shared snapshot per process block. No decoding or allocation on the audio thread. Per engine sample: cubic-read at the current double position, advance by `(nativeRate / engineRate) × pitchRate`; loop wrap by frame-count remainder (fmod-equivalent, multi-wrap safe); One-shot/Gate stop at the frame count; no loop crossfade or end fade in v1.
5. Mono files duplicate the mono channel into both sides at decode time (native channel count retained for display). The 2,000,000-frame per-slot limit is the only memory cap in v1.

## Phase 3: Parameter and Port Registration

Register per `Module_Specs.md`:

1. Enums: `ParamId`, `InputId`, `OutputId` (no lights in v1; `LIGHTS_LEN` = 0).
2. Per-slot params (x16): Level (GainDb quantity, -90 to +90 dB), Pan (FD16-style PanParamQuantity displaying Center/percent left/right).
3. Editor params: Selected Slot (snap, displays `Slot N`), Pitch (snap semitones -24 to +24), Play Mode (snap switch One-shot/Loop/Gate), and per processor Type (snap, Off plus 18 types with display names), Mix (%), Edit 1, Edit 2, Edit 3. Edit quantities are dynamic per-type quantities implementing the locked Edit Quantity Table in `Module_Specs.md` (real-world displays from normalised positions; plain canonical 0–127 while Off or while Edit 3 is unused).
4. Group/master params: Group A/B Level (GainDb), Group Crossfader (0–1 A-to-B percent display), Group Crossfader CV Mode (CKSSThree Off/Attenuator/Attenuverter), CV Amount (%), Master Level (GainDb), Master Mute, Master Output Protection.
5. Inputs per slot (x16): Trigger, Audio, CV 1, CV 2, CV 3, Pitch CV. Plus Group Crossfader CV and Tempo Clock.
6. Outputs: Group A L/R, Group B L/R, Master L/R.

## Phase 4: Module State, Editor Sync, and DSP

State:

- Per-slot sample buffers (shared pointers), paths, play modes, pitches, level/pan params are Rack params, playing positions (double per slot), loop/gate playing flags.
- Per-slot per-processor stored effect data: selector index 0–18 (0 = Off, 1–18 map to port types 0–17), mix, Edit 1, Edit 2, and Edit 3 normalized positions — arrays indexed `[16][3]`, with the editor params as aliases for the selected slot. Sync copies the Tracker Seq focused-cell pattern exactly: `syncFocusedCellParams()` in `/Users/studiomac/Documents/open code projects/tracker seq project/src/TrackerSeq.cpp:1486-1600`, called from `process()` (line 1640 there). Sample Jockey's `syncEditorParams()` runs once at the start of each `process()` sample under the data lock, before slot DSP. Trackers: `lastSelectedSlot` init −1, integer trackers for Pitch/Play Mode/Type, float trackers for Mix and Edit 1–3 per processor. Selection changed: update module selected slot first, `setValue` all editor params from stored arrays, set trackers to loaded values, return with no write-back. Selection unchanged: compare each param to its tracker (sanitise non-finite to tracker), store differences into the selected slot's arrays (stored type first on Type change, so dynamic Edit quantities reformat immediately). Direct `setValue` only, no undo history for sync loads.
- Effect processor instances: 48 processor objects (16 slots × 3), each holding type state and DSP state for its type. Type and edits are set together through the port's `setParams(portTypeIndex, edit1Normalized, edit2Normalized, edit3Normalized)`; `setType` is not called separately. Buffers are prepared for the current type only: `prepare(typeIndex, sampleRate)` runs on the UI thread (construction — Off processors prepared as port type 0 Chorus/Flanger and bypassed; pending type-change prepares drained in widget `step()` under the data lock; sample-rate-change reprepares for all 48 at current types). Editor sync detecting a type change in `process()` sets a per-processor pending-prepare flag plus desired type and never calls `prepare()` on the audio thread; the processor keeps running its previous type until the UI drain calls `prepare` (allocate + reset that processor only), after which the next block's `setParams` applies at the already-current type with no second reset. No audio-thread allocation ever. Worst-case memory is per-selected-type (all-48-Reverse ≈270 MB at 44.1 kHz), never reserved for unused types. The effects session defines each type's state caps within this strategy.
- Global curve and pan law context state, tempo state (last edge time, last clock interval, held derived BPM with validity while age is at most twice the last interval, Tempo Clock Division selector value in pulses per beat 1, 2, 3, 4, 6, 8, 12, 16 with default 4 = 16ths), group crossfader smoothed state if needed for click-free CV changes following Crossfire practice.

DSP per sample, following `Module_Specs.md` order:

1. Per slot: source select by audio-input patch detection (`isConnected()`), sample playback with native-rate ratio × pitch ratio (pitch from editor value plus Pitch CV × 12, clamped ±48 semitones effective), interpolation from the sample buffer. While live audio is patched, freeze (do not advance) that slot's sample position and flags without resetting them; resume them on unpatch, exactly per the lifecycle rules in `Module_Specs.md`.
2. Slot trigger handling by play mode (Schmitt edge for One-shot/Loop toggle, level for Gate), with sample-state effects per `Module_Specs.md` (Loop toggle-off and Gate fall stop immediately with position 0; Play Mode change stops playback; empty-slot edges change no sample state; edges while live-patched change no sample state). On every rising trigger edge, call the port `retrigger()` once on each of the slot's three processors: One-shot and Loop (both toggle edges) and live-audio slots included, empty slots included, and Gate mode on the rising edge only — never repeatedly while the gate is held. No other event calls `retrigger()`.
3. Serial processors 1–3 with per-processor Mix blending and CV 1–3 additively modulating Edit 1 normalized positions (clamped 0–1) when connected.
4. Slot Level gain (dB to linear via the copied FD16 `GainDbParamQuantity` mapping, −90 dB = 0 linear, `-inf dB` display at minimum) and Pan gains by the global pan law (FD16 `PanParamQuantity` copied exactly, `fd16/src/Fd16.cpp:32-42`), summed into the group bus.
5. Group Level, group taps to outputs, group crossfader with global curve gains reading the smoothed crossfader state (exact CV formula, `clamp(sampleTime × 50, 0, 1)` coefficient, and initialise-to-target rules in `Module_Specs.md`).
6. Master smoothed level/mute gain (same coefficient; target is level-linear × mute, −90 dB = 0 linear; state initialises to target at construction/load/reset, never 1.0), protection `10 × tanh(x/10)` last, outputs sanitized.

Tempo:

- Global Rack BPM fallback; Tempo Clock Input standard Schmitt rising edges (channel 1 only) implementing the locked state machine in `Module_Specs.md` Tempo Source: first edge records time only, later edges measure intervals, derived BPM = 60 / (interval × selected pulses per beat) clamped 30–300 and held, valid while age since the last edge is at most twice the last interval, gap intervals longer than twice the previous interval discarded, division changes recompute from the last interval, unpatch clears derived state. Once per process block, call `setTempo(effectiveBpm)` on the processors before processing, where the effective BPM is the valid derived value otherwise global (delivered value clamped 30–300; non-finite or zero global treated as 120). The Tempo Clock Division selector defaults to 16ths so ordinary sequencer clocks read correctly. Verify the exact global BPM SDK call from the SDK headers in Phase 1.

## Phase 5: Context Menu

Standard Rack menu items:

1. **Load Sample** submenu: Group A submenu (Slot 01–08 items) and Group B submenu (Slot 09–16 items). Labels follow Drum Sampler: `Slot NN: Load sample...` when empty, `Slot NN: <name> (replace...)` when loaded, `Slot NN: <name> (missing...)` when a path is retained but the file is missing. Rebuilt every time the submenu opens so names are current. Each item opens the WAV file dialog (filter: WAV) and calls `loadSlot`, which sets the transient status result message (Loaded / Load failed with reason category) per `Module_Specs.md`.
2. **Clear Sample** submenu: Group A and Group B submenus with one Clear item per slot, unloading that slot's buffer and retained path, resetting playback state, and setting the transient `Cleared Slot NN` status message. A slot's Clear item is disabled while the slot has neither a loaded buffer nor a retained path; it is enabled for loaded and missing-file slots.
3. **Group Crossfader Curve** submenu with **Linear**, **Logarithmic**, **Cut** items (current choice checked), and **Pan Law** submenu with **Linear**, **-3 dB**, **-6 dB** items (current choice checked). Both default Linear, persist in JSON, and reset to Linear on module reset.
4. **Reset module to defaults** with `history::ModuleChange` undo wrapping, following FD16's pattern for menu state changes. Curve and Pan Law menu changes use the same undo wrapping.

## Phase 6: Widget and Panel Layout

1. `SampleJockeyWidget` with screws at four corners.
2. Status field: read-only `ui::TextField` subclass following Map23 (`ReadOnlyTextField`), placeholder `Current Slot`, added first so it is first in tab order. Widget `step()` updates locked text from `module->getStatusText()` only on change. `getStatusText()` implements the locked formats in `Module_Specs.md` (selected-slot duration/native-rate format, missing-file format, and transient load-result message with precedence until the selector changes, another load/clear occurs, or reset).
3. Slot columns 1–16 in order, each: Trigger input, Audio input, CV 1 input, CV 2 input, CV 3 input, Pitch CV input, Level knob, Pan knob.
4. Selected-slot editor: Slot selector, Pitch knob, Play Mode selector, then FX 1, FX 2, FX 3 blocks (Type, Mix, Edit 1, Edit 2, Edit 3).
5. Group section: Group A Level, Group B Level, Group Crossfader, Crossfader CV input, CV Mode, CV Amount, Tempo Clock Input, Tempo Clock Division knob.
6. Master section: Master Level, Master Mute, Master Output Protection.
7. Outputs: Group A Left/Right, Group B Left/Right, Master Left/Right.
8. Panel: single ultra-wide panel at standard 3U height, approximately 60 HP as a starting target only. Draw the SVG within the locked arrangement and spacing rules in `Module_Specs.md` (status row at top; sixteen numbered slot columns on the left labelled Group A/B, each column Trigger/Audio/CV1/CV2/CV3/Pitch CV/Level/Pan top-to-bottom; right block editor, Group, Master, outputs top-to-bottom; at least 2 mm clear between footprints; standard widget sizes only; four corner screws). Exact coordinates and label positions are the builder's Phase 6 invention within those rules. SVG coordinates must match code positions. If the spacing proof needs more width, grow to the next whole HP instead of shrinking controls, and record the final exact HP in `Module_Specs.md` and `README.md` after drawing.

## Phase 7: JSON Save/Load and Reset

- `dataToJson()`: sample paths (16 absolute retained paths, empty only after deliberate Clear/Reset), play modes (16), pitches (16, editor-alias backing arrays), per-slot per-processor effect data (selector index 0–18, mix, Edit 1, Edit 2, Edit 3 normalized positions), global curve, pan law. Per-slot Level/Pan and all editor/group/master params persist through Rack's normal param serialization.
- `dataFromJson()`: Rack restores saved param values first; then clamp everything, reload each existing sample file on the calling thread (missing files retain their stored path with no buffer loaded, distinct from deliberately empty slots), overwrite the editor params from the custom stored arrays for the restored selected slot (stored arrays are the authority over hand-edited editor param values), and reset all sync trackers (`lastSelectedSlot` = −1, last-values unset) so the first `process()` sync reloads cleanly with no write-back into the wrong slot. Dynamic Edit quantities format from the stored types after this load. Clear playing positions and effect states.
- `onReset()`: restore all locked defaults, unload all samples and clear all retained sample paths, clear effect assignments to Off, Slot selector to 1, Group Crossfader to full Group A, curve and pan law to Linear, and reset all sync trackers.

## Phase 8: Debug and Stability Sweep

- No audio-thread allocations. Decoding only from menu actions under lock; voices read swapped buffers without allocating.
- Every parameter, CV result, JSON value, and preset value clamped before use. Sample positions clamped to buffer bounds at every read, including pitched-down long playback and loop wrap.
- Effect processor state resets on type change to avoid artifacts, following the Electribe FX precedent.
- Group and master outputs sanitized every sample. Crossfader and level changes smoothed where abrupt steps could click, following FD16/Crossfire practice.
- JSON loads with missing sample files, mistyped fields, or out-of-range values cannot crash and leave slots empty rather than partially loaded.

## Phase 9: Accessibility Review

- Tab order exactly as specified: status field, slot columns complete per slot, editor group, group section, master section, outputs.
- Status field is a real tabbable read-only text field; sample names and effect types are also in context-menu labels.
- All editor quantities display real units or named positions (dB, %, semitones, effect type names, Edit units per type from the Electribe FX specs).
- No waveform display or other visual-only information is required for any function.
- All parameters are standard Rack params: MIDI-mappable via MIDI-Map and ConFlyp-compatible.

## Phase 10: Compile and Test Build

1. `make -j4 RACK_DIR="$HOME/Rack-SDK"` - verify clean compile.
2. `make dist RACK_DIR="$HOME/Rack-SDK"` - create test build.
3. Package and install only with user permission. No build number in test-build filenames.

## Estimated Counts

- Parameters: per-slot 2 × 16 = 32, editor 3 + 15 = 18, group 6 (including Tempo Clock Division), master 3. Total 59.
- Inputs: per-slot 6 × 16 = 96, group crossfader CV 1, tempo clock 1. Total 98.
- Outputs: 6. Lights: 0.

## Files to Create

- `Sample Jockey/src/SampleJockey.cpp` - module logic + widget
- `Sample Jockey/src/SampleDecoder.hpp` - pinned dr_wav decoder wrapper
- `Sample Jockey/src/FxRackPort.hpp`, `Sample Jockey/src/FxRackPort.cpp` - vendored shared port v3 (pinned, `kFxRackPortVersion = 3`)
- `Sample Jockey/src/plugin.cpp`, `Sample Jockey/src/plugin.hpp`
- `Sample Jockey/res/SampleJockey.svg`
- `Sample Jockey/Makefile`
- `Sample Jockey/plugin.json`

The effects session vendors the pinned shared port v3 files listed above under `Sample Jockey/src/`; per-effect DSP behaviour follows the Electribe FX Rack Port specifications. No stub processors or placeholder DSP behaviour are built.

## Testing Checklist

- [ ] Module loads in VCV Rack without errors with locked defaults
- [ ] WAV files load into slots from the context menu, showing names and replace behaviour; mono and stereo, 16-bit, 24-bit, and float decode correctly; non-44.1 kHz files play at correct pitch; oversized files are rejected leaving prior contents intact
- [ ] Sample missing on patch load leaves that slot empty without errors
- [ ] Trigger plays samples in One-shot, Loop, and Gate modes; retrigger restarts one-shots; pitch knob and Pitch CV track at 1V/octave within ±48 semitones effective
- [ ] Patched audio input replaces the sample for that slot; unplugging restores sample playback; a rising trigger edge retriggers each processor once for live slots without gating audio, and a held Gate does not retrigger repeatedly
- [ ] CV 1–3 modulate the correct processor Edit 1 values additively with clamping; unpatched leaves knob values unchanged
- [ ] Selected-slot editor loads and writes back pitch, play mode, and all effect settings per slot without disturbing other slots
- [ ] Group A/B levels, group outputs, crossfader curves (all three, silence at centre), and crossfader CV modes work as specified
- [ ] Pan laws produce the specified centre and extreme gains per slot
- [ ] Master level degrades to silence at -inf, mute silences, protection limits boosted master peaks last
- [ ] Tempo clock overrides global BPM for tempo-synced effects and falls back cleanly
- [ ] Patch save/load restores samples, effect assignments, group/master state, curve, and pan law; reset restores defaults and unloads slots
- [ ] RackAccess tabs in the locked order, reads the status field, slot names in menus, and real-unit values throughout
- [ ] MIDI-Map can map all parameters and ConFlyp can target all parameters by name
- [ ] Polyphony amendment (when authorised): appended Poly Pitch/Gate inputs, Distribute/Broadcast allocation with mono-override eligibility, Play-Mode rules under poly, `polyRouting` JSON, panel/SVG additions + audit — see `SampleJockey_Polyphony_Amendment.md` (design ready, NOT queued yet)
- [ ] Buttons/MIDI/Trigger-Groups amendment (when authorised): 24 appended button params, 8 group CV jacks, right-end bank panel widening, group membership masks JSON, MIDI device/channel menus + fixed 36–43/44–59 mapping, ConFlyp-overridable button params — see `SampleJockey_Buttons_MIDI_Amendment.md` (design ready, NOT queued yet)
- [ ] Record/Slicing/Sequencing amendment (when authorised): live record-to-slot (threshold/overdub/monitoring), Speed+Link, Reverse, loop trim, clipboard paste, slicing (Equal/Transient/Manual points, Slice CV per slot, pitch-vs-stepping selection), single-pattern-per-slot sequencer + step editor + patterns JSON — see `SampleJockey_Record_Slicing_Sequencing_Amendment.md` (design ready, NOT queued yet)
- [ ] Global Slot Crossfade A/B amendment (when authorised): one global post-effects crossfade pair (Slot A/B, Position, shared CV input/mode/amount), selected-slot context-menu assignment (A/B/clear), normal Group/Master routing with no double-mixing, append-only IDs/JSON defaults, contiguous tab order, no regressions — see `SampleJockey_Slot_Crossfade_Amendment.md` (design ready, NOT queued yet)

## Addendum — Portable patch-folder samples (approved design, build next)

Implements the "Portable patch-folder samples (cross-machine)" spec in `docs/Module_Specs.md`.

1. **State:** add `sampleRelativePaths[SLOTS]` (string) alongside existing `samplePaths[SLOTS]`. Keep absolute path fallback.
2. **Save (`dataToJson`):** when `APP->engine->getPatchPath()` is non-empty, compute patch dir. For each loaded slot with a source path/file, copy to `<patchDir>/Samples/<basename>` if needed (skip if already inside target; disambiguate same-basename/different-file with a short stable hash suffix). Write `sampleRelativePaths` as `Samples/<filename>` and keep `samplePaths` absolute. If unsaved/copy fails, keep absolute only; never fail save.
3. **Load (`dataFromJson`):** read both arrays (missing `sampleRelativePaths` = old patch). For each slot try relative (resolved against patch dir when known) then absolute. Preserve missing-file semantics (retain paths, no buffer).
4. **Menu/Clear/Reset:** clear both paths on Clear/Reset; never delete files. Status labels may use basename from either path.
5. **Safety:** no audio-thread allocation; file IO only on UI/save/load paths; sanitize paths/JSON; cross-platform path joins via `system::join/getDirectory`; no crashes on missing/invalid paths.
6. **Sweeps:** full bug/accessibility/stability/reliability/cleanup sweeps before marking complete. Verify old patches (absolute-only) still load.
