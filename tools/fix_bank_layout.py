#!/usr/bin/env python3
"""Fix the Phase-2 button bank layout: per-group button+CV jack pairs,
panel widened to 1190px. Replaces the bank widget block and SVG labels."""
import pathlib, re

ROOT = pathlib.Path(__file__).resolve().parent.parent
cpp_path = ROOT / "src" / "SampleJockey.cpp"
cpp = cpp_path.read_text()

bank = []
for g in range(8):
    pair_x = 1035 if g % 2 == 0 else 1115
    y = 70 + (g // 2) * 40
    bank.append(f'\t\taddParam(createParamCentered<CKSS>(Vec({pair_x}.f, {y}.f), module, SampleJockey::GROUP{g+1}_BUTTON_PARAM));')
    bank.append(f'\t\taddInput(createInputCentered<PJ301MPort>(Vec({pair_x+40}.f, {y}.f), module, SampleJockey::GROUP{g+1}_CV_INPUT));')
for s in range(16):
    x = 1035 if s % 2 == 0 else 1115
    y = 250 + (s // 2) * 32
    bank.append(f'\t\taddParam(createParamCentered<CKSS>(Vec({x}.f, {y}.f), module, SampleJockey::SLOT{s+1}_BUTTON_PARAM));')

start = cpp.index('\t\taddParam(createParamCentered<CKSS>(Vec(1035.f, 70.f), module, SampleJockey::GROUP1_BUTTON_PARAM));')
end = cpp.index('\t}\n\n\tvoid step()')
cpp = cpp[:start] + "\n".join(bank) + "\n" + cpp[end:]
cpp_path.write_text(cpp)
print("widget bank replaced:", len(bank), "lines")

svg_path = ROOT / "res" / "SampleJockey.svg"
svg = svg_path.read_text()
svg = svg.replace('width="1170" height="560" viewBox="0 0 1170 560"', 'width="1190" height="560" viewBox="0 0 1190 560"', 1)
svg = svg.replace('width="1166" height="556"', 'width="1186" height="556"', 1)
# Drop previously generated bank labels.
svg = re.sub(r'^.*>(Group \d|CV \d|Slot \d+|Trigger Groups|Slot Buttons)</text>.*\n', '', svg, flags=re.M)
def text(x, y, s, size=8):
    return f'  <text x="{x}" y="{y}" font-family="Arial, sans-serif" font-size="{size}" fill="#dfe9f0" text-anchor="middle">{s}</text>\n'
add = text(1100, 42, "Trigger Groups", 9)
for g in range(8):
    x = 1035 if g % 2 == 0 else 1115
    y = 70 + (g // 2) * 40
    add += text(x, y - 18, f"Group {g+1}")
    add += text(x + 40, y - 18, f"CV {g+1}")
add += text(1100, 232, "Slot Buttons", 9)
for s in range(16):
    x = 1035 if s % 2 == 0 else 1115
    y = 250 + (s // 2) * 32
    add += text(x, y - 12, f"Slot {s+1}", 7)
svg = svg.replace("</svg>", add + "</svg>", 1)
svg_path.write_text(svg)
print("svg relaid")
