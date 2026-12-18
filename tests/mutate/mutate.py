# /// script
# requires-python = ">=3.11"
# ///
"""Mutation runner for the ysp headers.

Each mutant is one literal edit of a header, kept in a TOML file next to
this script. The runner copies the headers and tests/adapt into a work
directory, applies one mutant to the copy, builds the named test against
the copy, runs it and compares the result with an unmutated baseline.
It never writes to the repository: other people build against the
in-tree headers while a run is in progress.

    uv run tests/mutate/mutate.py                 every *.toml here
    uv run tests/mutate/mutate.py color.toml      one list
    uv run tests/mutate/mutate.py gfx.toml --only v04-06 v04-07
    uv run tests/mutate/mutate.py --check         anchors only, no builds

See tests/mutate/README.md.
"""
import argparse
import json
import os
import re
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
import tomllib
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
WIN = os.name == "nt"
LINUX = sys.platform.startswith("linux")
QUIET = os.environ.get("YSP_QUIET_FLAG", "C:/tmp/psy-quiet" if WIN else "/tmp/psy-quiet")
LOCK = os.environ.get("YSP_MEASURE_LOCK", "C:/tmp/psy-measure.lock" if WIN else "/tmp/psy-measure.lock")
EXE = ".exe" if WIN else ""

_print_lock = threading.Lock()


def say(*a):
    if STOPPING:   # stop_all() began: a result now would be a test it ended
        return
    with _print_lock:
        print(*a, flush=True)


def wait_quiet():
    # The quiet flag means another person needs the machine idle (no CPU or
    # GPU work at all); it is theirs to create and remove, never ours.
    noted = False
    while os.path.exists(QUIET):
        if not noted:
            say("quiet flag %s present: waiting" % QUIET)
            noted = True
        time.sleep(60)


def wait_idle():
    # Between mutants, also yield to a timing run: our builds would load
    # the CPU while someone holds the measurement lock.
    noted = False
    while True:
        wait_quiet()
        if not os.path.exists(LOCK):
            return
        if not noted:
            say("measurement lock %s held: pausing between mutants" % LOCK)
            noted = True
        time.sleep(30)


# --- toolchains --------------------------------------------------------------

def find_gcc():
    g = os.environ.get("YSP_MUT_GCC")
    if g:
        return g
    if WIN and os.path.exists(r"C:\tmp\winlibs\mingw64\bin\gcc.exe"):
        return r"C:\tmp\winlibs\mingw64\bin\gcc.exe"
    return shutil.which("gcc") or "gcc"


_msvc_env = None
_msvc_lock = threading.Lock()


def msvc_env():
    # vcvars64.bat takes seconds; run it once and reuse its environment.
    global _msvc_env
    with _msvc_lock:
        if _msvc_env is not None:
            return _msvc_env
        bat = os.environ.get("YSP_MUT_VCVARS")
        if not bat:
            vswhere = os.path.join(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"),
                                   "Microsoft Visual Studio", "Installer", "vswhere.exe")
            r = subprocess.run([vswhere, "-latest", "-products", "*", "-requires",
                                "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property",
                                "installationPath"], capture_output=True, text=True)
            root = r.stdout.strip().splitlines()[0] if r.stdout.strip() else ""
            bat = os.path.join(root, "VC", "Auxiliary", "Build", "vcvars64.bat")
        r = subprocess.run('cmd /s /c ""%s" >nul && set"' % bat, capture_output=True, text=True, shell=True)
        env = {}
        for line in r.stdout.splitlines():
            k, sep, v = line.partition("=")
            if sep:
                env[k] = v
        if "INCLUDE" not in env:
            raise SystemExit("MSVC environment not found (set YSP_MUT_VCVARS to vcvars64.bat)")
        _msvc_env = env
        return env


def build(test, inc, src_dir, out_dir, tag):
    """Builds test['source'] against the headers in inc; returns (exe, error)."""
    src = os.path.join(src_dir, os.path.basename(test["source"]))
    exe = os.path.join(out_dir, tag + EXE)
    if os.path.exists(exe):
        os.remove(exe)
    wait_quiet()
    if test.get("compiler", "gcc") == "msvc":
        cmd = ["cl", "/nologo"] + test.get("flags", []) + ["/I" + inc, src, "/Fe" + exe,
                                                           "/Fo" + out_dir + os.sep, "/link", "/nologo"] + test.get("libs", [])
        env = msvc_env()
        # CreateProcess searches the parent's PATH, not the one in env.
        path = next((v for k, v in env.items() if k.upper() == "PATH"), "")
        cmd[0] = shutil.which("cl", path=path) or "cl"
    else:
        gcc = find_gcc()
        # $VARS in flags and libs: a test that links a library outside the
        # system paths (SDL3 for screen_glx) names its prefix this way.
        # setupapi is a Windows import library; the lists that name it
        # (device, rigfile, net) also build on Linux and macOS without it.
        libs = [f for f in test.get("libs", []) if WIN or f != "-lsetupapi"]
        flags = [os.path.expandvars(f).replace("{repo}", REPO) for f in test.get("flags", [])]
        libs = [os.path.expandvars(f).replace("{repo}", REPO) for f in libs]
        cmd = [gcc] + flags + ["-I" + inc, "-o", exe, src] + libs
        env = dict(os.environ)
        env["PATH"] = os.path.dirname(gcc) + os.pathsep + env.get("PATH", "")
    # in a session of its own and in LIVE, as a test: stop_all() stops a
    # compiler too, which a signal to this script alone would not reach
    rc, out = run_bounded(cmd, None, True, env=env, cwd=out_dir)
    if rc != 0 or not os.path.exists(exe):
        msg = [l for l in out.splitlines() if "error" in l.lower()]
        return None, (msg[0] if msg else out.strip()[:300])
    return exe, None


def run_env(test, mutant):
    env = dict(os.environ)
    if test.get("compiler", "gcc") != "msvc":
        env["PATH"] = os.path.dirname(find_gcc()) + os.pathsep + env.get("PATH", "")
    for k in test.get("unset", []):
        env.pop(k, None)
    for k, v in test.get("env_default", {}).items():
        env.setdefault(k, v.replace("{repo}", REPO))
    for k, v in list(test.get("env", {}).items()) + list(mutant.get("env", {}).items()):
        env[k] = v.replace("{repo}", REPO)
    return env


FAIL_RE = re.compile(r"FAIL(?: at)? line \d+")


def fail_keys(text, ignore):
    """The failing checks, by line, without the measured values that vary."""
    keys = set()
    for line in text.splitlines():
        if "FAIL" not in line or any(re.search(p, line) for p in ignore):
            continue
        m = FAIL_RE.search(line)
        keys.add(line[:m.end()] if m else re.sub(r"[-+]?\d[\d.e+-]*", "#", line))
    return keys


TIMEOUT_MARK = "mutate.py: the test did not end in its timeout"
GUARD = []   # --guard: the command that each test run goes through
# From SIGTERM to SIGKILL at a timeout. Longer than a guard's own: the
# tests with a guard (tests/adapt/audio_alsa_test.c, screen_glx_test.c)
# kill their child 3 s after the TERM and then put the desktop back, which
# took at most 0.56 s (screen) and 21 ms (audio) on the Linux desktop
# (docs/screen.md "The display a run used"); a SIGKILL during that restore
# would leave a mode or a ramp set. 10 s leaves the restore 6 s.
GRACE_S = 10
LIVE = set()   # the tests, compilers and guard runs now (POSIX), stopped when this script is
LIVE_LOCK = threading.RLock()   # the handler below can run while this thread holds it
STOPPING = []   # not empty once stop_all() has begun: no test starts, no result is kept
CLEANUP = []    # the temporary work directory, removed by stop_all() too
SIGS = (signal.SIGINT, signal.SIGTERM, signal.SIGHUP) if not WIN else ()


def proc_scan(sids):
    """{sid: [(pid, process group), ...]}: the processes of these sessions
    that still run, from one pass over /proc (Linux; empty elsewhere, and
    where /proc is missing or hidden). A zombie has ended, unless it is a
    leader whose main thread called pthread_exit() while other threads
    run: then /proc/N/task lists more than one."""
    out = {s: [] for s in sids}
    if not LINUX or not sids:
        return out
    try:
        names = os.listdir("/proc")
    except OSError:
        return out
    want = {str(s): s for s in sids}
    me = os.getpid()
    for n in names:
        if not n.isdigit() or int(n) == me:
            continue
        try:
            with open("/proc/%s/stat" % n, "rb") as f:
                st = f.read().decode("latin-1")
        except OSError:
            continue
        rest = st[st.rfind(")") + 2:].split()
        if len(rest) < 4 or rest[3] not in want:
            continue
        if rest[0] == "Z":
            try:
                if len(os.listdir("/proc/%s/task" % n)) <= 1:
                    continue
            except OSError:
                continue
        out[want[rest[3]]].append((int(n), int(rest[2])))
    return out


def zombie(pid):
    """Whether /proc shows pid as ended and not yet reaped. False when
    /proc says nothing (missing, hidepid): the caller then trusts poll()."""
    try:
        with open("/proc/%d/stat" % pid, "rb") as f:
            st = f.read().decode("latin-1")
        return st[st.rfind(")") + 2:].split()[0] == "Z" and len(os.listdir("/proc/%d/task" % pid)) <= 1
    except (OSError, IndexError):
        return False


def running(ps):
    """Whether any process of these tests' sessions still runs: one /proc
    scan for all of them (Linux), so a test whose first process ended but
    whose children run (rt_test's SCHED_FIFO child) counts; else the first
    process by poll(), so a /proc that is missing or hidden still gives
    the grace. poll() reads None while this thread is inside a wait on
    the same Popen (stop_all() run in it); a zombie in /proc then says
    the first process ended. Elsewhere also the process group."""
    live = proc_scan([p.pid for p in ps])
    for p in ps:
        if live.get(p.pid):
            return True
        if p.poll() is None and not zombie(p.pid):
            return True
        if not LINUX:
            try:
                os.killpg(p.pid, 0)
                return True
            except OSError:
                pass
    return False


def stop_sessions(ps):
    """Processes that must end: SIGTERM to each one's process group, so a
    test's guard can put the desktop back, then up to one shared grace
    (the longest of theirs) while any of them runs, then SIGKILL to every
    process in each one's session (on Linux, where /proc lists sessions;
    elsewhere the group alone). A child in a process group of its own gets
    the SIGTERM only from its parent, or the SIGKILL. A --guard run's
    session gets the SIGTERM in every process group: a guard can start
    the --run-one in a group of its own (a shell with job control)."""
    for p in ps:
        try:
            os.killpg(p.pid, signal.SIGTERM)
        except OSError:
            pass
    for sid, procs in proc_scan([p.pid for p in ps if getattr(p, "ysp_groups", False)]).items():
        for g in sorted({g for _, g in procs if g != sid}):
            try:
                os.killpg(g, signal.SIGTERM)
            except OSError:
                pass
    end = time.monotonic() + max([getattr(p, "ysp_grace", GRACE_S) for p in ps] or [0])
    while time.monotonic() < end and running(ps):
        time.sleep(0.05)
    for _ in range(3):
        live = proc_scan([p.pid for p in ps])
        left = [q for procs in live.values() for q, _ in procs]
        for p in ps:
            try:
                os.killpg(p.pid, signal.SIGKILL)
            except OSError:
                pass
        for q in left:
            try:
                os.kill(q, signal.SIGKILL)
            except OSError:
                pass
        if not left:
            break
        time.sleep(0.2)


def park():
    """A worker after stop_all() began: it starts nothing and keeps no
    result; stop_all() ends the process."""
    while True:
        time.sleep(3600)


def run_bounded(cmd, timeout, capture, grace=GRACE_S, groups=False, **kw):
    """subprocess.run with a timeout (None: none) that ends the process's
    whole session (POSIX). Returns (returncode or None at the timeout,
    output). Tests, compilers and guard runs all start here, so
    stop_all() finds each one in LIVE."""
    if WIN:
        try:
            r = subprocess.run(cmd, capture_output=capture, text=capture, timeout=timeout,
                               errors="replace" if capture else None, **kw)
        except subprocess.TimeoutExpired:
            return None, ""
        return r.returncode, (r.stdout + r.stderr) if capture else ""
    pipe = subprocess.PIPE if capture else None
    # The start and the entry in LIVE as one step under LIVE_LOCK:
    # stop_all() runs before it (and this thread parks) or after it (and
    # stops this process with the others). A worker thread cannot run the
    # handler; on the main thread (--run-one, one thread) the signals are
    # blocked across the step, and unblocked in the child, which would
    # otherwise inherit the mask and never see its SIGTERM.
    main = threading.current_thread() is threading.main_thread()
    if main:
        old = signal.pthread_sigmask(signal.SIG_BLOCK, SIGS)
        kw["preexec_fn"] = lambda: signal.pthread_sigmask(signal.SIG_UNBLOCK, SIGS)
    try:
        with LIVE_LOCK:
            if STOPPING:
                p = None
            else:
                p = subprocess.Popen(cmd, stdout=pipe, stderr=pipe, text=capture,
                                     errors="replace" if capture else None, start_new_session=True, **kw)
                p.ysp_grace = grace
                p.ysp_groups = groups
                LIVE.add(p)
    finally:
        if main:
            signal.pthread_sigmask(signal.SIG_SETMASK, old)
    if p is None:
        park()
    try:
        try:
            out, err = p.communicate(timeout=timeout)
        except subprocess.TimeoutExpired:
            if STOPPING:
                park()
            stop_sessions([p])
            try:
                p.communicate(timeout=10)
            except (subprocess.TimeoutExpired, ValueError):
                pass
            if STOPPING:
                park()
            return None, ""
        except BaseException:
            stop_sessions([p])
            raise
        # The first process ended; a child it left (one that closed its
        # output, or any with no capture) is a leak of this run, and
        # would outlive a later stop_all().
        if not STOPPING and running([p]):
            stop_sessions([p])
    finally:
        with LIVE_LOCK:
            LIVE.discard(p)
    if STOPPING:   # ended by stop_all(): not a result
        park()
    return p.returncode, ((out or "") + (err or "")) if capture else ""


def stop_all(sig=None, frame=None):
    """This script stopped (Ctrl-C, SIGTERM, SIGHUP): its tests and
    compilers are in sessions of their own, which the signal does not
    reach, so they are stopped as at a timeout, all at once; no worker
    starts another."""
    with LIVE_LOCK:
        if STOPPING:
            return
        STOPPING.append(sig)
        # every entry, also one whose first process ended: its session
        # can still hold children (stop_sessions() copes with the dead)
        live = list(LIVE)
    try:
        # os.write, not print, and no flush of sys.stdout: the signal can
        # come inside a write on this thread (a second write raises
        # RuntimeError, reentrant BufferedWriter) or while a worker blocks
        # in one (a flush would wait for it). say() flushes each line.
        try:
            os.write(2, ("mutate.py: signal %s: stopping %d running process(es)\n" % (sig, len(live))).encode())
        except OSError:
            pass
        stop_sessions(live)
        for d in CLEANUP:
            shutil.rmtree(d, ignore_errors=True)
    finally:
        # not sys.exit(): the pool would wait for the mutants still queued
        os._exit(128 + (sig or signal.SIGINT))


def run(exe, test, mutant, cwd):
    wait_quiet()
    env = run_env(test, mutant)
    t = test.get("timeout", 600)
    if GUARD:
        # The guard can wait many minutes for the machine before it starts
        # the test, so the timeout is applied inside it, by this script.
        fwd = lambda p: p.replace("\\", "/")   # a path bash runs as it is
        cmd = GUARD + [fwd(sys.executable), fwd(os.path.abspath(__file__)), "--run-one", str(t), fwd(exe)]
        # The test's environment goes to the test only: a test's PATH (the
        # window test's names SDL3.dll's directory and System32) would hide
        # the guard's own tools.
        genv = dict(os.environ)
        genv["YSP_MUT_RUN_ENV"] = json.dumps(env)
        # No timeout here, and a longer grace: the --run-one inside has its
        # own GRACE_S for the test, and its SIGKILLs must come before ours.
        rc, out = run_bounded(cmd, None, True, grace=GRACE_S + 5, groups=True, env=genv, cwd=cwd)
        if TIMEOUT_MARK in out:
            return None, set(), ""
        return rc, fail_keys(out, test.get("ignore", [])), out
    rc, out = run_bounded([exe], t, True, env=env, cwd=cwd)
    if rc is None:
        return None, set(), ""
    return rc, fail_keys(out, test.get("ignore", [])), out


def run_one(seconds, exe):
    """--run-one: runs exe with a timeout, under the guard."""
    env = json.loads(os.environ.get("YSP_MUT_RUN_ENV", "null")) or None
    rc, _ = run_bounded([exe], float(seconds), False, env=env)
    if rc is None:
        print(TIMEOUT_MARK, flush=True)
        return 124
    return rc


# --- mutants -----------------------------------------------------------------

def edits(m):
    yield m["find"], m["replace"], m.get("count", 1), m.get("file")
    for e in m.get("also", []):
        yield e["find"], e["replace"], e.get("count", 1), e.get("file")


def apply(m, default_file, read):
    """Returns {file: mutated text}, or an error string when an anchor does
    not match the expected number of times."""
    out = {}
    for find, repl, count, f in edits(m):
        f = f or default_file
        text = out.get(f) if f in out else read(f)
        n = text.count(find)
        if n != count:
            return "anchor in %s found %d times, want %d" % (f, n, count)
        out[f] = text.replace(find, repl)
    return out


def load(path):
    with open(path, "rb") as fh:
        d = tomllib.load(fh)
    d["path"] = path
    for m in d.get("mutant", []):
        if m.get("test") not in d.get("test", {}):
            raise SystemExit("%s: mutant %s names unknown test %r" % (path, m.get("id"), m.get("test")))
    return d


def repo_file(f):
    """A mutated file's path in the repository: a header under include/
    ("ysp/pack.h"), or a pack tool source under pack/ ("import.c")."""
    p = os.path.join(REPO, "include", f)
    if os.path.exists(p):
        return p
    p = os.path.join(REPO, "player", f)
    return p if os.path.exists(p) else os.path.join(REPO, "pack", f)


def snapshot(work):
    """Copies the headers, the pack tool's C sources and tests/adapt once,
    so a file someone edits during the run cannot mix two versions into
    one result."""
    hdr = os.path.join(work, "hdr")
    tdir = os.path.join(work, "test")
    os.makedirs(hdr, exist_ok=True)
    os.makedirs(tdir, exist_ok=True)
    os.makedirs(os.path.join(hdr, "ysp"), exist_ok=True)
    for f in os.listdir(os.path.join(REPO, "include", "ysp")):
        if f.endswith(".h"):
            shutil.copy2(os.path.join(REPO, "include", "ysp", f), os.path.join(hdr, "ysp"))
    # pack/*.c beside the headers' folder: a test that includes "import.c"
    # finds the copy, mutated or not, before any -I of the repository
    for f in os.listdir(os.path.join(REPO, "pack")):
        if f.endswith(".c"):
            shutil.copy2(os.path.join(REPO, "pack", f), hdr)
    for f in os.listdir(os.path.join(REPO, "pack", "ysp")):
        if f.endswith(".h"):
            shutil.copy2(os.path.join(REPO, "pack", "ysp", f), os.path.join(hdr, "ysp"))
    # the player's sources beside the headers, as the pack tool's: a test
    # that includes "lower.c" finds the (mutated) copy
    if os.path.isdir(os.path.join(REPO, "player")):
        for f in os.listdir(os.path.join(REPO, "player")):
            if f.endswith((".c", ".h")):
                shutil.copy2(os.path.join(REPO, "player", f), hdr)
    for d in (os.path.join(REPO, "tests", "adapt"), os.path.join(REPO, "tests", "player")):
        if not os.path.isdir(d):
            continue
        for f in os.listdir(d):
            if f.endswith((".h", ".c")):
                shutil.copy2(os.path.join(d, f), tdir)
    return hdr, tdir


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("lists", nargs="*", help="mutant files (default: every *.toml in tests/mutate)")
    ap.add_argument("--only", nargs="+", default=[], help="mutant ids to run")
    ap.add_argument("--check", action="store_true", help="check the anchors against the tree; build nothing")
    ap.add_argument("--jobs", "-j", type=int, default=1, help="mutants built and run at once (default 1)")
    ap.add_argument("--work", help="work directory (default: a new temporary directory)")
    ap.add_argument("--keep", action="store_true", help="keep the work directory")
    ap.add_argument("--guard", help="a command that each test run goes through, one run at a time, e.g. "
                    "'bash C:/tmp/psy-guard.sh time mutate-window' (see README.md, Shared machine)")
    a = ap.parse_args()
    if a.guard:
        GUARD[:] = shlex.split(a.guard)
        # By the PATH, as a shell finds it: CreateProcess looks in System32
        # first, where bash.exe is WSL's.
        GUARD[0] = shutil.which(GUARD[0]) or GUARD[0]

    paths = a.lists or sorted(os.path.join(HERE, f) for f in os.listdir(HERE) if f.endswith(".toml"))
    paths = [p if os.path.exists(p) else os.path.join(HERE, p) for p in paths]
    lists = [load(p) for p in paths]

    if a.check:
        bad = 0
        for L in lists:
            for m in L.get("mutant", []):
                if a.only and m["id"] not in a.only:
                    continue
                r = apply(m, L["header"], lambda f: open(repo_file(f), encoding="utf-8").read())
                if isinstance(r, str):
                    bad += 1
                    say("%s %s: %s" % (os.path.basename(L["path"]), m["id"], r))
        say("anchors: %d not matching" % bad)
        return 1 if bad else 0

    # one step for the signals: a stop_all() between the two would leave
    # the directory
    old = signal.pthread_sigmask(signal.SIG_BLOCK, SIGS) if SIGS else None
    try:
        work = a.work or tempfile.mkdtemp(prefix="ysp-mutate-")
        if not a.keep and not a.work:
            CLEANUP.append(work)
    finally:
        if SIGS:
            signal.pthread_sigmask(signal.SIG_SETMASK, old)
    os.makedirs(work, exist_ok=True)
    hdr, tdir = snapshot(work)
    texts = {}

    def read(f):
        if f not in texts:
            # Text mode: anchors use "\n" whether git checked out CRLF or LF.
            with open(os.path.join(hdr, f), encoding="utf-8") as fh:
                texts[f] = fh.read()
        return texts[f]

    # One header directory per job; a mutant writes its files there and
    # puts the snapshot back afterwards.
    jobs = max(1, a.jobs)
    slots = []
    for j in range(jobs):
        d = os.path.join(work, "j%d" % j)
        if os.path.exists(d):
            shutil.rmtree(d)
        shutil.copytree(hdr, d)
        slots.append(d)
    free = list(slots)
    free_lock = threading.Lock()

    baselines = {}
    base_lock = threading.Lock()

    def baseline(L, tname, m):
        test = L["test"][tname]
        key = (L["path"], tname, tuple(sorted(m.get("env", {}).items())))
        with base_lock:
            if key in baselines:
                return baselines[key]
            wait_idle()
            bkey = (L["path"], tname)
            if bkey not in baselines:
                d = os.path.join(work, "base-" + tname)
                os.makedirs(d, exist_ok=True)
                exe, err = build(test, hdr, tdir, d, "t")
                baselines[bkey] = (exe, err)
            exe, err = baselines[bkey]
            if not exe:
                res = (None, None, None, err)
            else:
                t0 = time.time()
                rc, keys, _ = run(exe, test, m, os.path.dirname(exe))
                res = (rc, keys, time.time() - t0, None)
                note = "" if rc == 0 else " (%d failing checks kept as the baseline)" % len(keys)
                env = " ".join("%s=%s" % kv for kv in m.get("env", {}).items())
                say("  baseline %s %s: exit %s, %.0f s%s" % (tname, env, rc, res[2], note))
            baselines[key] = res
            return res

    def one(L, m):
        test = L["test"][m["test"]]
        r = apply(m, L["header"], read)
        if isinstance(r, str):
            return "no-match", r
        brc, bkeys, _, berr = baseline(L, m["test"], m)
        if berr is not None:
            return "skipped", "baseline does not build: " + berr
        wait_idle()
        with free_lock:
            d = free.pop()
        try:
            for f, t in r.items():
                with open(os.path.join(d, f), "w", encoding="utf-8", newline="\n") as fh:
                    fh.write(t)
            exe, err = build(test, d, tdir, d, "t")
            if not exe:
                return "build-failed", err
            rc, keys, out = run(exe, test, m, d)
            if rc is None:
                return "timeout", "after %s s" % test.get("timeout", 600)
            new = sorted(keys - bkeys)
            if new:
                return "killed", "%d new failing checks; first: %s" % (len(new), new[0])
            if rc != brc:
                return "killed", "exit %d (baseline %d)" % (rc, brc)
            return "survived", ""
        finally:
            for f in r:
                shutil.copy2(os.path.join(hdr, f), os.path.join(d, f))
            with free_lock:
                free.append(d)

    total_bad = 0
    t_all = time.time()
    for L in lists:
        name = os.path.basename(L["path"])
        ms = [m for m in L.get("mutant", []) if not a.only or m["id"] in a.only]
        if not ms:
            continue
        say("== %s (%s): %d mutants" % (name, L["header"], len(ms)))
        t0 = time.time()
        results = {}

        def task(m):
            # A mutant of code that one OS alone compiles survives elsewhere
            # by construction; running it there says nothing.
            plat = m.get("platform")
            if plat and not sys.platform.startswith(plat):
                st, detail = "skipped", "runs on %s only" % plat
                results[m["id"]] = (st, detail)
                say("  %-10s %-12s %s: %s" % (m["id"], st, m["name"], detail))
                return True
            st, detail = one(L, m)
            if STOPPING:   # a build or a check stop_all() cut short
                park()
            results[m["id"]] = (st, detail)
            exp = m.get("expect", "killed")
            ok = (st == "killed" or st == "timeout") if exp == "killed" else st == "survived"
            flag = "" if ok else "  <-- expected %s" % exp
            say("  %-10s %-12s %s%s%s" % (m["id"], st, m["name"], (": " + detail) if detail else "", flag))
            return ok

        with ThreadPoolExecutor(max_workers=jobs) as ex:
            oks = list(ex.map(task, ms))
        total_bad += oks.count(False)
        counts = {}
        for st, _ in results.values():
            counts[st] = counts.get(st, 0) + 1
        say("  %s: %s; %d of %d as expected; %.0f s" % (
            name, ", ".join("%s %d" % kv for kv in sorted(counts.items())), oks.count(True), len(oks), time.time() - t0))
    say("total %.0f s" % (time.time() - t_all))
    if not a.keep and not a.work:
        shutil.rmtree(work, ignore_errors=True)
    return 1 if total_bad else 0


if __name__ == "__main__":
    for s_ in SIGS:
        signal.signal(s_, stop_all)
    if len(sys.argv) == 4 and sys.argv[1] == "--run-one":
        sys.exit(run_one(sys.argv[2], sys.argv[3]))
    sys.exit(main())
