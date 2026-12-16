#!/usr/bin/env python3
"""Replica spot-checks for Beat-Quantize Recording maths."""
fails = []
def chk(name, cond):
    print(("PASS " if cond else "FAIL ") + name)
    if not cond: fails.append(name)

# Target frames: beats * 60/bpm * sr
def target(beats, bpm, sr): return round(beats * 60.0 / bpm * sr)
chk("4 beats at 120bpm 48k = 96000 frames", target(4, 120, 48000) == 96000)
chk("1 beat at 60bpm 44.1k = 44100", target(1, 60, 44100) == 44100)
chk("32 beats at 300bpm 48k", target(32, 300, 48000) == round(32*60/300*48000))
chk("target min clamp >=1", target(1, 300, 8000) >= 1)

# Trim level: threshold dB - 6.02dB == linear * 0.5
import math
chk("thr -6.02dB factor ~0.5", abs(10**(-6.0206/20) - 0.5) < 0.001)
def trim_len(buf_len, last_above):
    return last_above + 1 if 0 <= last_above < buf_len else buf_len
chk("trim removes silent tail", trim_len(100000, 47999) == 48000)
chk("trim no-audio keeps buffer (no -1 resize)", trim_len(500, -1) == 500)
chk("trim at end unchanged", trim_len(48000, 47999) == 48000)

# Silence duration 500ms sample count
chk("500ms at 48k = 24000 samples", int(48000*0.5) == 24000)

print("FAILURES:", fails if fails else "none")
raise SystemExit(1 if fails else 0)
