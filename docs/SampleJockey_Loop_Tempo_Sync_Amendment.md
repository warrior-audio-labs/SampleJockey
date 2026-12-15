# Sample Jockey Amendment — Loop Tempo Sync (PENDING BUILD)

Status: **requested by owner 2026-12-15, designed here, NOT
built.** Pending build queue (with the Librarian Legend
32-channel/stem-naming amendment). Build only on owner
go-ahead, then through the full mandatory completion cycle
for Sample Jockey (sweeps, cleanup, packaging, install,
test-build + live-machine copies per owner procedure for
this build, GitHub publish on go-ahead).

## Problem (measured in current code 2026-12-15)

Free loop playback wraps by sample position only
(`np = lo + fmod(np − lo, length)` in `SampleJockey.cpp`):
advance rate = file-sample-rate conversion × pitchRate ×
speedMult. There is no reference to the tempo clock, so
multiple looping slots drift apart and away from tempo.
Pattern mode *is* step-locked (patterns advance on Tempo
Clock edges), but continuous loops are not phase-locked.

## Feature design (frozen for the future build)

Per-slot **Loop Tempo Sync**, additive only:

- **New per-slot controls (appended, nothing moves):**
  - `Loop Sync` switch per slot (**On default** / Off — owner
    decision 2026-12-15: loops sync by default; existing
    patches gain Sync On at the default length, see below).
  - `Loop Length` selector per slot in tempo steps:
    1, 2, 4, 8, 16, 32, 64 steps (default 4), spoken as
    steps (builder freeze: also speaks bars at the current
    division, e.g. "16 steps (1 bar at 16ths)").
  - New ParamIds appended at the enum end (after all current
    params, before PARAMS_LEN) so existing patches never
    remap; widgets appended in each slot's existing control
    group (panel widened if needed, existing positions
    unmoved — same pattern as the buttons/groups amendment).
- **Stored settings:** new module-JSON keys per slot
  (`loopSync`, `loopSyncSteps`), loaded with defaults
  **On/4** when absent (owner decision 2026-12-15: sync loops
  on by default, including existing patches whose stored
  params predate the amendment); clamped on load.
- **Sync Off:** behaviour byte-identical to today
  (free sample-position wrap, Speed/Pitch/link as now).
- **Sync On (free Loop mode only; pattern slice playback
  unaffected):** advance rate is scaled so the trimmed loop
  region (`curLo..curHi`) spans exactly `loopSyncSteps`
  tempo steps at the current effective tempo:
  - Step duration from the existing tempo system: Tempo
    Clock Input edges at the Tempo Clock Division when
    patched (measured period, existing `effectiveBpm()`
    machinery), otherwise the existing internal/global BPM
    fallback at the same division.
  - Advance per engine sample (builder freeze formula,
    corrected at build time): `adv = regionFrames /
    (loopSyncSteps × stepSeconds × engineSr)` — file frames
    per engine sample needed to traverse the region in
    exactly the step span (no extra sample-rate factor:
    stepSeconds × engineSr already converts to engine
    samples); direction follows storedReverse as today.
  - Pitch/rate interaction is a **global context-menu setting**
    `Loop Sync Pitch` (owner decision 2026-12-15, stored in
    module JSON `loopSyncPitchMode`, default 0):
    - **Tempo Rate Only (default):** while Sync On, Speed and
      pitch (stored pitch, Pitch CV) do not affect advance
      rate — exact tempo fit. This is the price of fit and
      matches tempo-sync loop modes in other samplers.
    - **Transpose at Sync:** advance = tempo-fit rate × pitch
      ratio (stored pitch + Pitch CV semis), so synced loops
      still transpose; the step-span then scales inversely
      with pitch (exact fit only at zero pitch offset —
      documented in the menu item wording).
    Speed knob remains ignored in both modes while Sync On
    (the fit rate replaces it).
  - Phase: a synced loop starts at its region start on its
    trigger (today's behaviour) and wraps every
    `loopSyncSteps` steps thereafter. Slots triggered on the
    same tempo edge therefore stay bar-aligned indefinitely;
    no global-grid phase snapping in v1 (possible future
    amendment: Quantise Start).
  - Tempo changes (clock/BPM/division) retune the rate
    continuously — loops stay fitted without retriggering.
  - Loop crossfade, slice selection (loop region still
    follows the live slice in slice modes), reverse, groups/
    MIDI triggers, poly allocation: unchanged.
- **Recording/slicing/patterns:** unaffected. Recorded takes
  (runtime-only, as shipped) sync by the same rule if their
  slot's Sync is On.

## Verification preview (for the future build checklist)

- [ ] Sync Off: byte-identical playback behaviour (spot-check
      loop wrap arithmetic unchanged).
- [ ] Sync On, two slots of different sample lengths set to
      the same step length: wraps coincide on step boundaries
      indefinitely at fixed tempo (scripted replica + engine
      trace); different step lengths interlock musically
      (e.g. 16-step vs 12-step loops re-align every 48 steps).
- [ ] Tempo change mid-playback: rates retune, alignment holds.
- [ ] Sync Pitch = Tempo Rate Only: Speed/Pitch ignored for
      rate; = Transpose at Sync: rate scales by pitch ratio,
      step-span scales inversely (documented); Sync Off
      restores full Speed/Pitch behaviour in both cases.
- [ ] Pattern mode unaffected; slice-mode loop regions follow
      live slice under sync.
- [ ] Old patches load with Sync On/4-step defaults (owner
      decision); JSON round-trip preserves per-slot settings;
      panel audit + Rack Scanner clean; full completion sweeps
      before packaging.

## Non-goals (v1 of the amendment)

Global-grid phase snapping/quantised starts, automatic
loop-length detection from file length, per-slot division
independent of the global Tempo Clock Division, tempo-fit
for one-shot (non-loop) playback.
