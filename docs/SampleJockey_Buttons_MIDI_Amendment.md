# Sample Jockey Play Buttons, Trigger Groups, and MIDI — Design Amendment

Amendment to `Module_Specs.md`, `Implementation_Plan.md`, and
`Accessibility_Notes.md`, companion to
`SampleJockey_Polyphony_Amendment.md`. Design complete 2026-12-14
(owner session: right-end button bank agreed, eight trigger groups,
MIDI included with ConFlyp override by design). **Ready for the
build queue; not yet queued and not authorised for build.**

## Feature summary

1. **16 slot play toggles** — one latching toggle switch per slot
   (CKSS, Off/On; spoken "Slot N Play Button"). The switch state is
   a gate level into that slot's existing trigger path: rising
   edge (Off→On) behaves exactly like a Trigger input rising edge,
   held On = gate held, falling edge (On→Off) ends Gate playback
   and toggles a Loop slot off (see Trigger groups behaviour).
2. **8 trigger groups** — assignable sets of slots; one group
   toggle fires every assigned slot on its rising edge (each
   through its own Play Mode/FX path), holds them while On, and
   releases them on toggle-off. Assignment via context menus.
3. **MIDI input** — device/channel context menus; fixed chromatic
   mapping (below). ConFlyp/MIDI-Map override works at parameter
   level because every toggle is an ordinary switch parameter.

## Parameters (append-only)

Appended after all current params (builder confirms enum end at
build; current terms: ids from 59 in the shipped build):

- `SLOT1_BUTTON_PARAM … SLOT16_BUTTON_PARAM` — latching toggle
  switches (CKSS, `configSwitch` {Off, On}, default Off), spoken
  "Slot N Play Button".
- `GROUP1_BUTTON_PARAM … GROUP8_BUTTON_PARAM` — latching toggle
  switches (CKSS, {Off, On}, default Off), spoken "Trigger
  Group N Button".
Group CV jacks are gates only (trigger level, no attenuators in v1).

`PARAMS_LEN` grows by 24. Old patches load with toggles present
(all Off) and unassigned groups empty; behaviour identical until used.

## Panel

Panel widened at the right end (~66 HP → ~74 HP; exact final HP
recorded at build). Existing control positions unmoved. New
right-hand bank, created after all existing widgets (tab order
last, FD16-groups precedent), top-to-bottom:

- Trigger-group section: 8 group buttons (two columns of four,
  headers "Trigger Groups") each with its CV trigger jack
  immediately right of the button ("Trigger Group N CV Input").
- Slot-button section: 16 slot buttons (two columns of eight,
  aligned Group A slots 1–8 / Group B slots 9–16), headers
  "Slot Buttons".
- Labels above every button/jack ("Group 1"…'Group 8',
  "Slot 1"…), SVG regenerated at the new width; audit gate
  bounds/overlaps/monotonic appended creation/labels.

## Trigger groups (frozen)

- **Membership:** context menu "Trigger Groups" submenu on the
  module: per group (1–8) one check item per slot (1–16).
  Multiple membership allowed (a slot may belong to several
  groups). Stored as a 16-bit mask per slot (`slotGroupMask[16]`
  ints) in module JSON under additive key `"triggerGroups"`
  (array of 16 ints 0–65535; absent in old patches = all zero =
  no memberships). Mixer-config files: not carried (panel/patch
  state only) unless the builder documents otherwise at build.
- **Firing:** a group trigger source rising edge fires every
  member slot through its existing mono trigger path (Play Mode
  semantics per slot; FX retrigger once per fired slot). Empty
  groups and unloaded member slots stay silent. Members currently
  playing follow their Play Mode (One-shot restarts, Loop
  toggles, Gate follows source level, below).
- **Group Toggle Mode (owner decision 2026-12-14):** context-menu
  item "Group Toggle Mode" {Exclusive (default), Independent},
  persisted as additive JSON key `"groupToggleMode"` (0 = Exclusive
  default, absent = Exclusive). **Exclusive:** when a group toggle
  transitions Off→On from any source (panel switch, CV rise, MIDI
  note-on, ConFlyp-driven switch value), all other group toggles
  are forced Off and their falling-edge semantics apply; member
  slots stop regardless of Play Mode (Gate releases, Loop toggles
  off, One-shot playback cuts via the existing stop path) — scene-
  launch behaviour: press a button, its bunch plays, press another
  and the previous bunch stops. If several groups rise in the same
  sample, groups are evaluated 1→8 and the last rise wins.
  **Independent:** toggles have no effect on each other (groups
  layer until manually toggled off). Slot toggles are never
  forced by group exclusivity.
- **Gate-level sources:** CV jack, MIDI note, and panel toggle
  switches are all levels feeding the same per-slot trigger path:
  Gate Play-Mode slots sound while their source is high and stop
  on release; One-shot slots trigger on the rising edge and play
  out regardless of release; Loop slots toggle on the rising
  edge and toggle off on the falling edge of a toggle/CV/MIDI
  source (a second rising edge from another source while already
  on counts as one toggle-off pulse per the existing mono rule).
  Panel toggles latch until pressed again (Off↔On spoken).

## MIDI (frozen)

- Device/channel selection in the module context menu (suite
  pattern: device list refreshed on menu open, channel
  Omni/1–16, default Omni).
- **Fixed mapping:** MIDI notes 36–43 trigger Groups 1–8;
  notes 44–59 trigger Slots 1–16. Note-offs matter only for
  Gate-mode targets (stop on matching note-off). Velocity
  ignored in v1 (edge trigger only). Notes outside both ranges
  are ignored.
- **ConFlyp / MIDI-Map override (by design):** every group/slot
  toggle is a standard switch Rack parameter, so ConFlyp (and
  Rack MIDI-Map) can map any controller pad/button/CC directly
  onto "Trigger Group N Button" / "Slot N Play Button" and fire
  through the identical path, independent of the fixed mapping
  (a momentary-style ConFlyp mapping simply pulses the switch
  value, which the edge logic above handles identically).
  If a controller sends both a mapped note and a ConFlyp-mapped
  control for the same target in the same sample, the slot sees
  one coalesced rising edge (single trigger path per slot).
  ConFlyp and the built-in MIDI input coexist (separate device
  selections on the same controller are permitted by the OS).

## Interaction with polyphony amendment

Independent layers: buttons/MIDI/group CVs feed the existing
mono trigger path per slot; the poly allocator (separate
amendment) frees/busy-states then apply as written there (a slot
sounding from any source is busy and skipped by allocation;
mono-trigger eligibility exclusion is about patched mono
Trigger/Pitch cables only). Building both amendments together or
in either order must keep these semantics; builder documents the
combined behaviour in the final specs at build time.

## Compatibility and implementation steps (when authorised)

1. Append 24 toggle-switch params (CKSS Off/On) + 8 group CV input jacks; panel
   widening + SVG; context menus (Trigger Groups assignment
   checklists, Group Toggle Mode, MIDI device/channel); MIDI note handling on the
   UI thread queue into the same edge flags as buttons/CV.
2. `slotGroupMask[16]` JSON (patch JSON additive; mixer-config
   policy documented in code), reset clears memberships? — No:
   memberships persist across Reset (they are assignment state,
   like channel names); builder documents if Reset differs.
   (Freeze: Reset does NOT clear trigger-group memberships or
   sample loads beyond existing behaviour.)
3. Audit gate, compile, Rack Scanner source mode, python
   spot-checks (mask firing table, MIDI range mapping, left-mono
   n/a, edge coalescing), mandatory completion sweeps, plain test
   package, hash-verified install. Publish/live copy only on
   owner explicit go-ahead/request.

## Acceptance (by ear, VoiceOver + RackAccess)

- Slot toggles fire their slots on toggle-on (all Play Modes;
  Gate follows the latch, Loop turns off on toggle-off); group
  toggles fire exactly their assigned members, including
  overlapping memberships; CV jack and MIDI notes 36–43/44–59 fire
  the same paths; ConFlyp pad mapped to a group toggle fires it.
  Exclusive mode (default): pressing a second group toggle stops
  the first group’s bunch and starts the new one; Independent
  mode layers both until manually toggled off.
- Assignment menu check states speak correctly; memberships
  persist across patch save/reload; old patches load with empty
  groups and no behaviour change.
- Tab walk ends with the button bank (groups then slots), every
  name specific ("Trigger Group 3 Button", "Slot 12 Play
  Button"); panel audit clean.
