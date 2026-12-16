# Sample Jockey — Beat-Quantize Recording Amendment

Status: **design locked 2026-12-15 (owner decisions in session);
not yet built and not authorised for build.** Companion to
`SampleJockey_Record_Slicing_Sequencing_Amendment.md` (v2.1.0
recording/slicing/sequencing) and
`SampleJockey_Loop_Tempo_Sync_Amendment.md` (v2.2.0 loop tempo
fit). Bring-over source: Break Mangler's Sync to Clock /
Loop Length Beats — note honestly that in Break Mangler's code
the beats value caps the synced pattern length while capture
itself is a manual toggle, so this amendment implements proper
beat-quantized capture on Sample Jockey's stronger recording
base (pre-roll, threshold arming, tempo-clock measurement,
Loop Sync) rather than copying Break Mangler behaviour
verbatim.

## Locked semantics (owner decisions, 2026-12-15)

Two appended **global** params (append-only IDs; exact enum
tail frozen in the build spec):

- `RECORD_LENGTH_BEATS` — snap knob, 1–32 beats, default 4.
  Spoken in beats (e.g. "4 beats").
- `BEAT_QUANTIZE_RECORD` — switch {Off, On}, **default Off**.
  Off = recording behaviour exactly as today.

When Beat Quantize Record is **On**, recording a slot works
as follows (manual Slot Record and Auto Record alike):

1. **Threshold starts the take.** Armed capture waits for the
   input to cross Record Threshold, exactly as today, with
   the existing 100 ms pre-roll ring retained so the attack
   is never clipped. No waiting for a beat boundary and no
   leading-silence padding.
2. **Beat length caps the take.** At the threshold crossing,
   the target length in frames is computed from the effective
   BPM (Tempo Clock measured tempo when patched, otherwise
   Rack BPM — same effective-tempo source as Loop Sync):
   `targetFrames = beats × 60 / effBpm × engineRate`.
   Capture auto-commits when that many frames have been
   captured, measured from the crossing (pre-roll frames
   included in the captured buffer as today).
3. **Silence ends short takes, trimmed.** If the input stays
   below threshold −6 dB for 500 ms before the beat target
   (the existing Auto Record silence rule, now also active
   for manual recording in this mode), capture auto-commits
   early and the buffer is **trimmed back to the last frame
   above threshold −6 dB**. No silent tail is baked in.
   Internal gaps under 500 ms are preserved. The owner
   explicitly rejected silent tails in short performances;
   padding to the beat or rounding to whole beats was
   rejected (padding reintroduces silence; rounding would
   cut musical material).
4. **Commit** follows today's path: buffer becomes the slot's
   sample (runtime-only take, stored path none), Slot Record
   switch is set back Off, and Loop End is set to the
   (possibly trimmed) take end. Loop Sync, if enabled on the
   slot, fits the trimmed region to tempo as today; with
   Loop Sync off the take plays at natural rate.
5. **Manual override preserved:** toggling Slot Record off
   mid-capture still commits immediately (untrimmed buffer
   as today — trim applies only to the silence auto-commit
   path).

## Interactions (builder freezes)

- **Auto Record:** in Beat Quantize mode its silence rule is
  the early-commit path in (3); threshold start is unchanged.
- **Overdub:** ignored while Beat Quantize is On (each take
  is a fresh capture; overdub mixing resumes when the mode
  is Off). Frozen v1 simplification, documented.
- **Input Monitoring:** unchanged.
- **Tempo changes mid-take:** targetFrames is fixed at
  crossing; a tempo change during the take does not extend
  or shorten it (Loop Sync re-fits playback afterwards).
- **No tempo clock and no Rack BPM change:** capture still
  works from Rack BPM as Loop Sync does today.

## Compatibility

- Append-only: two global params, no new jacks, no JSON keys
  (params persist via Rack; takes remain runtime-only as
  today). Existing patches load with Beat Quantize Off and
  behave identically.
- Panel: two controls in the existing global recording area
  (Record Threshold neighbourhood); exact coordinates pinned
  in the build's panel audit. Tab order: contiguous with the
  other recording globals.

## Acceptance checks (build-cycle ear tests)

- [ ] Beats=4, play a 4-beat phrase: take auto-commits at
  exactly 4 beats, Record switch Off, loop start at attack.
- [ ] Play ~2 beats then silence: take commits on silence,
  trimmed — no silent tail heard on loop playback.
- [ ] Play past the beat target: capture stops at the target
  even though input continues.
- [ ] Beat Quantize Off: recording behaves exactly as v2.2.0
  (manual toggle commit, Auto Record silence commit untrimmed
  beyond existing behaviour).
- [ ] With Loop Sync On, a trimmed short take fits tempo
  steps audibly in time; with it Off, natural rate preserved.
- [ ] Manual toggle mid-take commits partial buffer as today.
