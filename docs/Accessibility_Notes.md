# Sample Jockey - Accessibility Notes (RackAccess)

## Core Principles

- Standard VCV widgets, params, ports, and menus only for controls. The status display is a read-only `ui::TextField` following Map23/EasyCords, never free-drawn canvas text.
- No mouse-only or hidden-gesture-only interactions for important actions. Sample loading is by named menu items and standard file dialogs only; there is no drag-and-drop-only loading.
- All params must be readable by VoiceOver via RackAccess.
- All params must be MIDI-mappable via standard Rack MIDI-Map and ConFlyp-compatible.
- Clear, specific names for every param, port, and menu item, with real-unit readouts wherever a meaningful unit exists.
- Contiguous functional groups in panel layout and RackAccess tab order.

## Control Naming Convention

Explicit slot/group numbering everywhere, following the pattern of your other modules:

- `Slot 1 Trigger Input`, `Slot 1 Audio Input`, `Slot 1 CV 1 Input`, `Slot 1 CV 2 Input`, `Slot 1 CV 3 Input`, `Slot 1 Pitch CV Input`, `Slot 1 Level`, `Slot 1 Pan` (and equivalents for Slots 2–16)
- `Selected Slot`, `Slot Pitch`, `Slot Play Mode`
- `FX 1 Type`, `FX 1 Mix`, `FX 1 Edit 1`, `FX 1 Edit 2`, `FX 1 Edit 3` (and FX 2, FX 3 equivalents, for the selected slot)
- `Group A Level`, `Group B Level`, `Group Crossfader`, `Group Crossfader CV Input`, `Group Crossfader CV Mode`, `Group Crossfader CV Amount`
- `Tempo Clock Input`, `Tempo Clock Division`
- `Master Level`, `Master Mute`, `Master Output Protection`
- `Group A Left Output`, `Group A Right Output`, `Group B Left Output`, `Group B Right Output`, `Master Left Output`, `Master Right Output`

## Tab Order Groups

Controls are added to the widget in this exact order:

1. **Status** — read-only tabbable text field showing the selected slot's sample name, duration, channel layout, native rate, and effect types, a missing-file state, or the latest load/clear result message
2. **Slots 1–16**, each complete and contiguous: Trigger Input, Audio Input, CV 1 Input, CV 2 Input, CV 3 Input, Pitch CV Input, Level, Pan
3. **Selected-slot editor:** Selected Slot, Slot Pitch, Slot Play Mode, FX 1 Type/Mix/Edit 1/Edit 2/Edit 3, FX 2 Type/Mix/Edit 1/Edit 2/Edit 3, FX 3 Type/Mix/Edit 1/Edit 2/Edit 3
4. **Group section:** Group A Level, Group B Level, Group Crossfader, Group Crossfader CV Input, Group Crossfader CV Mode, Group Crossfader CV Amount, Tempo Clock Input, Tempo Clock Division
5. **Master section:** Master Level, Master Mute, Master Output Protection
6. **Outputs:** Group A Left, Group A Right, Group B Left, Group B Right, Master Left, Master Right

The selected-slot editor sits after sixteen complete slot groups in this locked order. RackAccess parameter search/jump to the named editor parameters is the intended primary route to the editor; full sequential tabbing through every earlier control is also valid but long. The grouped order is intentional so each slot's performance controls stay contiguous and predictable.

## Selected-Slot Editor

- The editor always shows the values of the slot chosen by the Selected Slot selector. Changing the selector loads that slot's pitch, play mode, and effect settings into the editor params; editing writes back to that slot only.
- Editor parameter names are shared aliases and do not contain a slot number, so a MIDI-Map or ConFlyp binding to an editor parameter (for example `FX 1 Type`) always targets whichever slot is currently selected, and changes meaning when the selector changes. The intended workflow is: select the slot first, then operate or map the editor parameters. Per-slot performance controls (Level, Pan, and all per-slot ports) are dedicated and never change target.
- The status field mirrors the selected slot, so the current sample name, duration, channel layout, native rate, missing-file state, and effect types are readable without opening menus. Immediately after a Load, Replace, or Clear action on any slot, the status field instead shows that action's result message (including the failure reason where applicable) until the Selected Slot selector changes, another load/clear occurs, or reset — so non-selected slot actions are confirmed where the user confirms all other state, without the selection changing behind the user's back.
- Per-slot performance controls (trigger, audio, CVs, pitch CV, level, pan) are dedicated per slot and never change meaning with selection.

## Context Menu Accessibility

All context menu items are standard Rack menu items with clear names:

- `Load Sample` submenu, containing `Group A` and `Group B` submenus. Each slot item reads `Slot NN: Load sample...` when empty, `Slot NN: <sample name> (replace...)` when loaded, or `Slot NN: <sample name> (missing...)` when a path is retained but the file is missing, and opens the standard WAV file dialog.
- `Clear Sample` submenu, containing `Group A` and `Group B` submenus with `Slot NN: Clear sample` items. An item is disabled while its slot has neither a loaded sample nor a retained missing-file path.
- `Group Crossfader Curve` submenu, containing `Linear`, `Logarithmic`, and `Cut` items, with the current choice checked.
- `Pan Law` submenu, containing `Linear`, `-3 dB`, and `-6 dB` items, with the current choice checked.
- `Reset module to defaults`

Submenu contents are rebuilt when they open, so slot names are always current.

## No Visual-Only Information

- There is no waveform display. Sample identity, duration, channel layout, native rate, missing-file state, and load success or failure (with reason) are available from the status field and context menu labels.
- No VU meters. Level information is available through the named level parameters.
- Effect types, play modes, and pitch are named param values, readable by VoiceOver and by ConFlyp. No state exists only as panel artwork, colour, or light position.
- There are no lights in this design, so nothing depends on them.

## MIDI and ConFlyp Compatibility

- All 59 parameters are standard Rack params, automatically MIDI-mappable via MIDI-Map.
- ConFlyp can target any parameter by its clear, specific name, including per-slot Level and Pan and the editor's Type, Mix, Edit 1, Edit 2, and Edit 3 controls for the selected slot.
- Trigger, audio, CV, and tempo inputs are standard Rack ports: patchable and modulatable from sequencers, LFOs, envelopes, and other modules.
- Sample loading and clearing are menu operations with standard file dialogs, not performance-time parameters.

## Mute and Protection Defaults

- Master Mute defaults to Off. Master Output Protection defaults to On.
- There are no per-slot or per-group mute switches by design. Slots are silenced by their triggers, levels, play modes, the group crossfader centre, or Master Mute.

## Panel Layout Considerations

- Single ultra-wide panel at standard 3U height (approximately 60 HP starting target, growing to the next whole HP if spacing requires; final HP recorded after drawing): status row at top, sixteen slot columns, then the selected-slot editor, group section, and master section. Standard-size controls only with at least 2 mm clear between footprints, per the locked arrangement in `Module_Specs.md`.
- Standard VCV control sizes only, sufficient spacing, screws at four corners, no overlapping controls. If the grid needs more width to preserve spacing, the panel grows.
- Related controls are grouped visually in the same contiguous groups as tab order. Nothing essential is hidden behind a selection, mode, or context menu except sample file loading itself, which is a standard dialog.
- Click-safe smoothing on master level and crossfader-related gain changes prevents level jumps when parameters are adjusted by keyboard, MIDI, or CV.

## What Is NOT Accessibility-Friendly (Avoided)

- Custom waveform editors or drag-only sample trimming as the only way to load or manage samples
- Mouse-only drag gestures or hidden modifier-key combinations
- Per-slot effect knob banks that would bury the selected slot's controls among 48 processor sections
- Visual-only feedback without a corresponding named parameter, menu label, or status text
- Normalized 0 to 1 readouts where a real unit (dB, %, semitones, effect parameter units, tempo-note names) exists. All Edit quantities follow the locked real-world Edit Quantity Table in `Module_Specs.md`; the only plain-number readout is the stored position while a processor is Off or Edit 3 is unused
- Shrinking controls or hiding controls to fit a narrower panel
- macOS-only sample loading helpers such as Finder clipboard paste, which would break cross-machine compatibility

## Amendment — Polyphony (2026-12-14)

Poly Pitch/Gate jacks sit with the Group-section inputs, created
after all existing widgets so the locked tab order is preserved
with the two new names last among inputs ("Poly Pitch Input",
"Poly Gate Input"); routing mode is a spoken context-menu item
(Distribute/Broadcast), no hidden gestures. See
`SampleJockey_Polyphony_Amendment.md`.

## Amendment — Play Buttons, Trigger Groups, MIDI (2026-12-14)

Button bank tabs after all existing controls (appended creation,
panel position at the widened right end): Trigger Group 1–8
Buttons, then Slot 1–16 Play Buttons, each a standard latching
toggle switch (Off/On spoken) so ConFlyp/MIDI-Map can map pads
onto them directly.
Assignment menus speak check states. See
`SampleJockey_Buttons_MIDI_Amendment.md`.

## Amendment — Record, Speed, Slicing, Sequencing (2026-12-14)

New editor controls (Speed/Link, Reverse, Loop Start/End/
Crossfade, Slice Count/Mode, Record, Pattern, Pattern Length,
Step editor fields) are appended selected-slot editor params with
specific spoken names and real-unit quantities (multiplier,
percent, ms/s where applicable); Slice CV jacks tab after the
poly/buttons inputs; pattern step selector speaks step-in-bar/bar
wording. See `SampleJockey_Record_Slicing_Sequencing_Amendment.md`.
