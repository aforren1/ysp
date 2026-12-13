"""ysp.dpx: open a VPixx system, show its identity and capabilities, log
RESPONSEPixx presses for 5 s and send a 1 ms code on each. Without a device,
pass --sim for the simulated system (no presses come).

    python example.py [--sim]
"""
import sys

import ysp.dpx as dpx

lib = dpx.Sim() if "--sim" in sys.argv else None
try:
    d = dpx.Dpx("example", lib=lib)
except dpx.Error as e:
    sys.exit(e.args[0])
with d:
    ident = d.identity()
    print(ident["model_name"], "firmware", ident["firmware"], "serial", ident["serial"])
    for feat, (answer, why) in d.caps().items():
        print("  %-10s %-3s %s" % (feat, answer, why))
    v = d.video()
    print("video %dx%d, period %.6f ms, mode %s" % (v["w"], v["h"], v["period"] * 1e3, v["mode_name"]))
    end = dpx.now() + 5.0
    while dpx.now() < end:
        for e in d.wait(end - dpx.now() if end > dpx.now() else 0):
            if e.type == dpx.PRESS:
                d.pulse(e.control, 0.001)
                print("button %d at %.6f s (+/- %.1f us)" % (e.control, e.t, e.unc * 1e6))
