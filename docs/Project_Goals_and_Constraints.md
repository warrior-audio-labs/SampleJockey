# Sample Jockey - Project Goals and Constraints

## Goals

1. **RackAccess compatibility is first and foremost.** Every design decision must work with VoiceOver and standard Rack keyboard navigation.
2. **Accessibility, stability, reliability, and cross-machine compatibility** are required for every feature. In particular, sample decoding must not depend on macOS-only APIs, unlike the older sampler projects that used AudioToolbox.
3. **Do not make changes that reduce accessibility, stability, or cross-machine compatibility.**
4. **Standard VCV widgets, params, ports, and menus only** for controls. The status display is a read-only `ui::TextField` following Map23/EasyCords, so VoiceOver can read it. No waveform display is required for any function.
5. **Give params, ports, and menu items clear, specific names**, with real-unit readouts wherever a meaningful unit exists.
6. **Group related controls sensibly.** Keep functional groups contiguous in both panel layout and RackAccess tab order: per-slot columns, then the selected-slot editor, then group and master sections.
7. **Each module is a separate VCV plugin/module package.** Sample Jockey is its own package (Warrior Audio Labs, SampleJockey).
8. **Test builds: no build number in filename.** Do not package/install without user permission.
9. **No build is in progress until the user requests it.** These documents are the locked architecture reference. Detailed effect DSP behaviour belongs to a following effects session based on the Electribe FX Rack Port project at `/Users/studiomac/Documents/open code projects/Electribe FX Rack Port`.

## Constraints

- **No mouse-only or hidden-gesture-only interactions** for important actions. Sample loading is through standard context-menu items and file dialogs; no drag-and-drop-only loading.
- **No custom control widgets.** Use standard Rack knobs, switches, ports, and the read-only TextField status display.
- **All params must be MIDI-mappable** via standard Rack MIDI-Map and ConFlyp-compatible.
- **JSON save/load** for all persistent settings, including per-slot sample paths, play modes, pitches, effect assignments, and group/master state.
- **Reset behavior** must restore locked defaults consistently.
- **No audio-thread allocations.** WAV decoding happens on the UI thread; buffers are swapped under lock and read lock-free by voices.
- **Focused selection pattern for editing:** one shared slot editor edits the selected slot's pitch, play mode, and three effect processors, following Crossfire selected-channel and Tracker Seq focused-cell precedents. Per-slot performance controls (trigger, audio, CVs, pitch CV, level, pan) remain dedicated per slot.
- **Panel accessibility over panel size.** Standard control sizes and spacing are non-negotiable. The ultra-wide panel grows rather than shrinking or hiding controls.

## Architecture Summary

- 16 slots in 2 groups of 8. Each slot: Trigger input, mono Audio input (auto-priority when patched), CV 1–3 inputs (one per processor Edit 1), Pitch CV input, Level, Pan.
- Slot source is the loaded sample, or live audio when the Audio input is patched. The slot feeds three series effect processors (Type/Mix/Edit1/Edit2/Edit3 each), then its Group bus.
- Group buses sum slots, apply Group Level, tap to Group outputs, then feed one CV-controllable group crossfader with silence at centre and global Linear/Logarithmic/Cut curves.
- Master section: Level, Mute, Master Output Protection last. Shared Tempo Clock Input with Tempo Clock Division selector (default 16ths) overrides global Rack BPM for tempo-synced effects.
- Outputs: Group A L/R, Group B L/R, Master L/R. No per-slot outputs.

## What Sample Jockey Is Not

- Not a granular sampler, wavetable synth, or loop-arranger with timeline editing
- Not a replacement for Drum Sampler or Melody Sampler: those are focussed playback modules; Sample Jockey adds per-slot effect chains, live audio processing, and group crossfades
- Not a tempo-stretching loop slicer in this design. Pitch changes playback rate by resampling, with no time-stretching
- Not a MIDI instrument. There is no MIDI device input; slots are driven by Rack trigger, gate, audio, and CV ports

## Alignment with Crossfire

- Group crossfader behaves like a Crossfire channel crossfader: silence at centre, global Linear/Logarithmic/Cut curves, CV input with Off/Attenuator/Attenuverter mode and amount following the locked Crossfire CV system
- Master protection reuses FD16 tanh limiting applied last; gain controls use -90 to +90 dB GainDb quantities with -inf at minimum
- Tempo Clock Input with Tempo Clock Division selector (default 16ths) overrides global Rack BPM, Crossfire style
- Selected-item editor pattern mirrors Crossfire Selected Channel details: stored per-slot values loaded into shared editor params, edits written back

## Alignment with Electribe FX

- Effect types, Edit 1/Edit 2/Edit 3 ranges, defaults, units, and tempo-note values are reused from the shared Electribe FX Rack Port specifications (all 18 port types: the 16 ESX types plus Stutter and Reverse, 3 processors per slot)
- The JUCE block-based DSP in that project must be ported to per-sample Rack DSP in the effects session; specifications are reused, code is not copied blindly
- Processor knob order is Type, Mix, Edit 1, Edit 2, Edit 3, as in Crossfire FX slots (ESX hardware processors have only Edit 1/Edit 2; Stutter's third edit is an addition)

## Alignment with Drum Sampler

- Sample loading through context-menu items per slot showing the loaded name or "(replace...)", plus Clear Sample items, following DrumSampler's established pattern
- Portable WAV decoding replaces Drum Sampler's macOS AudioToolbox loader for cross-machine compatibility
- The older samplers' macOS-only "Paste from Finder" items are not carried over

## Alignment with EasyCords

- Tabbable read-only TextField status display (Map23 pattern) showing the selected slot's sample name and effect types, first in tab order
- Real-unit quantities and named switch positions throughout, so VoiceOver reads units such as dB, %, semitones, and bars rather than normalized numbers
