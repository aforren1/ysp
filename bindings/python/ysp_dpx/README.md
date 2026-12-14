# ysp-dpx

Python binding of `ysp/dpx.h`: VPixx devices (DATAPixx, VIEWPixx, PROPixx)
on the ysp_rt clock. libdpx is loaded at run time, so the package has no
build-time or run-time dependency on the VPixx software. It depends on
`ysp-input`, which owns the `Kind` and `Tier` classes.

```python
import ysp.dpx as dpx
import ysp.input as yin

with dpx.Dpx("vpixx") as d:            # finds libdpx, opens the first device
    d.pulse(12, 0.001)                 # DOUT 15:0 = 12 for 1 ms, timed by the device
    for e in d.wait(1.0):              # RESPONSEPixx buttons, t in seconds on now()
        print(e.t, e.control, e.type == yin.EventType.PRESS)
    d.seq_set(dpx.Seq.QUAD4X)          # the PROPixx at 480 Hz
    sf = dpx.subframes(dpx.Seq.QUAD4X, 1920, 1080, period_ns=d.video()["period_ns"])
```

An enum argument takes a member of its class only (`dpx.PixelMode.RGB`,
`dpx.Seq.QUAD4X`, `dpx.Model.PROPIXX`). A name or a bare int gives
`TypeError`. Results are members too. The type stub is in `ysp-stubs/`.

Without a device, use the simulated system: `dpx.Dpx("vpixx", lib=dpx.Sim())`.

- The API and the decisions: `docs/bindings.md`, "VPixx: ysp.dpx, ysp_dpx".
- The header's manual: `docs/dpx.md`.
- Tests: `pytest tests -q` (no device needed).
- Costs: `python bench.py`.

Build from the repository with `uv pip install bindings/python/ysp_dpx`.
For an sdist, stage the headers first (see `MANIFEST.in`).
