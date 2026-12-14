"""The per-call cost of Tracker.newest() from Python, on
the fake libeyelink_core recording at 2 kHz (the reader writes the newest
slot meanwhile), beside a bare module call (ysp.eye.now()) and the C call's
6.6 ns (docs/eye.md). docs/bindings.md quotes the numbers.

    python bench.py [calls] [runs]
"""
import sys
import time

import ysp.eye as ye


def per_call(fn, n):
    t0 = time.perf_counter_ns()
    for _ in range(n):
        fn()
    return (time.perf_counter_ns() - t0) / n


def main():
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 1_000_000
    runs = int(sys.argv[2]) if len(sys.argv) > 2 else 5
    ye.fake_reset(rate_hz=2000)
    with ye.Tracker(ye.Backend.EYELINK, fake=True, screen=(1920, 1080), no_elevate=True) as eye:
        if not eye.wait_running(5.0):
            raise SystemExit(eye.error)
        eye.record_start()
        time.sleep(0.2)
        assert eye.newest() is not None
        calls = [("ysp.eye.now()", ye.now), ("Tracker.newest()", eye.newest)]
        res = {name: [] for name, _ in calls}
        for _ in range(runs):
            for name, fn in calls:
                res[name].append(per_call(fn, n))
            eye.samples()   # the ring holds 8 s at 2 kHz; keep it from filling
        st = eye.stats()
        eye.record_stop()
    print("%d calls x %d runs, the reader at %.0f Hz" % (n, runs, st["measured_hz"]))
    for name, v in res.items():
        v.sort()
        print("%-18s median %6.1f ns  min %6.1f  max %6.1f" % (name, v[len(v) // 2], v[0], v[-1]))


if __name__ == "__main__":
    main()
