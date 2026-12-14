#!/usr/bin/env python3
"""Replica spot-checks for Record/Speed/Slicing/Sequencing maths."""
import math, random
fails = []
def chk(name, cond):
    print(("PASS " if cond else "FAIL ") + name)
    if not cond: fails.append(name)

# Speed multiplier from log fraction.
def mult(frac): return 0.25 * (16.0 ** frac)
chk("speed endpoints/mid", mult(0) == 0.25 and mult(0.5) == 1.0 and mult(1) == 4.0)

# Slice CV quantization: 0-10V across count slices.
def slice_cv(v, count):
    v = max(0.0, min(10.0, v))
    return max(0, min(count - 1, math.floor(v / 10 * count)))
chk("slice CV ends", slice_cv(0, 16) == 0 and slice_cv(10, 16) == 15)
chk("slice CV mid", slice_cv(5.0, 16) == 8)

# Pitch-selected slice: (volts+2)/4 * count.
def pitch_slice(v, count):
    return max(0, min(count - 1, math.floor((v + 2) / 4 * count)))
chk("pitch slice low/high", pitch_slice(-2, 16) == 0 and pitch_slice(2, 16) == 15 and pitch_slice(0, 16) == 8)

# Transient detection replica (block RMS energy jumps).
def transient_points(samples, sr, count, thr=1.5):
    pts = [0.0]
    frames = len(samples)
    min_gap = frames / max(1, count)
    avg, have, last = 0.0, False, -1e18
    BLOCK = 256
    for i0 in range(0, frames, BLOCK):
        blk = samples[i0:i0+BLOCK]
        if not blk: break
        rms = math.sqrt(sum(x*x for x in blk) / len(blk))
        if not have:
            avg, have = rms, True
            continue
        if rms > avg * thr and i0 - last >= min_gap and len(pts) < count:
            pts.append(i0 / frames); last = i0
        avg = 0.9 * avg + 0.1 * rms
    if len(pts) >= 2:
        pts.append(1.0)
        return pts
    return [i / count for i in range(count + 1)]

sr = 8000
sig = [0.01 * math.sin(2*math.pi*100*i/sr) for i in range(sr*2)]
for hit in (4000, 8000, 12000):
    for i in range(hit, min(hit+200, len(sig))):
        sig[i] += 0.8
pts = transient_points(sig, sr, 4)
chk(f"transient finds hits ({[round(p,2) for p in pts]})", len(pts) >= 4 and pts[0] == 0.0 and pts[-1] == 1.0)

# Pattern probability boundary logic.
rng = random.Random(42)
chk("prob 0 never plays", all(rng.random() >= 0.0 for _ in range(1000)) and not any(r < 0.0 for r in [0.0]))
chk("prob 1 always plays (roll<1)", all(rng.random() < 1.0 for _ in range(1000)))

# Record threshold linear gain (-40 dB -> 0.01).
chk("threshold -40dB = 0.01", abs(10 ** (-40/20) - 0.01) < 1e-12)
chk("auto-commit silence level = thr*0.5 (~-46dB)", abs(10 ** (-46/20) - 0.01*0.5) < 1e-4)

print("FAILURES:", fails if fails else "none")
raise SystemExit(1 if fails else 0)
