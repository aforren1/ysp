"""ysp.box on a capture made here: decode a line board's bytes, read in
chunks, as an analysis would decode a raw capture of a session.

    python example.py

No device is needed: the bytes are made below, split where a serial read
could split them.
"""
import ysp.box as box
import ysp.input as yin

capture = [   # (read time in seconds on the ysp_rt clock, the bytes of that read)
    (10.000, b"I ysp-line 1 teensy41 left\nS 1000000\n"),
    (10.050, b"E 1049000 1 1\nE 10"),       # a line split across two reads
    (10.070, b"62000 1 0\nQ 7 1070500\n"),
    (10.100, b"S 1100000\nO 1100200 5\n"),
]

F = box.Family
d = box.Decoder(F.LINE, kind=yin.Kind.BOX, device=1)
pairs = []
for t, chunk in capture:
    r = d.decode(chunk, t)
    for e in r.events:
        what = yin.EventType(e.type).name.lower()   # the event's fields are plain ints
        print(f"read at {e.t:.3f} s: {what} of channel {e.control:d} at board tick {e.ticks:d}")
    for o in r.outputs:
        print(f"the board set its outputs to {o.code:d} at tick {o.ticks:d}")
    for s in r.text:
        print("identity:", s)
    pairs += [(t, p.ticks, p.probe) for p in r.pairs]

print("clock pairs (read time, board ticks, probe):", pairs)
print(f"one tick is {box.tick(F.LINE):g} s; {d.frames:d} frames, {d.garbage:d} garbage bytes")

# The bytes a host writes: a trigger code on a Brain Products TriggerBox and
# a 2 ms pulse that a line board times itself.
print("triggerbox set 12:", box.encode(F.TRIGGERBOX, box.Op.SET, 12))
print("line pulse 5 for 2 ms:", box.encode(F.LINE, box.Op.PULSE, 5, 0.002))
