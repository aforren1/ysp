#!/usr/bin/env python3
"""Minimal ysp_parallel Python demo.

Build/install first (from this directory):
    pip install .
or build in place:
    python setup.py build_ext --inplace

Run (Linux ppdev needs device access; see the BACKENDS section of ysp/parallel.h):
    python example.py 0x2A
"""
import sys
import ysp.parallel as ypar


def main():
    code = int(sys.argv[1], 0) if len(sys.argv) > 1 else 0x01

    # No device and no base: the only port listed (ppdev on Linux, inpout on
    # Windows); with none or several, Error names each one found.
    # For raw x86 port I/O instead (root):
    #     ypar.Port(backend=ypar.Backend.DIRECT, base_addr=ypar.LPT1)
    with ypar.Port() as port:
        # a ppdev device's base is known only from parport_pc's record,
        # and 0x0 would read as an address
        base = f"0x{port.base_addr:X}" if port.base_addr else "unknown"
        print(f"port open ({port.name or 'no name'}, backend {port.backend.name}, base {base}, "
              f"async policy {port.async_policy.name})")

        port.pulse(code, width=0.002)          # blocking 2 ms trigger (seconds)
        print(f"sent trigger 0x{code:02X} (2 ms blocking pulse)")

        port.pulse_async(code, width=0.002)    # non-blocking; worker drops it
        print(f"queued async trigger 0x{code:02X}")

        status = port.read_status()            # a ypar.Status: the named bits that are set
        print(f"status = 0x{status:02X}  " + " ".join(f"{b.name.lower()}={bool(status & b)}" for b in ypar.Status))


if __name__ == "__main__":
    try:
        main()
    except ypar.Error as e:
        print(f"ysp_parallel error: {e}", file=sys.stderr)
        sys.exit(1)
