"""Build and check the Python bindings in CI, many packages in one job.

    python tools/ci_python.py wheels [PKG ...]  # cibuildwheel each package (else $PACKAGES)
    python tools/ci_python.py stubs             # gen_stubs.py --check and stubtest, each stub
    python tools/ci_python.py check [CI_YML]    # every binding is in a job (needs PyYAML)

One job per OS runs many packages because GitHub's hosted macOS runners
were short of capacity: one job per package queued about 24 macOS jobs a
push, and some were cancelled unstarted (2026-12-15). A package's failure
does not stop the others: each runs, each failure gets an ::error::
annotation and a row in the step summary, and the exit status is 1 at the
end if any failed.

`check` compares the package lists of ci.yml's `python` job with the
folders of bindings/python/, so a new binding cannot be left out of CI.
"""
import argparse
import glob
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PY = os.path.join(ROOT, "bindings", "python")

# The version the per-package jobs ran (pypa/cibuildwheel@v4.1.0, which
# installs this release into a venv). Pinned: a new cibuildwheel can change
# the build, and the bump should be a change of its own.
CIBUILDWHEEL = "cibuildwheel==4.1.0"

MINIAUDIO_URL = "https://raw.githubusercontent.com/mackron/miniaudio/0.11.25/miniaudio.h"

# Bindings that have jobs or steps of their own, not a place in the
# python job's package lists.
OWN_JOB = {
    "ysp_vis": "the vis, vis-macos and vis-linux jobs (natives, MATLAB)",
    "share_test": "the python job's shared-tables step (matrix.share)",
}
OWN_JOB_IDS = {"ysp_vis": ("vis", "vis-macos", "vis-linux")}

# Packages a runner OS cannot build, with the reason.
EXCLUDED = {
    "macos-latest": {"ysp_parallel": "ysp/parallel.h #errors on macOS"},
}
RUNNERS = ("ubuntu-latest", "windows-latest", "macos-latest")


def out(line=""):
    print(line, flush=True)


def summary(title, rows):
    """rows: (name, ok, seconds, note). Print it, write the step summary,
    annotate each failure; return the exit status."""
    failed = [r for r in rows if not r[1]]
    out("")
    out("%s: %d of %d passed" % (title, len(rows) - len(failed), len(rows)))
    for name, ok, secs, note in rows:
        out("  %-14s %-4s %6.1f s  %s" % (name, "ok" if ok else "FAIL", secs, note))
    for name, _, _, note in failed:
        out("::error title=%s %s::%s" % (title, name, note or "failed"))
    path = os.environ.get("GITHUB_STEP_SUMMARY")
    if path:
        with open(path, "a", encoding="utf-8", newline="\n") as f:
            f.write("### %s: %d of %d passed\n\n" % (title, len(rows) - len(failed), len(rows)))
            f.write("| Package | Result | Minutes | Note |\n|---|---|---|---|\n")
            for name, ok, secs, note in rows:
                f.write("| %s | %s | %.1f | %s |\n" % (name, "pass" if ok else "**FAIL**", secs / 60, note))
            f.write("\n")
    return 1 if failed else 0


GROUP = re.compile(rb"^((?:\x1b\[[0-9;]*m)*)::(group|endgroup)::")


def run_grouped(cmd, cwd, tail):
    """Run cmd with stderr on stdout. Its own ::group:: lines become plain
    lines: groups do not nest, and one group per package keeps the log
    readable. The last lines go to `tail` for the failure report."""
    sys.stdout.flush()
    p = subprocess.Popen(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    w = sys.stdout.buffer
    for line in p.stdout:
        m = GROUP.match(line)
        if m:
            line = m.group(1) + (b"> " if m.group(2) == b"group" else b"") + line[m.end():]
            if not line.strip():
                continue
        w.write(line)
        tail.append(line)
        del tail[:-40]
    w.flush()
    return p.wait()


def stage(pkg):
    """Copy what the package's isolated build needs into its include/:
    cibuildwheel builds from the package folder alone (on Linux, from a
    copy in a container). Every header, so no #include can be missed."""
    d = os.path.join(PY, pkg, "include")
    if pkg == "ysp_dpx":
        # ysp-dpx compiles in the fake libdpx of tests/adapt (ysp.dpx.Sim)
        for sub in ("ysp", "adapt", "share"):
            os.makedirs(os.path.join(d, sub), exist_ok=True)
        for h in ("dpx.h", "rt.h", "input.h"):
            shutil.copy2(os.path.join(ROOT, "include", "ysp", h), os.path.join(d, "ysp"))
        shutil.copy2(os.path.join(ROOT, "tests", "adapt", "dpx_fake.h"), os.path.join(d, "adapt"))
    else:
        os.makedirs(os.path.join(d, "ysp"), exist_ok=True)
        os.makedirs(os.path.join(d, "share"), exist_ok=True)
        for h in glob.glob(os.path.join(ROOT, "include", "ysp", "*.h")):
            shutil.copy2(h, os.path.join(d, "ysp"))
    for h in glob.glob(os.path.join(ROOT, "bindings", "share", "*.h")):
        shutil.copy2(h, os.path.join(d, "share"))
    if pkg == "ysp_audio":
        # setup.py checks its SHA-256 value
        subprocess.run(["curl", "-sSfL", "-o", os.path.join(d, "miniaudio.h"), MINIAUDIO_URL], check=True)
    if pkg == "ysp_eye":
        # the tests' fake libeyelink_core (Tracker(fake=True))
        shutil.copy2(os.path.join(ROOT, "tests", "adapt", "eye_fake_eyelink.h"), d)


def install_cibuildwheel():
    """A venv of its own, as the pypa/cibuildwheel action makes, so the
    build tools do not mix with the job's Python."""
    venv = os.path.join(os.environ.get("RUNNER_TEMP") or tempfile.mkdtemp(), "cibw")
    out("::group::Install %s" % CIBUILDWHEEL)
    subprocess.run([sys.executable, "-m", "venv", "--clear", venv], check=True)
    bindir = os.path.join(venv, "Scripts" if os.name == "nt" else "bin")
    exe = os.path.join(bindir, "python.exe" if os.name == "nt" else "python")
    subprocess.run([exe, "-m", "pip", "install", "-q", CIBUILDWHEEL], check=True)
    out("::endgroup::")
    return os.path.join(bindir, "cibuildwheel.exe" if os.name == "nt" else "cibuildwheel")


def clean_builds():
    """An earlier package's before-test installs ysp_rt, ysp_input or
    ysp_box from source and leaves build/ in that folder, compiled for the
    runner's own macOS. setuptools then reuses those objects instead of
    compiling, and delocate refuses the wheel (a macOS 26.0 minimum against
    MACOSX_DEPLOYMENT_TARGET 14.0, run 49631445332). Nothing tracked lives
    in these folders."""
    for d in glob.glob(os.path.join(PY, "*", "build")) + glob.glob(os.path.join(PY, "*", "*.egg-info")):
        shutil.rmtree(d, ignore_errors=True)


def cmd_wheels(a):
    pkgs = a.packages or os.environ.get("PACKAGES", "").split()
    if not pkgs:
        out("::error::no packages: give them as arguments or in PACKAGES")
        return 2
    for p in pkgs:
        if not os.path.isfile(os.path.join(PY, p, "pyproject.toml")):
            out("::error::%s: no bindings/python/%s/pyproject.toml" % (p, p))
            return 2
    cibw = a.cibuildwheel or install_cibuildwheel()
    rows = []
    for i, p in enumerate(pkgs, 1):
        out("::group::%s (%d of %d)" % (p, i, len(pkgs)))
        t0, tail, note = time.monotonic(), [], ""
        clean_builds()
        try:
            stage(p)
        except (OSError, subprocess.CalledProcessError) as e:
            rc, note = 1, "staging failed: %s" % e
        else:
            try:
                rc = run_grouped([cibw, "bindings/python/" + p, "--output-dir", a.output_dir], ROOT, tail)
            except OSError as e:
                rc, note = 1, "cibuildwheel did not start: %s" % e
        if note:
            tail.append(("%s\n" % note).encode())
        secs = time.monotonic() - t0
        out("::endgroup::")
        if rc:
            note = note or "cibuildwheel exited with %d" % rc
            # outside the group, so the cause shows without a click
            out("%s FAILED (%s); its last lines:" % (p, note))
            sys.stdout.buffer.write(b"".join(tail))
            sys.stdout.flush()
        rows.append((p, rc == 0, secs, note))
    return summary("Python wheels", rows)


def stub_modules():
    """{package: [ysp.<m>, ...]} for every committed stub. Found, not
    listed, so a new stub is checked without editing ci.yml."""
    mods = {}
    for f in sorted(glob.glob(os.path.join(PY, "*", "ysp-stubs", "*.pyi"))):
        pkg = os.path.basename(os.path.dirname(os.path.dirname(f)))
        mods.setdefault(pkg, []).append("ysp." + os.path.splitext(os.path.basename(f))[0])
    return mods


def cmd_stubs(a):
    mods = stub_modules()
    if a.packages:
        mods = {p: mods[p] for p in a.packages}
    # stubtest runs from outside the checkout: it imports from the working
    # folder first, and the installed module is the one to check
    away = tempfile.mkdtemp()
    rows = []
    for i, (p, ms) in enumerate(sorted(mods.items()), 1):
        out("::group::%s: %s (%d of %d)" % (p, " ".join(ms), i, len(mods)))
        t0, tail, notes = time.monotonic(), [], []
        if run_grouped([sys.executable, os.path.join(ROOT, "tools", "gen_stubs.py"), "--check"] + ms, ROOT, tail):
            notes.append("gen_stubs.py --check failed (a stale stub, or the module did not import)")
        if run_grouped([sys.executable, "-m", "mypy.stubtest"] + ms, away, tail):
            notes.append("stubtest failed")
        secs = time.monotonic() - t0
        out("::endgroup::")
        if notes:
            out("%s FAILED (%s); its last lines:" % (p, "; ".join(notes)))
            sys.stdout.buffer.write(b"".join(tail))
            sys.stdout.flush()
        rows.append((p, not notes, secs, "; ".join(notes)))
    shutil.rmtree(away, ignore_errors=True)
    return summary("Python stubs", rows)


def cmd_check(a):
    import yaml  # only here: the other commands run without PyYAML

    with open(a.ci_yml, encoding="utf-8") as f:
        jobs = yaml.safe_load(f)["jobs"]
    errors = []
    bindings = sorted(os.path.basename(os.path.dirname(f))
                      for f in glob.glob(os.path.join(PY, "*", "pyproject.toml")))
    entries = jobs.get("python", {}).get("strategy", {}).get("matrix", {}).get("include", [])
    if not entries:
        errors.append("ci.yml has no python job with a matrix include list")
    listed = {r: [] for r in RUNNERS}
    shares = {r: 0 for r in RUNNERS}
    for e in entries:
        r = e.get("os")
        if r not in listed:
            errors.append("python job entry %r: os %r is not one of %s" % (e.get("name"), r, ", ".join(RUNNERS)))
            continue
        listed[r] += str(e.get("packages", "")).split()
        shares[r] += bool(e.get("share"))
    for r in RUNNERS:
        want = set(bindings) - set(OWN_JOB) - set(EXCLUDED.get(r, {}))
        have = listed[r]
        for p in sorted(want - set(have)):
            errors.append("%s: %s is in bindings/python/ and in no python job entry" % (r, p))
        for p in sorted(set(have) - want):
            why = (EXCLUDED.get(r, {}).get(p) or OWN_JOB.get(p)
                   or "no bindings/python/%s/pyproject.toml" % p)
            errors.append("%s: %s is listed, but %s" % (r, p, why))
        for p in sorted({p for p in have if have.count(p) > 1}):
            errors.append("%s: %s is listed %d times" % (r, p, have.count(p)))
        if shares[r] != 1:
            errors.append("%s: %d python job entries run the shared-tables step; want 1" % (r, shares[r]))
    for p, ids in OWN_JOB_IDS.items():
        for j in ids:
            if j not in jobs:
                errors.append("%s: its job %s is not in ci.yml" % (p, j))
    # stubs are found from the committed files, so a template without its
    # stub would go unchecked
    for t in sorted(glob.glob(os.path.join(PY, "*", "*.pyi.in"))):
        d, leaf = os.path.split(t)
        stub = os.path.join(d, "ysp-stubs", leaf[:-3])
        if not os.path.isfile(stub):
            errors.append("%s has no %s: run tools/gen_stubs.py" % (os.path.relpath(t, ROOT),
                                                                     os.path.relpath(stub, ROOT)))
    for e in errors:
        out("::error title=Python coverage::%s" % e)
    n = {r: len(listed[r]) for r in RUNNERS}
    out("Python coverage: %d bindings; listed per runner %s; own jobs: %s; %d stubs; %s" % (
        len(bindings), n, ", ".join(sorted(OWN_JOB)), sum(len(m) for m in stub_modules().values()),
        "%d errors" % len(errors) if errors else "ok"))
    return 1 if errors else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    w = sub.add_parser("wheels", help="cibuildwheel each package")
    w.add_argument("packages", nargs="*", help="bindings/python/<package>; default $PACKAGES")
    w.add_argument("--output-dir", default="wheelhouse")
    w.add_argument("--cibuildwheel", help="a cibuildwheel to run instead of installing %s" % CIBUILDWHEEL)
    s = sub.add_parser("stubs", help="gen_stubs.py --check and stubtest for each committed stub")
    s.add_argument("packages", nargs="*", help="default: every package with ysp-stubs/*.pyi")
    c = sub.add_parser("check", help="every binding is in a python job entry")
    c.add_argument("ci_yml", nargs="?", default=os.path.join(ROOT, ".github", "workflows", "ci.yml"))
    a = ap.parse_args()
    return {"wheels": cmd_wheels, "stubs": cmd_stubs, "check": cmd_check}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
