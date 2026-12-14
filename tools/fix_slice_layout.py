#!/usr/bin/env python3
"""Fix Slice CV jack layout: 2 columns x 8 rows aligned with slot-button
rows, panel widened 1190 -> 1310px. Replaces generated jack lines + SVG."""
import pathlib, re

ROOT = pathlib.Path(__file__).resolve().parent.parent
cpp_path = ROOT / "src" / "SampleJockey.cpp"
cpp = cpp_path.read_text()

def jack_line(s):
    x = 1215 if s % 2 == 0 else 1275
    y = 250 + (s // 2) * 32
    return f'\t\taddInput(createInputCentered<PJ301MPort>(Vec({x}.f, {y}.f), module, SampleJockey::SLOT{s+1}_SLICE_CV_INPUT));'

# Replace each generated slice-CV jack line in place (same order).
for s in range(16):
    pat = re.compile(rf'\t\taddInput\(createInputCentered<PJ301MPort>\(Vec\(1165\.f, \d+\.f\), module, SampleJockey::SLOT{s+1}_SLICE_CV_INPUT\)\);')
    cpp, n = pat.subn(jack_line(s), cpp, count=1)
    assert n == 1, s
cpp_path.write_text(cpp)
print("jack lines relaid")

svg_path = ROOT / "res" / "SampleJockey.svg"
svg = svg_path.read_text()
svg = svg.replace('width="1190" height="560" viewBox="0 0 1190 560"', 'width="1310" height="560" viewBox="0 0 1310 560"', 1)
svg = svg.replace('width="1186" height="556"', 'width="1306" height="556"', 1)
# Remove old slice-CV labels/header (x=1165 lines).
lines = svg.splitlines(keepends=True)
kept = [ln for ln in lines if not (('x="1165"' in ln) and ('>CV ' in ln or '>Slice CV<' in ln))]
svg = "".join(kept)
def text(x, y, s, size=7):
    return f'  <text x="{x}" y="{y}" font-family="Arial, sans-serif" font-size="{size}" fill="#dfe9f0" text-anchor="middle">{s}</text>\n'
add = text(1245, 232, "Slice CV", 8)
for s in range(16):
    x = 1215 if s % 2 == 0 else 1275
    y = 250 + (s // 2) * 32
    add += text(x, y - 14, f"CV {s+1}")
svg = svg.replace("</svg>", add + "</svg>", 1)
svg_path.write_text(svg)
print("svg relaid")
