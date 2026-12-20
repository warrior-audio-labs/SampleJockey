# Sample Jockey Amendment — Global Slot Crossfade A/B (PENDING BUILD)

Status: **requested by owner 2026-12-20, designed here, NOT built.** Do not build until the owner gives explicit go-ahead. When built, it must go through the full mandatory completion cycle for Sample Jockey (bug/accessibility/stability/reliability sweeps, behaviour-preserving cleanup, safe refinements, manifest major = 2 check, clean hash-verified install, test-build copy to the default test-build location, memory update). Publish to GitHub / live-machine copy only on explicit owner go-ahead.

## Context / problem

Sample Jockey currently has:
- 16 sample slots (Group A = Slots 1–8, Group B = Slots 9–16), each with its own FX chain (FX 1–3), level, pan, pitch, play mode, etc.
- A built-in **Group A/B Crossfader** that mixes Group A and Group B into master (with silence at centre, in the Crossfire style).
- Group A/B outputs (pre-crossfader taps) and Master outputs.

Limitation: you can crossfade groups, but you cannot directly pick **any two specific slots** and crossfade between them post-effects. Patching Group outputs into Crossfire is similar but still group-based, not arbitrary slot-to-slot.

## Owner-confirmed design decisions (2026-12-20)

- Build the new feature (owner confirmed).
- Keep the existing **Group A/B crossfader**.
- Use **Model A (slot-to-slot crossfade)**, not “two samples inside one slot”.
- Crossfade is **post-effects** (and post slot level/pan) so each slot keeps its own effects/processing.
- Start with **one global crossfade pair** (A/B) for v1 (not per-slot pairs / not an expander).
- Crossfade pair is **two selected slots** (Slot A and Slot B).
- If the same pair is referenced both ways, treat as **one shared crossfade** (no double-mixing). (For v1 there is only one global pair, so this is inherently satisfied; rule remains explicit.)
- CV control: **one shared Crossfade CV Input jack for the whole module** (1 jack total), with CV Mode/Amount, for this global pair.
- Result goes through the normal **Group/Master outputs** for v1 (no new dedicated crossfade output jacks).
- When Crossfade Slot A and Slot B are both set (crossfade active), those two slots are controlled **only by the new Slot Crossfade** and are **removed from the normal Group A/B crossfade mix contribution** to avoid double-mixing. All other slots behave normally.
- Context menu must provide a simple assignment flow for the currently selected slot: **“Assign Selected Slot to Crossfader”** → **Set as Crossfader A**, **Set as Crossfader B**, **Clear Crossfader A**, **Clear Crossfader B**. The real state must also be exposed as normal named params (not menu-only).

## Feature design (frozen for build)

### New controls (global, appended IDs)

Add these params at the end of the param enum (append-only, preserve existing IDs):
- `XF_SLOT_A_PARAM` — snap knob/selector, `0..16`, default `0` (`Off`), label **“Crossfade Slot A”**. Value 0 = Off, 1–16 = Slot 1–16.
- `XF_SLOT_B_PARAM` — snap knob/selector, `0..16`, default `0` (`Off`), label **“Crossfade Slot B”**.
- `XF_POS_PARAM` — knob, `0..1`, default `0.5`, label **“Slot Crossfade Position”** (0% = full A, 100% = full B; display as %).
- `XF_CV_MODE_PARAM` — switch, `Off / Attenuator / Attenuverter` (matches existing Group Crossfader CV Mode), default `Off`, label **“Slot Crossfade CV Mode”**.
- `XF_CV_AMOUNT_PARAM` — knob, `0..1`, default `1.0`, label **“Slot Crossfade CV Amount”** (%).

Add this input at the end of the input enum (append-only):
- `XF_CV_INPUT` — label **“Slot Crossfade CV Input”**.

No new outputs for v1.

### Context menu (convenience, not only control path)

In module context menu, add:
- **Assign Selected Slot to Crossfader** submenu:
  - **Set as Crossfader A** — sets `XF_SLOT_A_PARAM` to current selected slot (1-based).
  - **Set as Crossfader B** — sets `XF_SLOT_B_PARAM` to current selected slot.
  - **Clear Crossfader A** — sets `XF_SLOT_A_PARAM` to Off.
  - **Clear Crossfader B** — sets `XF_SLOT_B_PARAM` to Off.

Menu actions must use history (undo/redo) consistent with existing menu patterns. Menu is convenience only; the same state is available via normal params.

### Signal flow (must be explicit)

Current flow (simplified): per-slot processed signal (post FX, post slot level/pan) is added to Group A or Group B bus by slot index (1–8 A, 9–16 B). Group buses get Group A/B Level, produce Group A/B outputs, then Group Crossfader mixes them to Master (then Master Level/Mute/Protection).

New flow:
- Determine if Slot Crossfade is active: `a = XF_SLOT_A_PARAM` and `b = XF_SLOT_B_PARAM`; active when `a != Off && b != Off && a != b`.
- Compute effective crossfade position:
  - base = `XF_POS_PARAM` (clamped 0..1)
  - CV contribution uses `XF_CV_INPUT` with `XF_CV_MODE_PARAM` / `XF_CV_AMOUNT_PARAM` (same semantics as existing CV mode/amount controls; clamp final 0..1). If CV input not connected or mode Off, contribution is 0.
  - `xfPos = clamp(base + cvContribution, 0..1)`
- Gains: `gainA = 1-xfPos`, `gainB = xfPos` (linear v1; equal-power not required).
- For each slot’s processed stereo signal (post-FX, post slot level/pan, exactly the signal that would currently be routed to group bus):
  - If crossfade active and slot is A: do **not** add to normal group bus. Instead add `signal * gainA` to the **crossfade mix bus**.
  - If crossfade active and slot is B: do **not** add to normal group bus. Instead add `signal * gainB` to the **crossfade mix bus**.
  - Otherwise: add to normal group bus as today.
- The crossfade mix bus is then routed into the normal master path. It must **not** be double-counted.
- Group A/B output taps remain as they are today (they reflect group buses after group level). Slots removed from group buses will not appear in their group tap; they appear in master via crossfade path. This is acceptable for v1 and must be documented.
- Master output includes: (group A bus * groupXfade mixA) + (group B bus * groupXfade mixB) + (slot crossfade mix bus), then Master Level/Mute/Protection as today.

### Edge cases

- A == Off or B == Off: crossfade inactive, no behaviour change.
- A == B: treat as inactive (no self-crossfade, no double-mix).
- A/B can be in same group or different groups.
- If a selected crossfade slot is muted by its own slot state/level, that is normal (its processed signal is already what it is).
- Existing patches load with XF params at defaults (Off/Off/50%/Off/100%) and XF CV unconnected => no behaviour change.

### Accessibility / RackAccess

- All new controls are standard VCV params/inputs with clear names.
- No hidden-gesture-only control: context menu is convenience, params expose full state.
- Param names must be specific: “Crossfade Slot A”, “Crossfade Slot B”, “Slot Crossfade Position”, “Slot Crossfade CV Mode”, “Slot Crossfade CV Amount”, “Slot Crossfade CV Input”.
- Keep functional groups contiguous in panel layout and tab order.
- Tab order must place new crossfade controls in a sensible contiguous block (recommended: near existing Group Crossfader controls, after Group Crossfader/CV controls and before/with master controls as appropriate). Do not scatter.
- Do not regress existing Sample Jockey tab ordering (especially the focused selected-slot editor / per-slot rows / recent fixes).

### JSON / patch compatibility

- Store new params by normal Rack param serialization (append-only IDs preserve compatibility).
- No new custom JSON required unless needed; if added, defaults must preserve old behaviour.
- Existing patches must load with no behaviour change.

## Implementation notes (for build)

- Append new ParamIds/InputIds only (never renumber existing IDs).
- Keep manifest major = 2 (currently 2.3.1, bump patch when building).
- Update README/Module_Specs/control reference to document the feature.
- Update panel/SVG labels for new controls.
- Consider panel width/space; if crowded, use a clear grouped area (no overlap).
- Use explicit small helpers for XF active/gain/CV calculation to keep process() readable.
- Ensure CV mode semantics match existing module convention (verify before coding; do not guess).

## Out of scope (v1)

- Per-slot independent crossfade pairs (multiple simultaneous pairs).
- Expander.
- Dedicated crossfade outputs.
- SessionSeq control of crossfade.
- Polyphonic crossfade.

## Risks / watch items

- Tab-order regressions (known past issue) — must verify contiguous grouping.
- Double-mixing or missing audio when slots are assigned/unassigned.
- CV mode semantics mismatch (Attenuverter/Attenuator order must match existing UI labels).
- Panel crowding / overlap.
- Existing patch compatibility (ID shifts would be bad — append-only required).
- Group output taps vs master path confusion (documented above).

## Acceptance checklist

- [ ] Crossfade Slot A/B select slots 1–16 or Off.
- [ ] Position crossfades post-effects between selected slots.
- [ ] CV input/mode/amount modulate crossfade position.
- [ ] Active A/B slots do not double-mix; other slots unaffected.
- [ ] Result audible in Master output path; existing group/master behaviour unchanged when inactive.
- [ ] Context menu assign/clear works for selected slot and supports undo/redo.
- [ ] Params expose full state (menu not required).
- [ ] Existing patches load unchanged.
- [ ] Tab order contiguous; no regressions.
- [ ] No crashes/null/sample-path issues.
- [ ] Manifest major = 2.
- [ ] Build/install/test-build/memory updated after build (when built).
