"""ysp.eye on the fake libeyelink_core: calibrate, record a few trials with
marks, read the gaze each frame, drain the samples and events, and receive
the EDF file.

    python example.py                       # the fake, no tracker
    python example.py --eyelink 100.1.1.1   # a real EyeLink Host PC

The frame loop here is a sleep; in an experiment it is the display's flip.
"""
import os
import sys
import tempfile
import time

import ysp.eye as ye

real = "--eyelink" in sys.argv
if real:
    eye = ye.Tracker(ye.Backend.EYELINK, address=sys.argv[sys.argv.index("--eyelink") + 1], screen=(1920, 1080))
else:
    eye = ye.Tracker(ye.Backend.EYELINK, fake=True, screen=(1920, 1080), no_elevate=True)
if not eye.wait_running(10.0):
    raise SystemExit("tracker: %s" % eye.error)
print(eye.info()["model"], eye.info()["lib"])

# Calibration: the caller draws the target and polls; the tracker decides.
eye.cal_start(ye.CalWhat.CALIBRATE)
seen = 0
while True:
    c = eye.cal_poll()
    if c.state == ye.CalState.RESULT:
        print("calibration result:", c.message or c.result)
        eye.cal_accept()              # keep; cal_stop() discards
    elif c.state in (ye.CalState.DONE, ye.CalState.FAILED, ye.CalState.ABORTED):
        print("calibration:", c.state.name)
        break
    elif c.visible and c.target_seq != seen:
        seen = c.target_seq
        print("target at", c.x, c.y)  # draw it here
        if not real:
            eye.cal_accept()          # the operator accepts on a real tracker
    time.sleep(0.016)

eye.file_open("demo.edf")
eye.record_start()
for trial in range(3):
    onset = ye.now() + 0.05           # the flip time of the stimulus
    eye.mark("TRIAL %d TARGET_ON" % (trial + 1), onset)
    end = onset + 0.5
    while ye.now() < end:
        s = eye.newest()              # about 0.13 us: call it every frame
        if s is not None and s.flags & ye.SampleFlag.LEFT:
            pass                      # gaze-contingent drawing uses s.x_left, s.y_left here
        time.sleep(0.016)
    print("trial", trial + 1, "last gaze", None if s is None else (round(s.x_left), round(s.y_left)))
eye.record_stop()

cols = eye.samples()                  # array.array columns; numpy.asarray(cols["t"]) needs no copy
print(len(cols["t"]), "samples,", len(eye.events()), "events")
eye.file_close()
dest = os.path.join(tempfile.mkdtemp(), "demo.edf")
print(eye.file_receive("", dest), "bytes in", dest)
eye.close()
