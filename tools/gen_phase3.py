#!/usr/bin/env python3
"""Insert Phase-3 (record/speed/slicing/sequencing) config lines, editor
widget rows, slice-CV bank jacks, FX-row shift, and SVG labels."""
import pathlib, re

ROOT = pathlib.Path(__file__).resolve().parent.parent
cpp_path = ROOT / "src" / "SampleJockey.cpp"
cpp = cpp_path.read_text()

anchor = '\t\tconfigSwitch(GROUP8_BUTTON_PARAM, 0.f, 1.f, 0.f, "Trigger Group 8 Button", {"Off", "On"});\n'
assert anchor in cpp
cfg = [
    '\t\tconfigParam<SpeedParamQuantity>(SLOT_SPEED_PARAM, 0.f, 1.f, 0.5f, "Slot Speed");',
    '\t\tconfigSwitch(SLOT_LINK_PARAM, 0.f, 1.f, 0.f, "Slot Link Speed/Pitch", {"Off", "On"});',
    '\t\tconfigSwitch(SLOT_REVERSE_PARAM, 0.f, 1.f, 0.f, "Slot Reverse", {"Off", "On"});',
    '\t\tconfigParam(SLOT_LOOP_START_PARAM, 0.f, 1.f, 0.f, "Slot Loop Start", "%", 0.f, 100.f);',
    '\t\tconfigParam(SLOT_LOOP_END_PARAM, 0.f, 1.f, 1.f, "Slot Loop End", "%", 0.f, 100.f);',
    '\t\tconfigParam(SLOT_LOOP_XFADE_PARAM, 0.f, 1.f, 0.f, "Slot Loop Crossfade", "%", 0.f, 100.f);',
    '\t\tconfigParam<SliceCountQuantity>(SLOT_SLICE_COUNT_PARAM, 2.f, 64.f, 16.f, "Slot Slice Count");',
    '\t\tparamQuantities[SLOT_SLICE_COUNT_PARAM]->snapEnabled = true;',
    '\t\tconfigSwitch(SLOT_SLICE_MODE_PARAM, 0.f, 3.f, 0.f, "Slot Slice Mode", {"Off", "Equal", "Transient", "Manual"});',
    '\t\tparamQuantities[SLOT_SLICE_MODE_PARAM]->snapEnabled = true;',
    '\t\tconfigSwitch(SLOT_RECORD_PARAM, 0.f, 1.f, 0.f, "Slot Record", {"Off", "On"});',
    '\t\tconfigSwitch(SLOT_PATTERN_PARAM, 0.f, 1.f, 0.f, "Slot Pattern", {"Off", "On"});',
    '\t\tconfigParam<PatternLengthQuantity>(SLOT_PATTERN_LENGTH_PARAM, 1.f, 64.f, 16.f, "Slot Pattern Length");',
    '\t\tparamQuantities[SLOT_PATTERN_LENGTH_PARAM]->snapEnabled = true;',
    '\t\tconfigParam<StepSelectQuantity>(STEP_SELECT_PARAM, 0.f, 63.f, 0.f, "Step");',
    '\t\tparamQuantities[STEP_SELECT_PARAM]->snapEnabled = true;',
    '\t\tconfigParam<StepSliceQuantity>(STEP_SLICE_PARAM, 0.f, 63.f, 0.f, "Step Slice");',
    '\t\tparamQuantities[STEP_SLICE_PARAM]->snapEnabled = true;',
    '\t\tconfigParam<SemitonesQuantity>(STEP_PITCH_PARAM, -24.f, 24.f, 0.f, "Step Pitch");',
    '\t\tparamQuantities[STEP_PITCH_PARAM]->snapEnabled = true;',
    '\t\tconfigParam(STEP_VOLUME_PARAM, 0.f, 1.f, 1.f, "Step Volume", "%", 0.f, 100.f);',
    '\t\tconfigSwitch(STEP_REVERSE_PARAM, 0.f, 1.f, 0.f, "Step Reverse", {"Off", "On"});',
    '\t\tconfigParam<StepRepeatQuantity>(STEP_REPEAT_PARAM, 1.f, 8.f, 1.f, "Step Repeat");',
    '\t\tparamQuantities[STEP_REPEAT_PARAM]->snapEnabled = true;',
    '\t\tconfigParam(STEP_PROBABILITY_PARAM, 0.f, 1.f, 1.f, "Step Probability", "%", 0.f, 100.f);',
    '\t\tconfigSwitch(STEP_MUTE_PARAM, 0.f, 1.f, 0.f, "Step Mute", {"Off", "On"});',
    '\t\tconfigParam<GainDbParamQuantity>(RECORD_THRESHOLD_PARAM, -60.f, 0.f, -40.f, "Record Threshold");',
    '\t\tconfigParam<MultParamQuantity>(TRANSIENT_THRESHOLD_PARAM, 1.f, 5.f, 1.5f, "Transient Threshold");',
    '\t\tconfigSwitch(OVERDUB_PARAM, 0.f, 1.f, 0.f, "Overdub", {"Off", "On"});',
    '\t\tconfigSwitch(INPUT_MONITORING_PARAM, 0.f, 1.f, 0.f, "Input Monitoring", {"Off", "On"});',
    '\t\tconfigSwitch(AUTO_RECORD_PARAM, 0.f, 1.f, 0.f, "Auto Record", {"Off", "On"});',
]
cpp = cpp.replace(anchor, anchor + "\n".join(cfg) + "\n", 1)

anchor2 = '\t\tconfigInput(GROUP8_CV_INPUT, "Trigger Group 8 CV Input");\n'
assert anchor2 in cpp
lines2 = [f'\t\tconfigInput(SLOT{s+1}_SLICE_CV_INPUT, "Slot {s+1} Slice CV Input");' for s in range(16)]
cpp = cpp.replace(anchor2, anchor2 + "\n".join(lines2) + "\n", 1)

# FX rows shift down 20px to make editor room.
assert "float y = 290.f + p * 38.f;" in cpp
cpp = cpp.replace("float y = 290.f + p * 38.f;", "float y = 310.f + p * 38.f;", 1)

# Editor widget rows + slice CV bank appended at end of widget ctor,
# after the last slot button line.
anchor3 = '\t\taddParam(createParamCentered<CKSS>(Vec(1115.f, 474.f), module, SampleJockey::SLOT16_BUTTON_PARAM));\n'
assert anchor3 in cpp
def knob(x, y, pid):
    return f'\t\taddParam(createParamCentered<RoundBlackKnob>(Vec({x}.f, {y}.f), module, SampleJockey::{pid}));'
def snap(x, y, pid):
    return f'\t\taddParam(createParamCentered<RoundBlackSnapKnob>(Vec({x}.f, {y}.f), module, SampleJockey::{pid}));'
def sw(x, y, pid):
    return f'\t\taddParam(createParamCentered<CKSS>(Vec({x}.f, {y}.f), module, SampleJockey::{pid}));'
bank = [
    knob(712, 110, "SLOT_SPEED_PARAM"), sw(764, 110, "SLOT_LINK_PARAM"), sw(816, 110, "SLOT_REVERSE_PARAM"),
    knob(868, 110, "SLOT_LOOP_START_PARAM"), knob(920, 110, "SLOT_LOOP_END_PARAM"), knob(972, 110, "SLOT_LOOP_XFADE_PARAM"),
    snap(712, 150, "SLOT_SLICE_COUNT_PARAM"), snap(764, 150, "SLOT_SLICE_MODE_PARAM"), sw(816, 150, "SLOT_RECORD_PARAM"),
    sw(868, 150, "SLOT_PATTERN_PARAM"), snap(920, 150, "SLOT_PATTERN_LENGTH_PARAM"),
    knob(712, 190, "RECORD_THRESHOLD_PARAM"), knob(764, 190, "TRANSIENT_THRESHOLD_PARAM"), sw(816, 190, "OVERDUB_PARAM"),
    sw(868, 190, "INPUT_MONITORING_PARAM"), sw(920, 190, "AUTO_RECORD_PARAM"),
    snap(712, 230, "STEP_SELECT_PARAM"), snap(764, 230, "STEP_SLICE_PARAM"), knob(816, 230, "STEP_PITCH_PARAM"),
    knob(868, 230, "STEP_VOLUME_PARAM"), sw(920, 230, "STEP_REVERSE_PARAM"),
    snap(712, 262, "STEP_REPEAT_PARAM"), knob(764, 262, "STEP_PROBABILITY_PARAM"), sw(816, 262, "STEP_MUTE_PARAM"),
]
for s in range(16):
    y = 250 + s * 32
    bank.append(f'\t\taddInput(createInputCentered<PJ301MPort>(Vec(1165.f, {y}.f), module, SampleJockey::SLOT{s+1}_SLICE_CV_INPUT));')
cpp = cpp.replace(anchor3, anchor3 + "\n".join(bank) + "\n", 1)
cpp_path.write_text(cpp)
print("cpp updated, lines:", len(cpp.splitlines()))

# SVG: shift FX row labels +20 (y 266/304/342) and add editor/bank labels.
svg_path = ROOT / "res" / "SampleJockey.svg"
svg = svg_path.read_text()
for old_y, new_y in [(342, 362), (304, 324), (266, 286)]:
    svg = re.sub(rf'(<text x="\d+" y="){old_y}(")', rf'\g<1>{new_y}\g<2>', svg)
def text(x, y, s, size=8):
    return f'  <text x="{x}" y="{y}" font-family="Arial, sans-serif" font-size="{size}" fill="#dfe9f0" text-anchor="middle">{s}</text>\n'
add = ""
rows = [
    (86, [(712, "Speed"), (764, "Link"), (816, "Reverse"), (868, "Loop Start"), (920, "Loop End"), (972, "Loop Xfade")]),
    (126, [(712, "Slice Count"), (764, "Slice Mode"), (816, "Record"), (868, "Pattern"), (920, "Pat Length")]),
    (166, [(712, "Rec Thresh"), (764, "Transient"), (816, "Overdub"), (868, "Monitoring"), (920, "Auto Rec")]),
    (206, [(712, "Step"), (764, "Step Slice"), (816, "Step Pitch"), (868, "Step Vol"), (920, "Step Rev")]),
    (238, [(712, "Step Repeat"), (764, "Step Prob"), (816, "Step Mute")]),
]
for y, items in rows:
    for x, lab in items:
        add += text(x, y, lab)
add += text(1165, 232, "Slice CV", 8)
for s in range(16):
    add += text(1165, 250 + s * 32 - 16, f"CV {s+1}", 7)
svg = svg.replace("</svg>", add + "</svg>", 1)
svg_path.write_text(svg)
print("svg labels updated")
