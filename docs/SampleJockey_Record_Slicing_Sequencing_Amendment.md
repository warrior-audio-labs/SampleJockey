# Sample Jockey — Record, Speed, Slicing, and Sequencing Amendment

Amendment to `Module_Specs.md`, `Implementation_Plan.md`, and
`Accessibility_Notes.md`, companion to
`SampleJockey_Polyphony_Amendment.md` and
`SampleJockey_Buttons_MIDI_Amendment.md`. Design complete
2026-12-14 (owner decisions: bundle from the Break Mangler
comparison — live recording into slots, independent Speed,
reverse playback, loop trim, clipboard loading — plus Break
Mangler slicing and a simplified single-pattern-per-slot
sequencer; dedicated Slice CV inputs). **Ready for the build
queue; not yet queued and not authorised for build.** Technologies
are reused from the suite's own Break Mangler implementation
patterns (same author suite); no third-party code is copied.

## 1. Record live audio into a slot

- Editor switch **Slot Record** {Off, On} (selected slot): On
  starts capture from the slot's Audio Input (mono, resampled to
  the engine rate into a float buffer); On→Off commits the buffer
  as the slot's sample (replacing any loaded file; the slot's
  stored path becomes none — recorded takes are runtime-only and
  do not survive patch reload, documented limitation).
- **Record Threshold** (global, dB −60…0, def −40, in the Group/
  Master panel area): while Record is On but capture has not yet
  triggered, capture starts when input level crosses the threshold
  (threshold-armed, Break Mangler pattern).
- **Pre-roll (auto-detect attack preservation, frozen):** each
  recording slot keeps a rolling 100 ms ring buffer of its audio
  input while armed; capture begins from the ring buffer at the
  threshold crossing, so the attack transient is never clipped by
  the detector. Applies to both manual Record and Auto Record.
- **Auto Record** global switch (def Off, owner decision
  2026-12-14): On = hands-free auto-detect recording — any slot
  with audio patched automatically starts capture on threshold
  crossing (with pre-roll) and automatically commits the take
  after the input stays below threshold −6 dB for 500 ms. Off
  (default) = manual Slot Record toggles only (threshold still
  gates capture start while armed). Auto Record never captures
  from a slot with no audio patched, and a manual Record toggle
  during an auto take commits immediately.
- **Overdub** global switch (def Off): On mixes new capture into
  the existing buffer instead of clearing it first.
- **Input Monitoring** global switch (def Off): On passes the live
  input through the slot while recording (otherwise the slot is
  silent while armed/capturing until commit).
- Recording uses the existing live-audio slot path (FX processors
  remain in circuit for monitoring; capture is pre-FX dry input).

## 2. Independent Speed (+ Link), Reverse, loop trim (editor, per slot)

Appended editor params (selected-slot editor, stored per slot):

- **Slot Speed** (log ×0.25–×4, def ×1, spoken multiplier):
  playback advance multiplier. Effective advance =
  `nativeRate/engineRate × speed × pitchRate`, pitchRate from
  Pitch knob + Pitch CV/poly pitch as today.
- **Slot Link Speed/Pitch** switch {Off, On} def Off: On →
  effective speed = pitchRate only (Speed knob ignored, quantity
  speaks the effective multiplier).
- **Slot Reverse** switch {Off, On} def Off: sample playback runs
  backwards (position advances negatively from the end; loop
  region reversed likewise).
- **Slot Loop Start** (%), **Slot Loop End** (%), **Slot Loop
  Crossfade** (% 0–50 of region): loop region for Loop/Gate modes
  (and slice bounds intersection in §3); One-shot ignores trim
  (whole sample). Crossfade blends the wrap point.

## 3. Slicing (per slot, editor params appended)

- **Slot Slice Count** (snap 2–64, def 16), **Slot Slice Mode**
  selector {Off, Equal, Transient, Manual} (def Off = whole-sample
  behaviour unchanged).
- Slice points: Equal = even division (Break Mangler pattern);
  Transient = energy-jump detection over the buffer at the global
  **Transient Threshold** (×1.0–×5.0, def ×1.5, appended global
  param), falling back to equal spacing if fewer than Count
  transients are found; Manual = equal points trimmed by Loop
  Start/End in v1 (per-point manual editing deferred, documented
  deviation — mode retained for stored-pattern compatibility).
- **Slice CV input per slot** (appended input
  `SLOT{n}_SLICE_CV_INPUT`, "Slot N Slice CV Input"): 0–10 V maps
  linearly across the slice range (0 V = slice 1, 10 V = last
  slice, quantized); patched Slice CV takes precedence for slice
  selection; Pitch CV still transposes playback.
- **Live slice selection (owner-decided):** pitch-selected first —
  a patched Pitch CV or assigned poly note quantizes across the
  slice range (note's semitone offset from the slot's pitch knob
  reference selects evenly, builder mapping frozen in code);
  otherwise trigger-stepping: each trigger (mono Trigger, button,
  group toggle/CV/MIDI, poly note-on without pitch variation)
  advances the slot's slice pointer by one (wrapping) and plays
  that slice. A pitch-selected play sets the pointer to the
  selected slice. Pattern steps (§4) reference slices directly.
- Slice playback respects Speed/Link, Reverse (slice audio itself
  reversed within its bounds), loop trim intersection, and the
  slot's Play Mode gate/one-shot semantics per slice.

## 4. Single-pattern sequencer (per slot)

- **Slot Pattern** switch {Off, On} def Off (editor). When On and
  Tempo Clock Input pulses arrive, the slot advances one pattern
  step per clock pulse (unpatched clock = pattern still; no
  internal BPM transport in v1). Pattern length per slot:
  **Slot Pattern Length** (snap 1–64, def 16).
- **Steps (stored per slot, 64 steps):** Slice Index (0–63,
  clamped to slice count / whole sample), Pitch (−24…+24 st added
  to slot pitch), Volume (%), Reverse (step-local), Repeat
  (1–8 retriggers within the step), Probability (%, random skip),
  Mute. Edited via appended step-editor params (Step Slice, Step
  Pitch, Step Volume, Step Reverse, Step Repeat, Step
  Probability, Step Mute) writing directly to the selected step
  of the selected slot (no Apply button; selected-slot editor
  sync pattern), plus a **Step selector** (snap, speaks
  step-in-bar/bar wording inside the step name via quantity).
- Step playback triggers the slot's slice/sample through its
  existing path (FX retrigger once per step, repeats retrigger
  processors per repeat count); live button/CV/MIDI/poly triggers
  still play immediately and do not reset the pattern position.
- Storage: additive JSON key `"patterns"` (per slot: length +
  64 step objects; absent in old patches = defaults, pattern Off).
  No banks in v1 (single pattern per slot, owner decision).

## 5. Clipboard paste loading

Per-slot load menu gains **Paste file path from clipboard**
(guarded cross-platform helper, suite Melody/Drums pattern:
macOS pasteboard, Windows, Linux xclip/wl-paste where available;
unavailable = spoken status refusal, picker unchanged). This
supersedes the original spec's blanket avoidance of clipboard
loading, now that a guarded cross-platform pattern exists in-suite.

## Parameters/inputs summary (append-only)

Params appended after the Buttons/MIDI amendment params: Slot
Speed, Slot Link, Slot Reverse, Slot Loop Start/End/Crossfade,
Slot Slice Count, Slot Slice Mode, Slot Record, Slot Pattern,
Slot Pattern Length, Step Selector, Step Slice, Step Pitch, Step
Volume, Step Reverse, Step Repeat, Step Probability, Step Mute,
Record Threshold (global), Transient Threshold (global),
Overdub (global switch), Input Monitoring (global switch),
Auto Record (global switch, def Off) —
builder confirms final enum order/count against the then-current
enum end at build. Inputs appended: 16 × Slice CV (after the
poly/buttons amendment inputs). All old patches load with defaults
(slicing Off, pattern Off, speed ×1, reverse Off, full loop range).

## Implementation steps (when authorised)

1. Append params/inputs + editor sections (Record/Speed in
   selected-slot editor; step editor fields; globals near Group/
   Master), panel additions in existing free panel area or widened
   panel (builder audit decides, positions of existing controls
   unmoved where possible).
2. Recording capture/commit path, speed/link + reverse +
   loop-trim playback maths, slicing point computation (equal +
   transient), slice selection precedence (Slice CV > pitch >
   stepping; pattern steps direct), single-pattern transport +
   step storage/JSON.
3. Audit gate, compile, Rack Scanner, python spot-checks (speed/
   link advance maths, slice point computation on synthetic
   buffers, slice-CV quantization table, pattern step advance +
   probability determinism with seeded RNG, record commit
   round-trip), mandatory completion sweeps, plain test package,
   hash-verified install. Publish/live copy only on owner
   explicit go-ahead/request.

## Acceptance (by ear, VoiceOver + RackAccess)

- Record a live phrase into a slot (threshold-armed, attack preserved
  by the 100 ms pre-roll), play it back from button/CV/poly; with
  Auto Record on, a played phrase auto-captures on threshold crossing
  and auto-commits after ~500 ms of silence, and with it off nothing
  auto-captures; overdub layers; monitoring hears input while
  capturing; recorded take does not survive reload (documented).
- Speed ×0.5/×2 with pitch held (chipmunk-free), Link makes speed
  follow pitch; Reverse plays the chop backwards; loop trim +
  crossfade loops a chosen segment click-free.
- Slicing: Equal chops play in order by stepping; Transient finds
  hits in a break; Slice CV sweeps slice selection 0–10 V while
  Pitch CV transposes; keyboard/poly notes play slices in pitch
  order and move the stepping pointer.
- Sequencer: pattern runs from Tempo Clock, steps edited per slot
  (slice/pitch/vol/reverse/repeat/probability/mute all audible),
  live triggers still playable over it; save/reload restores
  patterns; old patches load with pattern/slicing Off.
- Clipboard paste loads a path on macOS (and guarded platforms)
  with spoken status on failure; tab walk gains the new editor
  controls in panel order with specific names throughout.
