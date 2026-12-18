"""Tests for ysp.parallel that need no port. The unit checks run before the
library is called, so a Port that never opened reaches them; the calls that
pass them then fail with Error (port not open), which proves the value got
through."""
import math
import os
import re
import sys
import time

import pytest

import ysp.parallel as ypar


def unopened():
    # __new__ without __init__: a zeroed handle, which the library treats as
    # closed.
    return ypar.Port.__new__(ypar.Port)


def test_version_matches_pyproject():
    path = os.path.join(os.path.dirname(__file__), "..", "pyproject.toml")
    if not os.path.exists(path):
        pytest.skip("pyproject.toml is not beside the tests")
    with open(path, encoding="utf-8") as f:
        m = re.search(r'^version\s*=\s*"([^"]+)"', f.read(), re.M)
    assert m, "no version in pyproject.toml"
    assert ypar.__version__ == m.group(1)


def test_now_is_seconds_on_one_clock():
    t0 = ypar.now()
    time.sleep(0.05)
    t1 = ypar.now()
    assert isinstance(t0, float)
    assert 0.04 < t1 - t0 < 1.0
    assert not hasattr(ypar, "now_us")


def test_constants_are_seconds():
    assert ypar.DEFAULT_RT_RUNTIME == pytest.approx(0.001)
    assert ypar.DEFAULT_RT_DEADLINE == pytest.approx(0.010)
    assert ypar.DEFAULT_RT_PERIOD == pytest.approx(0.010)
    for old in ("DEFAULT_RT_RUNTIME_NS", "DEFAULT_RT_DEADLINE_NS", "DEFAULT_RT_PERIOD_NS"):
        assert not hasattr(ypar, old)


@pytest.mark.parametrize("kw, exc", [
    ({"rt_runtime": -0.001}, ValueError),
    ({"rt_deadline": math.nan}, ValueError),
    ({"rt_period": math.inf}, ValueError),
    ({"rt_period": 1e10}, OverflowError),
    ({"rt_runtime_ns": 500000}, TypeError),        # the old keyword is gone
])
def test_open_refuses_bad_times(kw, exc):
    with pytest.raises(exc):
        ypar.Port(**kw)


@pytest.mark.parametrize("call", ["pulse", "pulse_async"])
def test_pulse_width_in_seconds(call):
    p = unopened()
    with pytest.raises(ypar.Error):
        getattr(p, call)(0x55, 0.002)
    with pytest.raises(ypar.Error):
        getattr(p, call)(0x55, width=0)
    for bad, exc in ((-0.001, ValueError), (math.inf, ValueError),
                     (math.nan, ValueError), (1e10, OverflowError),
                     (None, TypeError)):
        with pytest.raises(exc):
            getattr(p, call)(0x55, bad)
    with pytest.raises(TypeError):
        getattr(p, call)(0x55, usec=2000)
    with pytest.raises(ValueError):
        getattr(p, call)(256, 0.002)


def test_sched_in_seconds():
    assert unopened().sched == {"runtime": 0.0, "deadline": 0.0, "period": 0.0}


WIN = os.name == "nt"
NO_PORT = "/dev/ysp-test-no-such-parport"


def _inpout_present():
    dirs = [os.path.dirname(sys.executable),
            os.path.join(os.environ.get("SystemRoot", r"C:\Windows"), "System32")]
    return any(os.path.exists(os.path.join(d, n)) for d in dirs for n in ("inpoutx64.dll", "inpout32.dll"))


def _is_root():
    return hasattr(os, "geteuid") and os.geteuid() == 0


def test_open_without_a_port():
    # Port() with no device and no base opens the only port the system
    # lists (ysp/parallel.h v0.6.0; before, /dev/parport0 or 0x378). A unit
    # test must not open a real port, so this runs only where the list is
    # empty (a CI runner, most machines): the refusal says what to check.
    # On Windows also only without InpOut: with the rule broken, the open
    # would load it and write to a guessed base.
    if ypar.list_ports():
        pytest.skip("this system lists a parallel port, and a unit test does not open a real port")
    if WIN and _inpout_present():
        pytest.skip("an InpOut DLL is installed: a broken check would write to a port")
    if WIN:
        want = r"^no parallel port listed: Windows lists no LPT port with an I/O base.*desc\.base_addr"
    else:
        want = r"^no parallel port listed: no /dev/parport<N> that this user can read and write.*group lp"
    with pytest.raises(ypar.Error, match=want):
        ypar.Port(rt_runtime=0.0005, rt_deadline=0.002, rt_period=0.002)


def test_what_was_opened():
    # v0.6.0: name and base_addr say which port a Port drives; "" and 0
    # before an open
    p = unopened()
    assert p.name == "" and p.base_addr == 0
    for info in ypar.list_ports():
        assert isinstance(info["name"], str) and isinstance(info["base_addr"], int)


# A field the backend does not read raises before any device is touched
# (ysp/parallel.h v0.5.0). Before, Port(base_addr=0x378) on Linux opened
# /dev/parport0, and Port(device="LPT2") on Windows wrote to 0x378.
# A unit test must not open a real port, even with the rule broken: a ppdev
# desc names a missing device unless the system lists no port, direct runs
# only without root (ioperm fails), and the Windows refusals run only where
# no InpOut DLL could load (Port has no dll_path).


def test_ppdev_refuses_a_base():
    if WIN:
        pytest.skip("ppdev is Linux only")
    kws = [{"base_addr": 0x378, "device": NO_PORT},
           {"base_addr": 0x278, "device": NO_PORT, "backend": ypar.Backend.PPDEV}]
    if not ypar.list_ports():
        # the reported case: no device, so a dropped base opens the only
        # port listed; with none listed, no port can open
        kws.append({"base_addr": 0x378})
    for kw in kws:
        with pytest.raises(ypar.Error, match=r"^desc\.base_addr 0x[0-9A-F]+: the ppdev backend.*desc\.device"):
            ypar.Port(**kw)


def test_base_backends_refuse_a_device():
    # DIRECT on Linux, the default INPOUT on Windows; the refusal comes
    # before ioperm() or LoadLibrary
    if WIN and _inpout_present():
        pytest.skip("an InpOut DLL is installed: a broken check would write to a port")
    if not WIN and _is_root():
        pytest.skip("root: a broken check would get ioperm() and write to a port")
    b = ypar.Backend.INPOUT if WIN else ypar.Backend.DIRECT
    name = "inpout" if WIN else "direct"
    for kw in ({"device": "LPT2"}, {"exclusive": True}):
        if WIN:
            kws = [kw, dict(kw, backend=b)]
        else:
            kws = [dict(kw, backend=b)]
        for k in kws:
            with pytest.raises(ypar.Error, match=r"^desc\.(device|exclusive)\b.* the %s backend" % name):
                ypar.Port(**k)


def test_a_named_device_reaches_ppdev():
    if WIN:
        pytest.skip("ppdev is Linux only")
    with pytest.raises(ypar.Error, match=r"^open\(/dev/ysp-test-no-such-parport\)"):
        ypar.Port(device=NO_PORT, exclusive=True)


# --- one way: enums (docs/bindings.md, "One way: enums") -----------------------

def test_classes():
    import enum
    want = {
        ypar.Backend: [("DEFAULT", 0), ("PPDEV", 1), ("DIRECT", 2), ("INPOUT", 3)],
        ypar.Status: [("ERROR", 0x08), ("SELECT", 0x10), ("PAPER", 0x20), ("ACK", 0x40), ("BUSY", 0x80)],
        ypar.Control: [("STROBE", 0x01), ("AUTOFEED", 0x02), ("INIT", 0x04), ("SELECT", 0x08), ("DIR", 0x20)],
    }
    for c, members in want.items():
        assert c.__module__ == "ysp.parallel" and c.__doc__
        assert issubclass(c, enum.IntEnum if c is ypar.Backend else enum.IntFlag)
        assert [(m.name, int(m)) for m in c] == members


def test_base_addresses_stay_ints():
    # base_addr takes any address; LPT1 to LPT3 are three common ones
    assert (ypar.LPT1, ypar.LPT2, ypar.LPT3) == (0x378, 0x278, 0x3BC)
    assert all(type(a) is int for a in (ypar.LPT1, ypar.LPT2, ypar.LPT3))


def test_policy_is_ysp_rt_policy():
    import ysp.rt
    assert not hasattr(ypar, "Policy")
    assert unopened().async_policy is ysp.rt.Policy.NONE


@pytest.mark.parametrize("bad", ["direct", "DIRECT", 2, True, None])
def test_backend_takes_members_only(bad):
    with pytest.raises(TypeError, match=r"backend: expected ysp\.parallel\.Backend"):
        ypar.Port(backend=bad)


def test_backend_refuses_another_class():
    with pytest.raises(TypeError, match=r"backend: expected ysp\.parallel\.Backend, got Status"):
        ypar.Port(backend=ypar.Status.BUSY)


def test_register_masks_take_members_only():
    p = unopened()
    for bad in (0x04, "init", None, True, ypar.Status.ERROR):
        with pytest.raises(TypeError, match=r"value: expected ysp\.parallel\.Control"):
            p.write_control(bad)
        with pytest.raises(TypeError, match=r"mask: expected ysp\.parallel\.Control"):
            p.set_control_bit(bad, True)
    for bad in (0x80, "busy", None, ypar.Control.INIT):
        with pytest.raises(TypeError, match=r"mask: expected ysp\.parallel\.Status"):
            p.get_status_bit(bad)
    # members (and combinations, and the empty set) reach the library, which
    # refuses the closed handle
    for call in (lambda: p.write_control(ypar.Control.INIT | ypar.Control.SELECT),
                 lambda: p.write_control(ypar.Control(0)),
                 lambda: p.set_control_bit(ypar.Control.STROBE, True),
                 lambda: p.get_status_bit(ypar.Status.BUSY),
                 p.read_status, p.read_control):
        with pytest.raises(ypar.Error):
            call()


def test_data_byte_is_a_number():
    p = unopened()
    with pytest.raises(ypar.Error):
        p.write_data(0x55)
    with pytest.raises(ValueError):
        p.write_data(256)


def test_unopened_backend_is_a_member():
    assert unopened().backend is ypar.Backend.DEFAULT


def test_list_ports_backend_is_a_member():
    for info in ypar.list_ports():
        assert isinstance(info["backend"], ypar.Backend)


def test_no_flat_constants():
    public = sorted(n for n in vars(ypar) if not n.startswith("_"))
    assert public == ["Backend", "Control", "DEFAULT_RT_DEADLINE", "DEFAULT_RT_PERIOD", "DEFAULT_RT_RUNTIME",
                      "Error", "LPT1", "LPT2", "LPT3", "Port", "Status", "list_ports", "now"]
