#!/usr/bin/env python3
"""Replica spot-checks for Sample Jockey trigger groups + MIDI mapping."""
fails = []
def chk(name, cond):
    print(("PASS " if cond else "FAIL ") + name)
    if not cond: fails.append(name)

# Membership masks: slot belongs to group g iff mask bit g set.
mask = [0]*16
def toggle(s, g): mask[s] ^= (1 << g)
toggle(0, 0); toggle(0, 1); toggle(4, 0); toggle(9, 1)
chk("multiple membership", mask[0] == 0b11 and mask[4] == 0b01 and mask[9] == 0b10)
def members(g): return [s for s in range(16) if mask[s] >> g & 1]
chk("group1 members", members(0) == [0, 4])
chk("group2 members", members(1) == [0, 9])
toggle(0, 0)
chk("untoggle removes only that bit", members(0) == [4] and members(1) == [0, 9])

# MIDI mapping ranges.
def midi_target(note):
    if 36 <= note <= 43: return ("group", note - 36)
    if 44 <= note <= 59: return ("slot", note - 44)
    return None
chk("MIDI group range", midi_target(36) == ("group", 0) and midi_target(43) == ("group", 7))
chk("MIDI slot range", midi_target(44) == ("slot", 0) and midi_target(59) == ("slot", 15))
chk("MIDI outside ignored", midi_target(35) is None and midi_target(60) is None and midi_target(127) is None)

# Exclusive forcing replica: group edges in order, later rise wins.
def exclusive_step(toggles, edges, mode=0):
    t = list(toggles)
    for g in range(8):
        if edges[g]:
            t[g] = True  # the rising source itself turns this group on
            if mode == 0:
                for og in range(8):
                    if og != g: t[og] = False
    return t

t = exclusive_step([True]+[False]*7, [False, True]+[False]*6)
chk("exclusive: G2 rise forces G1 off", t == [False, True] + [False]*6)
t2 = exclusive_step([True]+[False]*7, [False, True]+[False]*6, mode=1)
chk("independent: G2 rise leaves G1 on", t2 == [True, True] + [False]*6)
t3 = exclusive_step([False]*8, [True, True] + [False]*6)
chk("exclusive same-sample: last rise wins", t3 == [False, True] + [False]*6)

print("FAILURES:", fails if fails else "none")
raise SystemExit(1 if fails else 0)
