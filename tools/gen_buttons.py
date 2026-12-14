#!/usr/bin/env python3
"""Insert Phase-2 (buttons/groups/MIDI) generated lines into SampleJockey.cpp
and the panel SVG: enum entries are done by hand in the editor; this script
inserts config lines, CV input configs, bank widget lines, and SVG labels."""
import pathlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
cpp_path = ROOT / "src" / "SampleJockey.cpp"
cpp = cpp_path.read_text()

# Config: toggle switches after MASTER_PROTECTION config line.
anchor = '\t\tconfigSwitch(MASTER_PROTECTION_PARAM, 0.f, 1.f, 1.f, "Master Output Protection", {"Off", "On"});\n'
assert anchor in cpp and "SLOT1_BUTTON_PARAM" not in cpp.split("Master Output Protection")[1].split("\n")[1]
lines = []
for s in range(16):
    lines.append(f'\t\tconfigSwitch(SLOT{s+1}_BUTTON_PARAM, 0.f, 1.f, 0.f, "Slot {s+1} Play Button", {{"Off", "On"}});')
for g in range(8):
    lines.append(f'\t\tconfigSwitch(GROUP{g+1}_BUTTON_PARAM, 0.f, 1.f, 0.f, "Trigger Group {g+1} Button", {{"Off", "On"}});')
cpp = cpp.replace(anchor, anchor + "\n".join(lines) + "\n", 1)

# Group CV input configs after POLY_GATE config.
anchor2 = '\t\tconfigInput(POLY_GATE_INPUT, "Poly Gate Input");\n'
assert anchor2 in cpp
lines2 = [f'\t\tconfigInput(GROUP{g+1}_CV_INPUT, "Trigger Group {g+1} CV Input");' for g in range(8)]
cpp = cpp.replace(anchor2, anchor2 + "\n".join(lines2) + "\n", 1)

# Widget bank lines after POLY_GATE jack.
anchor3 = '\t\taddInput(createInputCentered<PJ301MPort>(Vec(920.f, 478.f), module, SampleJockey::POLY_GATE_INPUT));\n'
assert anchor3 in cpp
bank = []
# Group toggles: 2 cols x 4 rows, CV jack right of each.
for g in range(8):
    x = 1035 if g % 2 == 0 else 1095
    y = 70 + (g // 2) * 40
    bank.append(f'\t\taddParam(createParamCentered<CKSS>(Vec({x:.1f}f, {y:.1f}f), module, SampleJockey::GROUP{g+1}_BUTTON_PARAM));')
    bank.append(f'\t\taddInput(createInputCentered<PJ301MPort>(Vec(1125.f, {y:.1f}f), module, SampleJockey::GROUP{g+1}_CV_INPUT));')
# Slot toggles: 2 cols x 8 rows.
for s in range(16):
    x = 1035 if s % 2 == 0 else 1095
    y = 250 + (s // 2) * 32
    bank.append(f'\t\taddParam(createParamCentered<CKSS>(Vec({x:.1f}f, {y:.1f}f), module, SampleJockey::SLOT{s+1}_BUTTON_PARAM));')
cpp = cpp.replace(anchor3, anchor3 + "\n".join(bank) + "\n", 1)
cpp_path.write_text(cpp)
print("cpp lines now", len(cpp.splitlines()))

# SVG: widen to 1170 and add bank labels.
svg_path = ROOT / "res" / "SampleJockey.svg"
svg = svg_path.read_text()
svg = svg.replace('width="990" height="560" viewBox="0 0 990 560"', 'width="1170" height="560" viewBox="0 0 1170 560"', 1)
svg = svg.replace('width="986" height="556"', 'width="1166" height="556"', 1)
def text(x, y, s, size=8):
    return f'  <text x="{x}" y="{y}" font-family="Arial, sans-serif" font-size="{size}" fill="#dfe9f0" text-anchor="middle">{s}</text>\n'
add = text(1065, 42, "Trigger Groups", 9)
for g in range(8):
    x = 1035 if g % 2 == 0 else 1095
    y = 70 + (g // 2) * 40
    add += text(x, y - 18, f"Group {g+1}")
    add += text(1125, y - 18, f"CV {g+1}")
add += text(1065, 232, "Slot Buttons", 9)
for s in range(16):
    x = 1035 if s % 2 == 0 else 1095
    y = 250 + (s // 2) * 32
    add += text(x, y - 12, f"Slot {s+1}", 7)
assert "</svg>" in svg
svg = svg.replace("</svg>", add + "</svg>", 1)
svg_path.write_text(svg)
print("svg widened + labels added")
