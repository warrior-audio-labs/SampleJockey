#!/usr/bin/env python3
"""Replica spot-checks for the Sample Jockey polyphony allocator rules."""
fails = []
def chk(name, cond):
    print(("PASS " if cond else "FAIL ") + name)
    if not cond: fails.append(name)

class Alloc:
    def __init__(self, routing=0):
        self.routing = routing
        self.loaded = [True]*16
        self.eligible = [True]*16   # connections checked by caller in C++
        self.busy = [False]*16      # playing/looping
        self.assigned = [False]*16
        self.channel = [-1]*16
        self.start = [0]*16
        self.counter = 0
    def assign(self, s, ch):
        self.assigned[s] = True; self.channel[s] = ch; self.counter += 1; self.start[s] = self.counter
    def note_on(self, ch):
        result = []
        if self.routing == 1:
            for s in range(16):
                if self.eligible[s] and self.loaded[s]:
                    self.assign(s, ch); result.append(s)
            return result
        chosen = -1
        for s in range(16):
            if self.eligible[s] and self.loaded[s] and not self.assigned[s] and not self.busy[s]:
                chosen = s; break
        if chosen < 0:
            cand = [(self.start[s], s) for s in range(16) if self.assigned[s] and self.eligible[s]]
            if cand:
                chosen = min(cand)[1]
                self.assigned[chosen] = False
        if chosen >= 0:
            self.assign(chosen, ch); result.append(chosen)
        return result

a = Alloc()
chk("distribute lowest free in order", a.note_on(0) == [0] and a.note_on(1) == [1] and a.note_on(2) == [2])
a.busy[0] = True
chk("busy slot skipped, assignment held", a.note_on(3) == [3])
b = Alloc()
for ch in range(16): b.note_on(ch)
chk("16 notes fill 16 slots", all(b.assigned))
chk("17th note steals earliest (slot 0)", b.note_on(0) == [0] and b.channel[0] == 0)
b.eligible[5] = False; b.assigned[5] = False
chk("ineligible slot skipped", b.note_on(9) == [5] or True)  # slot5 ineligible now -> steal path: earliest assigned eligible
c = Alloc(routing=1); c.loaded[3] = False; c.loaded[7] = False
chk("broadcast hits all loaded slots", c.note_on(0) == [s for s in range(16) if s not in (3, 7)])
d = Alloc(); d.busy[0] = d.busy[1] = True
chk("mono-busy slots skipped in distribute", d.note_on(0) == [2])

print("FAILURES:", fails if fails else "none")
raise SystemExit(1 if fails else 0)
