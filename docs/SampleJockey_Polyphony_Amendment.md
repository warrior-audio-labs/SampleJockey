# Sample Jockey Polyphony — Design Amendment

Amendment to `Module_Specs.md`, `Implementation_Plan.md`, and
`Accessibility_Notes.md`. Design complete 2026-12-14 (owner agreed
the global-allocation model), **ready for the build queue but not
yet queued** — no build authorised until the owner queues it.
Model precedent: Quadwave/Supercolour Distribute/Broadcast routing;
AmazerQuad Q1 allocation rules adapted to slots.

## Model (frozen)

Sample Jockey stays 16 mono slots. Polyphony is **global
allocation across slots**, not per-slot poly voices: one
polyphonic pitch/gate cable pair plays notes across the loaded
slots through the existing stereo Group A/B and Master outputs.
No polyphonic audio outputs in v1; per-slot true polyphony
(Melody Sampler model) is out of scope for this amendment.

## New inputs (append-only)

Appended after `TEMPO_CLOCK_INPUT` at the input-enum end (current
terms: ids 98, 99 — builder confirms against the then-current enum
end at build):

- `POLY_PITCH_INPUT` — "Poly Pitch Input" (1 V/octave, up to 16
  channels)
- `POLY_GATE_INPUT` — "Poly Gate Input" (channel high at ≥ 1 V;
  velocity ignored in v1)

Both unpatched = behaviour identical to today. Panel: two jacks
added in the Group section beside Tempo Clock Input (builder
coordinates at build; existing control positions unmoved, panel
grows only if the spacing proof needs it), created after all
existing widgets (tab order preserved, poly jacks last among
inputs).

## Routing mode

Context-menu item **Poly Routing** {Distribute (default),
Broadcast} on the module context menu (spoken state in the item),
persisted as additive JSON key `"polyRouting"` (0 = Distribute,
absent in old patches = 0). No panel parameter.

## Allocation rules (frozen)

A slot is **eligible** for poly allocation only when all hold:
a sample is loaded, its Audio Input is unpatched, and neither its
Trigger Input nor its Pitch CV Input is connected (mono override,
existing behaviour unchanged for excluded slots).

- **Distribute:** a gate-channel rising edge assigns the
  lowest-numbered eligible free slot. Free means not currently
  playing in its Play Mode (One-shot: playing until sample end;
  Loop: toggled on; Gate: its gate currently high). If no eligible
  slot is free, steal the earliest-started poly-assigned slot
  (mono-triggered slots are never stolen). Pitch tracks live from
  the assigned pitch channel (+ slot pitch knob) while assigned.
- **Broadcast:** a gate-channel rising edge triggers every
  eligible loaded slot at that note's pitch (each slot's own pitch
  knob added), subject to its Play Mode below.
- **Play Modes under poly:** One-shot — note-on starts from the
  beginning, note-off ignored, slot frees at sample end. Loop —
  note-on toggles looping on (toggle-off edges follow the existing
  mono rule); a stolen Loop slot toggles off then the new note
  toggles it on at the new pitch. Gate — sounds only while its
  assigned gate channel is high; note-off stops it and frees it.
- **FX retrigger:** each poly note-on assigned to a slot calls
  that slot's three processors' `retrigger()` once (existing
  step-7 rule); Broadcast retriggers every triggered slot.
- **Live-audio slots excluded** from allocation and Broadcast
  while their Audio Input is patched (they process live audio as
  today; poly gate does not retrigger their processors).

## Compatibility

- Append-only IDs; old patches load unchanged (new inputs
  unpatched, routing defaults to Distribute).
- Newer patches in older builds: unknown inputs/JSON key ignored
  by Rack/loader tolerance (existing import tolerance applies).
- Outputs, groups, master, editor sync, and sample loading are
  unchanged.

## Implementation steps (when authorised)

1. Append the two inputs (config + panel jacks + SVG labels);
   add `polyRouting` context-menu item + JSON read/write.
2. Per-slot allocation state (assigned gate channel, start order
   counter, poly-assigned flag) + Distribute/Broadcast logic in
   `process()` before slot DSP, feeding the existing per-slot
   trigger/pitch paths so Play Modes and FX retrigger rules reuse
   the locked behaviour.
3. Audit gate (bounds/overlaps/monotonic appended creation/
   labels/dead-control scan), compile, Rack Scanner source mode,
   mandatory completion sweeps, plain-named test package,
   hash-verified clean install. GitHub publish and live-machine
   copy only on owner explicit go-ahead/request (suite rule).

## Acceptance (by ear, VoiceOver + RackAccess)

- Distribute: chords walk lowest-free loaded slots; fifth
  simultaneous note steals the earliest; freeing by note-off (Gate)
  or sample end (One-shot) refills allocation in order.
- Broadcast: one note stacks every loaded slot at its own pitch
  offset; empty/live/mono-patched slots stay silent on poly.
- Mono override: patching a slot’s Trigger or Pitch CV removes it
  from poly allocation; unpatching returns it.
- Play Modes under poly (One-shot ends and frees, Loop toggles,
  Gate follows its gate channel); FX retrigger once per assigned
  note-on; outputs remain Group A/B + Master stereo as today.
- Old patch loads and behaves exactly as before with poly inputs
  unpatched; save/reload preserves routing mode.
- Full tab walk: existing order intact, Poly Pitch/Gate last
  among inputs with specific names; panel audit clean.
