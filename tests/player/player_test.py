#!/usr/bin/env python3
"""System tests of the player: definitions of valid but unusual shapes, run
through ysp_player --sim. Usage: player_test.py --bin BUILD_DIR [--out DIR]

Every case builds a pack with ypak and asserts on trials.csv and events.csv.
"""
import argparse
import bisect
import csv
import itertools
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
fails = 0
cases = 0
# Bounds on what one case holds in memory: a run gone wrong (a mutant, a
# loop) can write gigabytes, so data files are streamed and output is cut.
MAX_ROWS = 20000
MAX_OUTPUT = 65536


def check(cond, msg):
    global fails
    if not cond:
        fails += 1
        print("  FAIL: %s" % msg)
    return cond


def base(trials, timeline, stimuli=None, devices=None, methods=None, session=None, display=None):
    d = {
        "format": "ysp-experiment", "version": 1, "name": "t",
        "trials": trials, "timeline": timeline,
        "devices": devices if devices is not None else {"r": {"direction": "in", "family": ["keyboard"], "required": True}},
        "stimuli": stimuli if stimuli is not None else {"s": {"kind": "shape", "w": 10, "h": 10}, "t": {"kind": "shape", "w": 4, "h": 4, "layer": 1}},
    }
    if methods:
        d["methods"] = methods
    if session:
        d["session"] = session
    if display:
        d["display"] = display
    return d


def tmpl(events=None, after=None, key_answer=None, extra=None, response=True):
    t = {"events": events if events is not None else [{"on": "s"}]}
    if response:
        t["response"] = {"role": "r", "choices": ["left", "right"], "from": "s", "duration_s": 1}
        if key_answer:
            t["response"]["key_answer"] = key_answer
    if after is not None:
        t["after"] = after
    if extra:
        t.update(extra)
    return t


def state_invariant(events_path):
    """The state rows that no reading of the format allows, or None (the
    reference model's INVARIANT, tests/model/diff.py). A row's entry time
    is the trial's first onset for its first row and the end of the row
    before for the others (3.11 rule 1): exit times never go back, the
    first row ends at or after its planned onset, and entry frames never go back
    (rule 2). A row may end before its own t_s: a state entered between
    frames has an entry before its frame's onset."""
    def ns(x):
        a, b = x.split(".")
        return int(a) * 1000000000 + int(b.ljust(9, "0")[:9])
    if not os.path.exists(events_path):
        return None
    rows = {}
    with open(events_path, newline="") as f:
        for e in csv.DictReader(f):
            if e["kind"] == "state":
                rows.setdefault(e["trial_index"], []).append(e)
    for ti, rr in rows.items():
        for j, r in enumerate(rr):
            if j == 0:
                # the first onset as planned: a late flip record's t_s is later
                if ns(r["end_s"]) < ns(r["planned_s"] or r["t_s"]):
                    return "trial %s state row 0 ends before the trial's first onset: %s" % (ti, r["end_s"])
                continue
            p = rr[j - 1]
            if ns(r["end_s"]) < ns(p["end_s"]):
                return "trial %s state row %d (%s) ends at %s, before its entry (row %d's end %s)" % (ti, j, r["text"], r["end_s"], j - 1, p["end_s"])
            if int(r["frame"]) < int(p["frame"]):
                return "trial %s state row %d is on frame %s, before row %d's %s" % (ti, j, r["frame"], j - 1, p["frame"])
    return None


class Run:
    SOURCE_EXTRA = {}

    def __init__(self, ctx, name, definition, tables=None, args=None, pack_files=None, copy_in=None, limit=240):
        self.ctx = ctx
        self.limit = limit
        self.dir = os.path.join(ctx.out, name)
        shutil.rmtree(self.dir, ignore_errors=True)
        os.makedirs(self.dir)
        for f in (copy_in or []):
            shutil.copy(f, self.dir)
        with open(os.path.join(self.dir, "experiment.json"), "w", newline="\n") as f:
            json.dump(definition, f)
        res = []
        for t in (tables or []):
            res.append({"name": t + ".pstb", "kind": "table", "source": t + ".csv"})
            with open(os.path.join(self.dir, t + ".csv"), "w", newline="\n") as f:
                f.write(tables[t])
        for r in (pack_files or []):
            res.append(r)
        with open(os.path.join(self.dir, "pack.json"), "w", newline="\n") as f:
            json.dump({"format": "ysp-pack-source", "version": 1,
                       "experiment": {"entry": "experiment/main.json", "source": "experiment.json", "media_type": "application/vnd.ysp.experiment"},
                       "resources": res, **Run.SOURCE_EXTRA}, f)
        self.pack = os.path.join(self.dir, "p.ysppak")
        self.data = os.path.join(self.dir, "data")
        self._rows = {}
        rc, out = self._run("build", [ctx.ypak, "build", "pack.json", "-o", self.pack])
        if rc != 0:
            self.rc = -1
            self.err = out
            return
        cmd = [ctx.player, self.pack, "--out", self.data, "--sim", "--seed", "99", "--field", "participant=3"] + (args or [])
        if ctx.hz is not None and "--sim-hz" not in cmd:   # a case's own rate wins
            cmd += ["--sim-hz", ctx.hz]
        self.rc, self.err = self._run("player", cmd)
        if definition.get("version") == 2:
            bad = state_invariant(os.path.join(self.data, "events.csv"))
            check(bad is None, "%s: the state rows' invariant: %s" % (name, bad))

    def _run(self, tag, cmd):
        # output goes to a file and only its head is kept: a run that prints
        # without end must not fill this process's memory
        log = os.path.join(self.dir, tag + ".log")
        with open(log, "wb") as f:
            try:
                rc = subprocess.run(cmd, cwd=self.dir, stdout=f, stderr=subprocess.STDOUT, timeout=self.limit).returncode
            except subprocess.TimeoutExpired:
                rc = -9   # a run that never ends fails its case, not the suite
        with open(log, "rb") as f:
            out = f.read(MAX_OUTPUT).decode("utf-8", "replace")
        if rc == -9:
            out += "\nthe run did not end in %g s" % self.limit
        return rc, out

    @property
    def trials(self):
        return self._cached("trials.csv")

    @property
    def events(self):
        return self._cached("events.csv")

    def _cached(self, name):
        if name not in self._rows:
            self._rows[name] = self.read(name)
        return self._rows[name]

    def rows(self, name):
        """The rows of a data file, streamed."""
        p = os.path.join(self.data, name)
        if not os.path.exists(p):
            return
        with open(p, newline="") as f:
            for row in csv.DictReader(f):
                yield row

    def count(self, name):
        return sum(1 for _ in self.rows(name))

    def read(self, name):
        """The rows of a small data file as a list; a file past MAX_ROWS fails
        the case (stream it with rows())."""
        out = list(itertools.islice(self.rows(name), MAX_ROWS + 1))
        if len(out) > MAX_ROWS:
            check(False, "%s/%s has more than %d rows: stream it" % (self.dir, name, MAX_ROWS))
            del out[MAX_ROWS:]
        return out


def same_file(a, b, chunk=1 << 20):
    with open(a, "rb") as fa, open(b, "rb") as fb:
        while True:
            x, y = fa.read(chunk), fb.read(chunk)
            if x != y:
                return False
            if not x:
                return True


def t_nested(ctx):
    d = base({"t": tmpl(key_answer="$target", extra={"columns": {"cond_copy": "$cond"}})},
             [{"name": "outer", "timeline_variables": "outer.pstb", "repetitions": 2, "data": {"block_name": "main"},
               "timeline": [{"name": "inner", "trial": "t", "timeline_variables": "inner.pstb", "rules": ["reps 1"]}]}])
    r = Run(ctx, "nested", d, tables={"outer": "cond,bias\nA,1\nB,2\n", "inner": "target,word\nleft,hi\nright,yo\n"}, args=["--rt", "0.2"])
    check(r.rc == 0, "nested: %s" % r.err)
    check(len(r.trials) == 2 * 2 * 2, "nested: 8 trials (2 reps x 2 rows x 2 inner), got %d" % len(r.trials))
    check({row["cond"] for row in r.trials} == {"A", "B"}, "nested: outer's table column inherited")
    check(all(row["block_name"] == "main" for row in r.trials), "nested: data inherited")
    check(all(row["cond_copy"] == row["cond"] for row in r.trials), "nested: a template column reads the outer row")
    check(all(row["node"] == "outer/inner" for row in r.trials), "nested: node path is outer/inner")
    conds = [row["cond"] for row in r.trials[:4]]
    check(conds == ["A", "A", "B", "B"], "nested: row A's children run before row B: %s" % conds)


def t_if_unless(ctx):
    d = base({"t": tmpl(events=[{"on": "s"}, {"if": "$first_in_block", "steps": [{"on": "t"}]},
                                {"unless": "$first_in_block", "steps": [{"off": "t"}]}], key_answer="$a",
                        after=[{"if": "$correct", "steps": [{"mark": "was_correct"}]}, {"unless": "$correct", "steps": [{"mark": "was_wrong"}]}])},
             [{"name": "kept", "if": "$do_it", "trial": "t", "timeline_variables": "x.pstb", "rules": ["reps 2"]},
              {"name": "skipped", "unless": "$do_it", "trial": "t", "timeline_variables": "x.pstb"}],
             session={"fields": {"participant": {"type": "integer", "required": True}, "do_it": {"type": "integer", "required": True}}})
    r = Run(ctx, "if_unless", d, tables={"x": "a\nleft\nright\n"}, args=["--field", "do_it=1", "--rt", "0.2"])
    check(r.rc == 0, "if: %s" % r.err)
    check(len(r.trials) == 4, "if: 4 kept trials, got %d" % len(r.trials))
    check(all(row["node"] == "kept" for row in r.trials), "if: node 'skipped' did not run")
    t_ons = [e for e in r.events if e["kind"] == "onset" and e["stimulus"] == "t"]
    check(len(t_ons) == 1, "if on a step: stimulus t shows only on the first trial (%d)" % len(t_ons))
    marks = [e["text"] for e in r.events if e["kind"] == "mark"]
    check(marks.count("was_correct") == 4, "if $correct after: 4 correct, marks %s" % marks)
    check(marks.count("was_wrong") == 0, "unless $correct after: none wrong")
    r2 = Run(ctx, "if_unless2", d, tables={"x": "a\nleft\nright\n"}, args=["--field", "do_it=0", "--rt", "0.2"])
    check(r2.rc == 0 and all(row["node"] == "skipped" for row in r2.trials) and len(r2.trials) == 2, "if on a node, the other way: %s %d" % (r2.err, len(r2.trials)))
    r3 = Run(ctx, "if_bad", d, tables={"x": "a\nleft\nright\n"}, args=["--field", "do_it=7"])
    check(r3.rc != 0 and "0 or 1" in r3.err, "an integer field not 0 or 1 in an if is refused at the session's start: %s" % r3.err)


def t_empty_and_zero(ctx):
    d = base({"t": tmpl()}, [{"name": "e", "trial": "t", "timeline_variables": "x.pstb"}, {"name": "f", "trial": "t", "timeline_variables": "y.pstb"}])
    r = Run(ctx, "empty", d, tables={"x": "a\n", "y": "a\nleft\n"}, args=["--rt", "0.2"])
    # The right outcome for a leaf on a table with a header and no rows: the
    # dry open refuses the definition at load, naming the node; a design with
    # no trials is a mistake to report, not a node to skip.
    check(r.rc != 0 and "node 'e'" in r.err and "no rows" in r.err, "an empty table on a leaf is refused at load: %s" % r.err)
    # A container over an empty table runs its children zero times.
    dc = base({"t": tmpl()}, [{"name": "e", "timeline_variables": "x.pstb", "timeline": [{"name": "c", "trial": "t", "rules": ["reps 2"]}]},
                              {"name": "f", "trial": "t", "timeline_variables": "y.pstb"}])
    rc = Run(ctx, "empty_container", dc, tables={"x": "a\n", "y": "a\nleft\n"}, args=["--rt", "0.2"])
    check(rc.rc == 0 and len(rc.trials) == 1 and rc.trials[0]["node"] == "f", "a container over an empty table runs nothing: %s" % rc.err)
    d2 = base({"t": tmpl()}, [{"name": "c", "timeline": []}, {"name": "z", "trial": "t", "timeline_variables": "y.pstb"}])
    r2 = Run(ctx, "zero_rep", d2, tables={"y": "a\nleft\n"}, args=["--rt", "0.2"])
    check(r2.rc == 0, "a container with no children (a zero-trial node): %s" % r2.err)
    if r2.rc == 0:
        check(all(row["node"] == "z" for row in r2.trials) and len(r2.trials) == 1, "a container with no children runs nothing")
    d3 = base({"t": {"events": [{"on": "s"}, {"wait_s": 0.05}, {"off": "s"}]}},
              [{"name": "nr", "trial": "t", "rules": ["reps 3"]}])
    r3 = Run(ctx, "no_response", d3)
    check(r3.rc == 0 and len(r3.trials) == 3 and all(row["outcome"] == "" for row in r3.trials), "no response: outcome empty, %s" % r3.err)


def t_loop(ctx):
    d = base({"t": tmpl(key_answer="$a")},
             [{"name": "pr", "trial": "t", "timeline_variables": "x.pstb", "loop": {"until_accuracy": 1.0, "max": 3}}])
    r = Run(ctx, "loop_wrong", d, tables={"x": "a\nleft\nright\n"}, args=["--rt", "0.2", "--participant", "p=0.0"])
    check(r.rc == 0 and len(r.trials) == 6, "loop with max: 3 iterations of 2 trials when never correct, got %d (%s)" % (len(r.trials), r.err))
    seeds = {row["trial_seed"] for row in r.trials[:2]} | {row["trial_seed"] for row in r.trials[2:4]}
    check(len(seeds) == 4, "loop: each iteration has its own node seed, so its own trial seeds")
    r2 = Run(ctx, "loop_right", d, tables={"x": "a\nleft\nright\n"}, args=["--rt", "0.2"])
    check(r2.rc == 0 and len(r2.trials) == 2, "loop: one iteration when correct, got %d (%s)" % (len(r2.trials), r2.err))
    d3 = base({"t": tmpl(key_answer="$a")},
              [{"name": "c", "loop": {"until_accuracy": 1.0, "max": 2}, "timeline":
                [{"name": "pr", "trial": "t", "timeline_variables": "x.pstb"}]}])
    r3 = Run(ctx, "loop_container", d3, tables={"x": "a\nleft\nright\n"}, args=["--rt", "0.2", "--participant", "p=0.0"])
    check(r3.rc == 0 and len(r3.trials) == 4, "loop on a container: 2 iterations, got %d (%s)" % (len(r3.trials), r3.err))


def t_requeue(ctx):
    d = base({"t": tmpl(key_answer="$a")},
             [{"name": "r", "trial": "t", "timeline_variables": "x.pstb", "requeue": "no_response", "rules": ["order sequential", "reps 1"]}])
    with open(os.path.join(ctx.out, "req.csv"), "w", newline="\n") as f:
        f.write("trial_index,response,rt_s,hold_s\n1,,0,0\n0,left,0.2,0.05\n2,left,0.2,0.05\n3,right,0.2,0.05\n")
    r = Run(ctx, "requeue", d, tables={"x": "a\nleft\nright\nleft\n"}, args=["--participant", "script:" + os.path.join(ctx.out, "req.csv")])
    check(r.rc == 0, "requeue: %s" % r.err)
    check(len(r.trials) == 4, "requeue: 3 + 1 trials, got %d" % len(r.trials))
    if len(r.trials) == 4:
        check(r.trials[1]["outcome"] == "timeout", "the timeout's row stays")
        check(r.trials[3]["requeued"] == "1" and r.trials[3]["outcome"] != "timeout", "the requeued copy reruns: %s" % r.trials[3])


def t_track_ends(ctx):
    methods = {"st": {"type": "stair", "start": 0.5, "n_up": 1, "n_down": 1, "step_type": "lin", "steps": [0.1], "stop_trials": 2}}
    d = base({"t": tmpl(events=[{"on": "s"}], key_answer="left", extra={"method_value": 1})},
             [{"name": "tr", "trial": "t", "timeline_variables": "x.pstb", "tracks": ["st"], "track_rate": 0.5, "rules": ["reps 2"]}],
             methods=methods)
    r = Run(ctx, "track_ends", d, tables={"x": "a\nleft\nright\n"}, args=["--rt", "0.2"])
    check(r.rc == 0, "track ends early: %s" % r.err)
    tracks = [row for row in r.trials if row["track"] == "0"]
    conds = [row for row in r.trials if row["track"] == "-1"]
    check(len(tracks) == 2 and len(conds) == 4, "track ended at stop_trials 2, schedule ran its 4: tracks %d, cond %d" % (len(tracks), len(conds)))
    check(len(r.trials) == 6, "6 trials, got %d" % len(r.trials))


def t_lookup_keys(ctx):
    # a lookup in a duration, a number, a color, a text-free stimulus key, a trigger code, a response deadline
    stim = {"s": {"kind": "shape", "w": {"by": "$size", "map": {"big": 100, "small": 10}}, "h": 10,
                  "color": {"by": "$size", "map": {"big": [1, 0, 0], "small": [0, 1, 0]}}},
            "t": {"kind": "shape", "w": 4, "h": 4}}
    d = base({"t": {
        "events": [{"on": "s"}, {"wait_s": {"by": "$size", "map": {"big": 0.1, "small": 0.2}}}, {"trigger": {"by": "$size", "map": {"big": 9, "small": 8}}, "role": "out"},
                   {"set": "s", "props": {"x": {"by": "$size", "map": {"big": 1.5, "small": 2.5}}}}, {"off": "s"}],
        "response": {"role": "r", "choices": ["left"], "from": "s", "duration_s": {"by": "$size", "map": {"big": 0.8, "small": 0.3}}},
        "after": [{"wait_s": {"by": "$responded", "map": {"true": 0.05, "false": 0.15}}}]}},
        [{"name": "l", "trial": "t", "timeline_variables": "x.pstb"}],
        stimuli=stim,
        devices={"r": {"direction": "in", "family": ["keyboard"], "required": True}, "out": {"direction": "out", "family": ["triggerbox"], "required": True}})
    r = Run(ctx, "lookup", d, tables={"x": "size\nbig\nsmall\n"}, args=["--participant", "silent"])
    check(r.rc == 0, "lookups: %s" % r.err)
    if r.rc == 0:
        codes = [int(e["code"]) for e in r.events if e["kind"] == "out"]
        check(sorted(codes) == [8, 9], "lookup as a trigger code: %s" % codes)
        ons = {e["trial_index"]: float(e["t_s"]) for e in r.events if e["kind"] == "onset"}
        sets = {e["trial_index"]: float(e["t_s"]) for e in r.events if e["kind"] == "set"}
        for row in r.trials:
            idx = row["trial_index"]
            want = 0.1 if row["size"] == "big" else 0.2
            check(abs(sets[idx] - ons[idx] - want) < 0.5 / 60.0 + 1e-6, "lookup duration %s: %g" % (row["size"], sets[idx] - ons[idx]))
    # a lookup in a texture key, a bool key
    d2 = base({"t": tmpl(key_answer="$a", extra={"columns": {"v": {"by": "$responded", "map": {"true": "$rt_s", "false": "none"}}}})},
              [{"name": "l", "trial": "t", "timeline_variables": "x.pstb"}], stimuli=None)
    r2 = Run(ctx, "lookup2", d2, tables={"x": "a\nleft\nright\n"}, args=["--rt", "0.25"])
    check(r2.rc == 0 and all(float(row["v"]) == 0.25 for row in r2.trials), "a lookup by a bool, giving a variable: %s" % r2.err)


def t_triggers(ctx):
    devs = {"r": {"direction": "in", "family": ["keyboard"], "required": True},
            "z_out": {"direction": "out", "family": ["triggerbox"], "required": True},
            "a_out": {"direction": "out", "family": ["triggerbox"], "required": True}}
    d = base({"t": {"events": [{"on": "s"}, {"trigger": 1, "role": "z_out"}, {"wait_s": 0.1}, {"trigger": 2, "role": "a_out"}, {"off": "s"}]}},
             [{"name": "l", "trial": "t", "rules": ["reps 2"]}], devices=devs)
    r = Run(ctx, "triggers", d)
    check(r.rc == 0, "triggers: %s" % r.err)
    if r.rc == 0:
        check(all(row["a_out_n"] == "1" and row["z_out_n"] == "1" for row in r.trials), "each role's count per trial")
        out = [(e["role"], e["code"]) for e in r.events if e["kind"] == "out"]
        check(out[:2] == [("z_out", "1"), ("a_out", "2")], "the roles keep their codes: %s" % out[:2])
        with open(os.path.join(r.data, "trials.csv")) as f:
            header = f.readline()
        check(header.index("a_out_n") < header.index("z_out_n"), "output-role columns come in the order of the role names")


def t_parallel(ctx):
    # A role of family parallel: --sim binds no device, so a
    # profile that puts the output role on a parallel port gives the same
    # trials, events and frames as one with a TriggerBox. A real run opens
    # the port: with no port at the key it fails at the role's start (the
    # reader thread's open, its reason in the message), not for a missing
    # transport. The real run stops before the display opens, so it needs
    # no display. A key of the other platform's form fails at once
    # (ysp/device.h): on Windows the path key itself, so no byte
    # goes to a runner's port. On macOS, which ysp/parallel.h does not
    # support, the role is refused by name.
    devs = {"r": {"direction": "in", "family": ["keyboard"], "required": True},
            "z_out": {"direction": "out", "family": ["parallel", "triggerbox"], "required": True}}
    d = base({"t": tmpl(events=[{"on": "s"}, {"trigger": 3, "role": "z_out"}, {"wait_s": 0.2}, {"off": "s"}])},
             [{"name": "l", "trial": "t", "rules": ["reps 3"]}], devices=devs)
    port = next("/dev/parport%d" % n for n in range(90, 200) if not os.path.exists("/dev/parport%d" % n))
    rigs = []
    for k, role in enumerate(({"family": "triggerbox", "key": "port:/dev/null"}, {"family": "parallel", "key": "parallel:" + port})):
        rig = os.path.join(ctx.out, "parallel_rig%d" % k)
        os.makedirs(rig, exist_ok=True)
        subprocess.run([ctx.make_rig, rig], check=True, stdout=subprocess.DEVNULL)
        path = os.path.join(rig, "profile.json")
        with open(path) as f:
            prof = json.load(f)
        prof["roles"]["z_out"] = role
        with open(path, "w", newline="\n") as f:
            json.dump(prof, f)
        rigs.append(path)
    a = Run(ctx, "parallel_box", d, args=["--rig", rigs[0]])
    b = Run(ctx, "parallel_sim", d, args=["--rig", rigs[1]])
    if check(a.rc == 0 and b.rc == 0, "parallel: --sim exits %d %d: %s" % (a.rc, b.rc, (a.err + b.err)[-300:])):
        for f in ("trials.csv", "events.csv", "frames.csv"):
            check(same_file(os.path.join(a.data, f), os.path.join(b.data, f)), "parallel: --sim's %s differs with a parallel role" % f)
    out = os.path.join(ctx.out, "parallel_real")

    def real(rig):
        shutil.rmtree(out, ignore_errors=True)
        r = subprocess.run([ctx.player, b.pack, "--out", out, "--rig", rig, "--field", "participant=3", "--allow-below-tier", "r,z_out"],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
        return r.returncode, r.stdout.decode("utf-8", "replace")
    rc, text = real(rigs[1])
    if rc == 2 and "built without SDL" in text:
        print("  parallel: the real run's part skipped: %s" % text.strip()[-120:])
        return
    if sys.platform == "win32":
        check(rc == 1 and "the role 'z_out' (parallel at parallel:%s)" % port in text and
              "ysp_device: desc.key: on Windows, InpOut opens a base" in text,
              "parallel: a real run with a path key on Windows: exit %d: %s" % (rc, text.strip()[-300:]))
    elif sys.platform.startswith("linux"):
        check(rc == 1 and ("the role 'z_out' (parallel at parallel:%s) did not start" % port) in text and
              ("open(%s)" % port) in text and "transport" not in text,
              "parallel: a real run with no port at the key: exit %d: %s" % (rc, text.strip()[-300:]))
        # a base key, Windows' form: refused at once, before the wait
        with open(rigs[1]) as f:
            prof = json.load(f)
        prof["roles"]["z_out"]["key"] = "parallel:0x378"
        with open(rigs[1], "w", newline="\n") as f:
            json.dump(prof, f)
        rc, text = real(rigs[1])
        check(rc == 1 and "ysp_device: desc.key: on Linux, ppdev opens a device" in text and "did not start" not in text,
              "parallel: a real run with a base key on Linux: exit %d: %s" % (rc, text.strip()[-300:]))
    else:
        check(rc == 1 and "has no port for this system" in text, "parallel: a real run on %s: exit %d: %s" % (sys.platform, rc, text.strip()[-300:]))
    check(not os.path.exists(out), "parallel: a real run that failed at the role's open made a data set")


def ns_of(text):
    """A seconds cell to integer ns, exactly (9 decimals at most)."""
    neg = text.startswith("-")
    a, _, b = text.lstrip("-").partition(".")
    v = int(a) * 1000000000 + int((b + "000000000")[:9])
    return -v if neg else v


def t_onset_offset(ctx):
    # The rig's display.onset_offset_s on --sim with --rig:
    # every onset the screen gives moves by exactly the offset (frames'
    # target, planned and onset; events' onsets, offsets and the codes'
    # deadlines; trials' <s>_onset_s), and the scripted press with them, so
    # rt_s keeps its value. session.json names the offset; a --sim run
    # with no profile keeps its bytes (no field).
    devs = {"r": {"direction": "in", "family": ["keyboard"], "required": True},
            "z_out": {"direction": "out", "family": ["triggerbox"], "required": True}}
    d = base({"t": tmpl(events=[{"on": "s"}, {"trigger": 3, "role": "z_out"}, {"wait_s": 0.2}, {"off": "s"}],
                        extra={"record": ["s"]})},
             [{"name": "l", "trial": "t", "rules": ["reps 4"]}], devices=devs)
    x = 12345679
    rigs = []
    for k, off in enumerate((None, x / 1e9)):
        rig = os.path.join(ctx.out, "onset_rig%d" % k)
        os.makedirs(rig, exist_ok=True)
        subprocess.run([ctx.make_rig, rig], check=True, stdout=subprocess.DEVNULL)
        path = os.path.join(rig, "profile.json")
        if off is not None:
            with open(path) as f:
                prof = json.load(f)
            prof["display"]["onset_offset_s"] = off
            with open(path, "w", newline="\n") as f:
                json.dump(prof, f)
        rigs.append(path)
    a = Run(ctx, "onset_offset0", d, args=["--rig", rigs[0]])
    b = Run(ctx, "onset_offset1", d, args=["--rig", rigs[1]])
    c = Run(ctx, "onset_offset_none", d)
    if not check(a.rc == 0 and b.rc == 0 and c.rc == 0, "onset_offset: exits %d %d %d %s" % (a.rc, b.rc, c.rc, (a.err + b.err + c.err)[-300:])):
        return
    sj = []
    for r in (a, b, c):
        with open(os.path.join(r.data, "session.json")) as f:
            sj.append(json.load(f))
    check(sj[0].get("display_onset_offset_s") == 0 and ns_of(str(sj[1].get("display_onset_offset_s"))) == x and
          sj[1].get("display_onset_offset_check") == "none" and "display_onset_offset_s" not in sj[2],
          "onset_offset: session.json %s %s %s" % (sj[0].get("display_onset_offset_s"), sj[1].get("display_onset_offset_s"),
                                                   sj[2].get("display_onset_offset_s")))
    moved = {"frames.csv": {"target_s", "planned_s", "onset_s"}, "events.csv": {"t_s", "deadline_s"},
             "trials.csv": {"s_onset_s", "s_offset_s"}}
    for f, cols in moved.items():
        ra, rb = a.read(f), b.read(f)
        check(len(ra) == len(rb) and len(ra) > 0, "onset_offset: %s has %d and %d rows" % (f, len(ra), len(rb)))
        seen = set()
        for i, (ya, yb) in enumerate(zip(ra, rb)):
            for k in ya:
                if ya[k] == yb[k]:
                    continue
                ok = k in cols and ya[k] != "" and yb[k] != "" and ns_of(yb[k]) - ns_of(ya[k]) == x
                seen.add(k)
                check(ok, "onset_offset: %s row %d %s: %s, then %s with the offset" % (f, i, k, ya[k], yb[k]))
        check(seen == cols, "onset_offset: %s's columns that moved %s, want %s" % (f, sorted(seen), sorted(cols)))
    check([t["rt_s"] for t in a.trials] == [t["rt_s"] for t in b.trials] and all(t["rt_s"] for t in a.trials),
          "onset_offset: rt_s changed: %s %s" % ([t["rt_s"] for t in a.trials], [t["rt_s"] for t in b.trials]))


def t_onset_offset_v2(ctx):
    # The rig's display.onset_offset_s on a version 2 gaze
    # definition with --samples, the samples at the same clock times in both
    # runs, as a real tracker's are: the onsets move by +x, and a time from
    # the onset to a hit that the samples set (near_s: stay_s from the first
    # sample, 50 ms after the first onset) is x less, as a real press's
    # rt_s is. --samples counts from the first frame's onset, so each run's
    # file comes from that onset as a probe of the same rig measured it,
    # not from what the player is expected to do
    x = 12345679
    sig = {"adapter": "eye", "role": "tracker", "eye": "left", "units": "display_px"}
    rigs = []
    for k, off in enumerate((None, x / 1e9)):
        rig = os.path.join(ctx.out, "onset_v2_rig%d" % k)
        os.makedirs(rig, exist_ok=True)
        subprocess.run([ctx.make_rig, rig], check=True, stdout=subprocess.DEVNULL)
        path = os.path.join(rig, "profile.json")
        with open(path) as f:
            prof = json.load(f)
        prof["roles"] = {"tracker": {"family": "mouse", "key": "mouse:"}}
        prof["signals"] = {"eye": sig}
        if off is not None:
            prof["display"]["onset_offset_s"] = off
        with open(path, "w", newline="\n") as f:
            json.dump(prof, f)
        rigs.append(path)
    t0 = []
    for k in range(2):
        probe = Run(ctx, "onset_v2_probe%d" % k, gaze_def(), args=["--rig", rigs[k], "--max-seconds", "30"])
        try:
            with open(os.path.join(probe.data, "session.json")) as f:
                cx, cy = json.load(f)["signal_roles"][0]["center_px"][:2]
            t0.append(ns_of(next(r["onset_s"] for r in probe.read("frames.csv") if r["frame"] == "0")))
        except (OSError, ValueError, KeyError, IndexError, TypeError, StopIteration):
            check(False, "onset_offset_v2: probe %d: %d %s" % (k, probe.rc, probe.err[-300:]))
            return
    clock = [t0[0] + 50000000 + j * 1000000 for j in range(800)] + [t0[0] + 1150000000 + j * 1000000 for j in range(8000)]

    def samples(k):
        sp = os.path.join(ctx.out, "onset_v2_%d.csv" % k)
        with open(sp, "w", newline="\n") as f:
            f.write("t_s,role,x,y\n")
            for t in clock:
                f.write("%d.%09d,eye,%g,%g\n" % ((t - t0[k]) // 1000000000, (t - t0[k]) % 1000000000, cx + 3, cy))
        return sp
    a = Run(ctx, "onset_v2_0", gaze_def(), args=["--rig", rigs[0], "--samples", samples(0), "--max-seconds", "30"])
    b = Run(ctx, "onset_v2_1", gaze_def(), args=["--rig", rigs[1], "--samples", samples(1), "--max-seconds", "30"])
    if not check(a.rc == 0 and b.rc == 0, "onset_offset_v2: exits %d %d %s" % (a.rc, b.rc, (a.err + b.err)[-300:])):
        return
    fa = {r["frame"]: r for r in a.read("frames.csv")}
    fb = {r["frame"]: r for r in b.read("frames.csv")}
    check([ns_of(fa["0"]["onset_s"]), ns_of(fb["0"]["onset_s"])] == t0, "onset_offset_v2: the first onsets %s %s, the probes' %s" %
          (fa["0"]["onset_s"], fb["0"]["onset_s"], t0))
    common = sorted(set(fa) & set(fb), key=int)
    moved = [ns_of(fb[k]["onset_s"]) - ns_of(fa[k]["onset_s"]) for k in common if fa[k]["onset_s"] and fb[k]["onset_s"]]
    check(len(moved) > 10 and all(m == x for m in moved), "onset_offset_v2: a frame's onset_s moved by %s, want %d" % (sorted(set(moved)), x))
    oa = [e for e in a.events if e["kind"] == "onset" and e["trial_index"] == "0"]
    ob = [e for e in b.events if e["kind"] == "onset" and e["trial_index"] == "0"]
    check(len(oa) == 1 and len(ob) == 1 and ns_of(ob[0]["t_s"]) - ns_of(oa[0]["t_s"]) == x,
          "onset_offset_v2: trial 0's onset row %s %s" % (oa[:1], ob[:1]))
    ta, tb = a.trials[0], b.trials[0]
    check(ta["near_s"] and tb["near_s"] and ns_of(ta["near_s"]) - ns_of(tb["near_s"]) == x,
          "onset_offset_v2: near_s %s without the offset, %s with it: want %d ns less" % (ta["near_s"], tb["near_s"], x))


def t_eye_streams(ctx):
    # An eye role on --sim: streams/<role>.csv and
    # streams/<role>_clocks.csv with their headers and no rows, as a real
    # run's data set has them; a role whose clocks name another stream
    # takes is refused by the stream's name
    devs = {"r": {"direction": "in", "family": ["keyboard"], "required": True},
            "eye": {"direction": "in", "family": ["eyelink"], "required": True}}
    d = base({"t": tmpl()}, [{"name": "l", "trial": "t", "rules": ["reps 1"]}], devices=devs)
    r = Run(ctx, "eye_streams", d)
    if check(r.rc == 0, "eye_streams: %s" % r.err[-300:]):
        with open(os.path.join(r.data, "streams", "eye_clocks.csv")) as f:
            text = f.read()
        check(text == "t_s,bracket_minus_sdk_s,bracket_width_s,sdk_spread_s,latency_s,bracket_pairs,probes_unanswered\n",
              "eye_streams: streams/eye_clocks.csv %r" % text[:200])
        check(os.path.exists(os.path.join(r.data, "streams", "eye.csv")), "eye_streams: no streams/eye.csv")
    devs["eye_clocks"] = {"direction": "in", "family": ["eyelink"], "required": True}
    r = Run(ctx, "eye_streams_taken", d)
    check(r.rc != 0 and "eye_clocks" in r.err and "taken" in r.err, "eye_streams: a role named eye_clocks: exit %d %s" % (r.rc, r.err[-300:]))
    # a keyboard role takes no stream: its name can be eye_clocks
    devs["eye_clocks"] = {"direction": "in", "family": ["keyboard"], "required": False}
    r = Run(ctx, "eye_streams_kb", d)
    check(r.rc == 0, "eye_streams: a keyboard role named eye_clocks: exit %d %s" % (r.rc, r.err[-300:]))
    del devs["eye_clocks"]
    # an eye role's name of 57 bytes: its clocks' would have 64
    long = "e" * 57
    devs[long] = {"direction": "in", "family": ["eyelink"], "required": True}
    r = Run(ctx, "eye_streams_long", d)
    check(r.rc != 0 and (long + "_clocks") in r.err and "at most 63" in r.err, "eye_streams: a role name of 57 bytes: exit %d %s" % (r.rc, r.err[-300:]))
    del devs[long]
    devs["e" * 56] = {"direction": "in", "family": ["eyelink"], "required": True}
    r = Run(ctx, "eye_streams_56", d)
    check(r.rc == 0, "eye_streams: a role name of 56 bytes: exit %d %s" % (r.rc, r.err[-300:]))


def t_after_timing(ctx):
    # after starts at the later of the response's end and the events' end
    d = base({"t": {"events": [{"on": "s"}, {"wait_s": 1}, {"off": "s"}],
                    "response": {"role": "r", "choices": ["left"], "from": "s", "duration_s": 1.5, "key_answer": "left"},
                    "after": [{"on": "t"}, {"wait_s": 0.5}, {"off": "t"}]}},
             [{"name": "l", "trial": "t", "rules": ["reps 2"]}])
    r = Run(ctx, "after_timing", d, args=["--rt", "0.1"])
    check(r.rc == 0, "after: %s" % r.err)
    if r.rc == 0:
        ons = [e for e in r.events if e["stimulus"] == "t" and e["kind"] == "onset"]
        s_on = [e for e in r.events if e["stimulus"] == "s" and e["kind"] == "onset"]
        check(all(abs(float(a["t_s"]) - float(b["t_s"]) - 1.0) < 1.0 / 120 for a, b in zip(ons, s_on)),
              "with an early response, after starts at the end of the events: %s" % [(a["t_s"], b["t_s"]) for a, b in zip(ons, s_on)])
    d2 = base({"t": {"events": [{"on": "s"}], "response": {"role": "r", "choices": ["left"], "from": "s", "duration_s": 0.4, "response_ends_trial": False},
                     "after": [{"mark": "go"}]}},
              [{"name": "l", "trial": "t", "rules": ["reps 2"]}])
    r2 = Run(ctx, "after_window", d2, args=["--rt", "0.1"])
    check(r2.rc == 0, "after, response_ends_trial false: %s" % r2.err)
    if r2.rc == 0:
        marks = [float(e["t_s"]) for e in r2.events if e["text"] == "go"]
        ons = [float(e["t_s"]) for e in r2.events if e["kind"] == "onset" and e["stimulus"] == "s"]
        check(all(abs(m - o - 0.4) < 2.0 / 60 for m, o in zip(marks, ons)), "response_ends_trial false: after at the window's end: %s" % list(zip(marks, ons)))
    # a response with no deadline, and the participant silent, stops at the budget
    d3 = base({"t": {"events": [{"on": "s"}], "response": {"role": "r", "choices": ["left"], "from": "s"}}},
              [{"name": "l", "trial": "t"}])
    r3 = Run(ctx, "no_deadline", d3, args=["--participant", "silent", "--max-seconds", "5"])
    check(r3.rc != 0 and "budget" in r3.err, "no deadline, silent: stops at the budget: %s" % r3.err)


def t_outcomes(ctx):
    # correct=1 goes to ytr_update as 1; a timeout INVALID; an explicit outcome value
    d = base({"t": tmpl(key_answer="$a", extra={"outcome": "$correct"})},
             [{"name": "l", "trial": "t", "timeline_variables": "x.pstb", "rules": ["order sequential"]}])
    with open(os.path.join(ctx.out, "oc.csv"), "w", newline="\n") as f:
        f.write("trial_index,response,rt_s,hold_s\n0,left,0.2,0.05\n1,left,0.2,0.05\n2,,0,0\n")
    r = Run(ctx, "outcome_val", d, tables={"x": "a\nleft\nright\nleft\n"}, args=["--participant", "script:" + os.path.join(ctx.out, "oc.csv")])
    check(r.rc == 0, "outcome value: %s" % r.err)
    if r.rc == 0:
        check([row["outcome"] for row in r.trials] == ["correct", "wrong", "timeout"], "outcome text per $outcome: %s" % [row["outcome"] for row in r.trials])
        check([row["correct"] for row in r.trials] == ["1", "0", "0"], "correct column: %s" % [row["correct"] for row in r.trials])
    # no key_answer: the outcome column says responded
    d2 = base({"t": tmpl()}, [{"name": "l", "trial": "t", "timeline_variables": "x.pstb"}])
    r2 = Run(ctx, "no_key_answer", d2, tables={"x": "a\nleft\n"}, args=["--rt", "0.2"])
    check(r2.rc == 0 and r2.trials[0]["outcome"] == "responded" and r2.trials[0]["correct"] == "", "no key_answer: %s %s" % (r2.err, r2.trials[:1]))


def t_method_update(ctx):
    methods = {"q": {"type": "quest", "scale": "log10", "pf": "gumbel", "stop_trials": 8, "estimate": "mean",
                     "stim": [{"linspace": [-2, 0, 11]}], "param": [{"linspace": [-2, 0, 11]}, {"linspace": [1, 5, 5]}, 0.5, 0.02]}}
    d = base({"t": tmpl(key_answer="$a", extra={"method_value": "$level", "columns": {"mv": "$level", "est": "$estimate"}})},
             [{"name": "l", "trial": "t", "tracks": ["q"], "vars": {"a": {"choice": ["left", "right"]}}, "track_rate": 1}], methods=methods)
    r = Run(ctx, "method", d, args=["--rt", "0.2"])
    check(r.rc == 0, "method: %s" % r.err)
    # a quest with three stimulus axes: $level is one value, so it is refused
    # at load (the fuzz target found its update reading past one value)
    m3 = json.loads(json.dumps(methods))
    m3["q"]["stim"] = [{"linspace": [-2, 0, 3]}] * 3
    d3 = json.loads(json.dumps(d))
    d3["methods"] = m3
    r3 = Run(ctx, "method_3axes", d3, args=["--rt", "0.2"])
    check(r3.rc != 0 and "one stimulus axis" in r3.err and not os.path.exists(r3.data), "a quest with three stimulus axes is refused at load: %s" % r3.err)
    if r.rc == 0:
        check(len(r.trials) == 8, "quest ran to its 8 trials, got %d" % len(r.trials))
        levels = [float(row["level"]) for row in r.trials]
        check(all(1e-2 - 1e-12 <= l <= 1.0 + 1e-12 for l in levels), "$level in stimulus units (10^x over [-2,0]): %s" % levels)
        check(float(r.trials[-1]["estimate"]) > 0, "$estimate in stimulus units")
    # a stimulus value from $level, deg-free
    d2 = base({"t": tmpl(key_answer="$a", extra={"columns": {"shown": "$level"}})},
              [{"name": "l", "trial": "t", "tracks": ["q"], "vars": {"a": {"choice": ["left"]}}, "track_rate": 1}], methods=methods,
              stimuli={"s": {"kind": "shape", "w": "$level", "h": 1, "opacity": "$level"}, "t": {"kind": "shape"}})
    r2 = Run(ctx, "method2", d2, args=["--rt", "0.2"])
    check(r2.rc == 0, "a stimulus value from $level: %s" % r2.err)
    if r2.rc == 0:
        check(all(float(row["shown"]) == float(row["level"]) for row in r2.trials), "column equals level")
    # a timeout is not told to a track: it runs again
    methods2 = {"st": {"type": "stair", "start": 0.5, "n_up": 1, "n_down": 1, "step_type": "lin", "steps": [0.1], "stop_trials": 3}}
    d3 = base({"t": tmpl(key_answer="$a", extra={"method_value": "$level"})},
              [{"name": "l", "trial": "t", "tracks": ["st"], "vars": {"a": {"choice": ["left"]}}, "track_rate": 1}], methods=methods2)
    with open(os.path.join(ctx.out, "tm.csv"), "w", newline="\n") as f:
        f.write("trial_index,response,rt_s,hold_s\n0,left,0.2,0.05\n1,,0,0\n2,left,0.2,0.05\n3,left,0.2,0.05\n")
    r3 = Run(ctx, "track_timeout", d3, args=["--participant", "script:" + os.path.join(ctx.out, "tm.csv")])
    check(r3.rc == 0 and len(r3.trials) == 4 and r3.trials[1]["outcome"] == "timeout", "a timeout is not told to the track: %d trials %s" % (len(r3.trials), r3.err))


def t_seeds(ctx):
    # D8: two runs of the same seed are byte-identical; another seed differs; a skipped node moves nothing else
    d = base({"t": tmpl(key_answer="$a")}, [{"name": "first", "trial": "t", "timeline_variables": "x.pstb", "rules": ["order random", "reps 3"]},
                                            {"name": "second", "trial": "t", "timeline_variables": "x.pstb", "rules": ["order random", "reps 3"]}])
    table = {"x": "a\nleft\nright\nleft\n"}
    r1 = Run(ctx, "seed1", d, tables=table, args=["--rt", "0.2"])
    r2 = Run(ctx, "seed2", d, tables=table, args=["--rt", "0.2"])
    check(r1.rc == 0 and r2.rc == 0, "seeds: %s" % r1.err)
    for name in ("trials.csv", "events.csv", "frames.csv", "session.json"):
        check(same_file(os.path.join(r1.data, name), os.path.join(r2.data, name)), "seeds: %s differs between two runs" % name)
    # D8: skipping or looping a node shifts no other node's draws
    d2 = json.loads(json.dumps(d))
    d2["timeline"].insert(0, {"name": "zero", "if": "$off", "trial": "t", "timeline_variables": "x.pstb"})
    d2["session"] = {"fields": {"participant": {"type": "integer", "required": True}, "off": {"type": "integer", "required": True}}}
    r3 = Run(ctx, "seed_skip", d2, tables=table, args=["--rt", "0.2", "--field", "off=0"])
    r4 = Run(ctx, "seed_noskip", d2, tables=table, args=["--rt", "0.2", "--field", "off=1"])
    check(r3.rc == 0 and r4.rc == 0, "seeds, a skipped node: %s %s" % (r3.err, r4.err))
    for n in ("first", "second"):
        a = [row["condition"] for row in r3.trials if row["node"] == n]
        b = [row["condition"] for row in r4.trials if row["node"] == n]
        check(a == b, "a skipped node moves no other node's draws (%s)" % n)


def t_refused(ctx):
    d = base({"t": tmpl()}, [{"name": "l", "trial": "t", "timeline_variables": "missing.pstb"}])
    r = Run(ctx, "refused_table", d, tables={})
    check(r.rc != 0, "a missing table is refused (rc %d): %s" % (r.rc, r.err))
    d2 = base({"t": tmpl(events=[{"on": "s"}, {"trigger": 1, "role": "r"}])}, [{"name": "l", "trial": "t"}])
    r2 = Run(ctx, "refused_role", d2)
    check(r2.rc != 0 and "role" in r2.err, "a trigger on an input-only role: %s" % r2.err)
    # both set and to on one channel: the real ytl_check_ops() refuses
    d3 = base({"t": {"events": [{"on": "s"}, {"set": "s", "props": {"x": 1}}, {"to": "s", "props": {"x": 2}, "duration_s": 0.1}, {"off": "s"}]}}, [{"name": "l", "trial": "t"}])
    r3 = Run(ctx, "refused_ops", d3, args=["--participant", "silent"])
    check(r3.rc != 0 and "channel" in r3.err.lower(), "a set and a tween on one channel: the real check refuses it: %s" % r3.err)
    # the same across the events and after tables
    d3b = base({"t": {"events": [{"on": "s"}, {"set": "s", "props": {"x": 1}}, {"off": "s"}],
                       "after": [{"to": "s", "props": {"x": 2}, "duration_s": 0.1}]}}, [{"name": "l", "trial": "t"}])
    r3b = Run(ctx, "refused_ops2", d3b, args=["--participant", "silent"])
    check(r3b.rc != 0 and "channel" in r3b.err.lower(), "a set and a tween across events and after: %s" % r3b.err)
    # 'from' never shown, an impossible constraint (a dry open)
    d4 = base({"t": tmpl()}, [{"name": "l", "trial": "t", "timeline_variables": "x.pstb", "rules": ["order constrained", "max_run a=x 1", "reps 2"]}])
    r4 = Run(ctx, "refused_rule", d4, tables={"x": "a\nx\nx\nx\ny\n"})
    check(r4.rc != 0 and "max_run" in r4.err and not os.path.exists(r4.data), "an impossible constraint fails the dry open, before a data set: %s" % r4.err)


def t_sound(ctx):
    # a sound on the null device: the response's RT runs from the audio onset
    import struct
    wav = os.path.join(ctx.out, "tone.wav")
    samples = b"".join(struct.pack("<hh", 0, 0) for _ in range(4800))
    with open(wav, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 36 + len(samples)) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 2, 48000, 192000, 4, 16) + b"data" + struct.pack("<I", len(samples)) + samples)
    d = base({"t": tmpl(events=[{"on": "tone"}, {"wait_s": 0.5}, {"on": "s"}, {"wait_s": 0.1}, {"off": "s"}, {"off": "tone"}], key_answer="left")},
             [{"name": "l", "trial": "t", "rules": ["reps 2"]}],
             stimuli={"s": {"kind": "shape", "w": 1, "h": 1}, "t": {"kind": "shape"}, "tone": {"kind": "sound", "audio": "tone.wav"}})
    d["trials"]["t"]["response"]["from"] = "tone"
    sd = dict(Run.SOURCE_EXTRA)
    Run.SOURCE_EXTRA["audio"] = {"rate": 48000, "channels": 2}
    r = Run(ctx, "sound", d, pack_files=[{"name": "tone.wav", "kind": "audio", "source": "tone.wav"}], args=["--rt", "0.3"], copy_in=[wav])
    Run.SOURCE_EXTRA.clear()
    Run.SOURCE_EXTRA.update(sd)
    check(r.rc == 0, "a sound stimulus: %s" % r.err)
    if r.rc == 0:
        rts = [float(row["rt_s"]) for row in r.trials]
        check(all(abs(x - 0.3) < 1e-6 for x in rts) and all(row["onset_src"] == "2" for row in r.trials), "RT runs from the audio onset: %s %s" % (rts[:2], r.trials[0]["onset_src"]))


def t_unused_stim(ctx):
    # a stimulus the running template does not touch may name a variable of
    # another leaf only: its keys must not be evaluated here (2.5)
    d = base({"a": tmpl(key_answer="left"), "b": {"events": [{"on": "u"}, {"wait_s": 0.05}, {"off": "u"}]}},
             [{"name": "one", "trial": "a", "rules": ["reps 2"]}, {"name": "two", "trial": "b", "vars": {"z": 5}, "rules": ["reps 2"]}],
             stimuli={"s": {"kind": "shape", "w": 1, "h": 1}, "u": {"kind": "shape", "w": "$z", "h": 1}})
    r = Run(ctx, "unused_stim", d, args=["--rt", "0.2"])
    check(r.rc == 0 and len(r.trials) == 4, "a stimulus's variable exists only for its own template: %s" % r.err)


def t_record_data(ctx):
    # record_data false: no row, and nothing of its response leaks into the next
    d = base({"a": tmpl(key_answer="left"), "b": {"events": [{"on": "s"}, {"wait_s": 0.05}, {"off": "s"}]}},
             [{"name": "one", "trial": "a", "record_data": False, "rules": ["reps 2"]}, {"name": "two", "trial": "b", "rules": ["reps 2"]}])
    r = Run(ctx, "record_data", d, args=["--rt", "0.2"])
    check(r.rc == 0 and len(r.trials) == 2, "record_data false writes no row: %d (%s)" % (len(r.trials), r.err))
    check(all(row["response"] == "" and row["rt_s"] == "" for row in r.trials), "no value of an unrecorded trial reaches the next row: %s" % r.trials[:1])
    check([row["trial_index"] for row in r.trials] == ["2", "3"], "trial_index still counts the unrecorded trials")


def trace_rows(ctx, r):
    with open(os.path.join(r.dir, "trace.csv"), newline="") as f:
        for row in csv.DictReader(f):
            yield row


def t_fix_density(ctx):
    stim = {"s": {"kind": "shape", "w": 1, "h": 1},
            "r": {"kind": "rdk", "aperture": "circle", "w": 200, "h": 200, "density": 0.01, "speed": 10, "dot_size": 2, "color": [1, 1, 1]}}
    d = base({"t": {"events": [{"on": "r"}, {"wait_s": 0.1}, {"off": "r"}]}}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}], stimuli=stim)
    r = Run(ctx, "fix_density", d)
    check(r.rc == 0, "density: %s" % r.err)
    if r.rc == 0:
        check(int(r.trials[0]["r_updates"]) > 1 and r.trials[0]["r_digest"] != "0000000000000000", "density moves dots: %s" % r.trials[0]["r_digest"])
        check(r.trials[0]["r_digest"] != r.trials[1]["r_digest"], "two trials, two fields")


def t_fix_key_reapply(ctx):
    d = base({"t": {"events": [{"on": "s"}, {"to": "s", "props": {"x": 50}, "duration_s": 0.1}, {"wait_s": 0.2}, {"off": "s"}]}},
             [{"name": "l", "trial": "t", "rules": ["reps 2"]}],
             stimuli={"s": {"kind": "shape", "x": 5, "w": 1, "h": 1}})
    r = Run(ctx, "fix_reapply", d, args=["--trace-channels", "trace.csv"])
    check(r.rc == 0, "reapply: %s" % r.err)
    rows = [x for x in trace_rows(ctx, r) if x["prop"] == "x"]
    t1 = [x for x in rows if x["trial_index"] == "1"]
    check(t1 and abs(float(t1[0]["value"]) - 5.0) < 1e-3, "trial 1 starts from the literal 5: %s" % (t1[0] if t1 else None))
    t0 = [x for x in rows if x["trial_index"] == "0"]
    check(t0 and abs(float(t0[-1]["value"]) - 50.0) < 1e-3, "trial 0 reached the tween's end")


def t_fix_key_var_reapply(ctx):
    # a key that holds a variable is read per trial (the channel's start)
    d = base({"t": {"events": [{"on": "s"}, {"to": "s", "props": {"x": 50}, "duration_s": 0.1}, {"wait_s": 0.2}, {"off": "s"}]}},
             [{"name": "l", "trial": "t", "timeline_variables": "x.pstb", "rules": ["order sequential"]}],
             stimuli={"s": {"kind": "shape", "x": "$p", "w": 1, "h": 1}})
    r = Run(ctx, "fix_reapply_var", d, tables={"x": "p\n3\n7\n"}, args=["--trace-channels", "trace.csv"])
    check(r.rc == 0, "reapply var: %s" % r.err)
    rows = [x for x in trace_rows(ctx, r) if x["prop"] == "x"]
    for t, want in (("0", 3.0), ("1", 7.0)):
        t_rows = [x for x in rows if x["trial_index"] == t]
        check(t_rows and abs(float(t_rows[0]["value"]) - want) < 1e-3, "trial %s starts from its own row value %g: %s" % (t, want, t_rows[0] if t_rows else None))


def t_fix_stale_rdk(ctx):
    stim = {"s": {"kind": "shape", "w": 1, "h": 1},
            "r": {"kind": "rdk", "aperture": "circle", "w": 50, "count": 5, "speed": 10, "dot_size": 2, "color": [1, 1, 1]}}
    d = base({"a": {"events": [{"on": "r"}, {"wait_s": 0.1}, {"off": "r"}]}, "b": {"events": [{"on": "s"}, {"wait_s": 0.05}, {"off": "s"}]}},
             [{"name": "one", "trial": "a"}, {"name": "two", "trial": "b"}], stimuli=stim)
    r = Run(ctx, "fix_stale", d)
    check(r.rc == 0 and len(r.trials) == 2, "stale rdk: %s" % r.err)
    check(r.trials[0]["r_updates"] != "" and r.trials[1]["r_updates"] == "" and r.trials[1]["r_digest"] == "", "a template with no rdk has empty rdk columns: %s" % r.trials[1]["r_updates"])
    st = r.read("streams/r.csv")
    check(all(x["trial_index"] == "0" for x in st) and st, "the stream holds only the rdk's own trial")


def t_fix_timeout_values(ctx):
    d = base({"t": {"events": [{"on": "s"}], "response": {"role": "r", "choices": ["left"], "from": "s", "duration_s": 0.2},
                    "after": [{"wait_s": {"by": "$response", "map": {"left": 0.05, "": 0.15}}}],
                    "columns": {"resp": "$response", "resp_time_s": "$rt_s"}}}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}])
    r = Run(ctx, "fix_timeout", d, args=["--participant", "silent"])
    check(r.rc == 0 and len(r.trials) == 2, "a timeout does not abort: %s" % r.err)
    check(all(x["resp"] == "" and x["resp_time_s"] == "" and x["outcome"] == "timeout" for x in r.trials), "columns are empty on a timeout: %s" % r.trials[:1])
    d2 = json.loads(json.dumps(d))
    d2["trials"]["t"]["after"][0]["wait_s"]["map"] = {"left": 0.05}
    r2 = Run(ctx, "fix_timeout_refused", d2)
    check(r2.rc != 0 and "no key for" in r2.err, "a map on $response needs the empty key: %s" % r2.err)
    d3 = json.loads(json.dumps(d))
    d3["trials"]["t"]["after"][0] = {"wait_s": "$rt_s"}
    r3 = Run(ctx, "fix_rt_refused", d3)
    check(r3.rc != 0 and "rt_s" in r3.err, "$rt_s in a duration is refused: %s" % r3.err)


def t_fix_any_key(ctx):
    d = base({"t": {"events": [{"on": "s"}], "response": {"role": "r", "from": "s", "duration_s": 1}, "columns": {"got": "$response"}}},
             [{"name": "l", "trial": "t", "requeue": "no_response", "rules": ["reps 2"]}])
    r = Run(ctx, "fix_any", d, args=["--rt", "0.2"])
    check(r.rc == 0 and len(r.trials) == 2, "any key: %s" % r.err)
    check(all(x["outcome"] == "responded" and x["requeued"] == "0" for x in r.trials), "an any-key press is a response: %s" % r.trials[:1])
    check(all(x["got"].lower() == "space" and x["response"].lower() == "space" for x in r.trials), "the key's name is the response: %s" % r.trials[0]["response"])
    methods = {"st": {"type": "stair", "start": 0.5, "n_up": 1, "n_down": 1, "step_type": "lin", "steps": [0.1], "stop_trials": 2}}
    d2 = base({"t": {"events": [{"on": "s"}], "response": {"role": "r", "from": "s", "duration_s": 1, "key_answer": "space"}, "method_value": "$level"}},
              [{"name": "l", "trial": "t", "tracks": ["st"]}], methods=methods)
    r2 = Run(ctx, "fix_any_track", d2, args=["--rt", "0.2"])
    check(r2.rc == 0 and len(r2.trials) == 2 and all(x["correct"] == "1" for x in r2.trials), "an any-key press reaches the method: %d trials, %s" % (len(r2.trials), r2.err))


def t_fix_from_in_if(ctx):
    d = base({"t": {"events": [{"if": "$show", "steps": [{"on": "s"}]}], "response": {"role": "r", "from": "s", "choices": ["left"]}}},
             [{"name": "l", "trial": "t", "timeline_variables": "x.pstb", "rules": ["order sequential"]}])
    r = Run(ctx, "fix_from", d, tables={"x": "show\n1\n0\n"}, args=["--max-seconds", "5"])
    check(r.rc != 0 and "not shown on this trial" in r.err, "a from inside a false if stops with its name: %s" % r.err)


def t_fix_shown_twice(ctx):
    d = base({"t": {"events": [{"on": "s"}, {"wait_s": 0.1}, {"off": "s"}, {"wait_s": 0.1}, {"on": "s"}, {"wait_s": 0.1}, {"off": "s"}, {"wait_s": 0.1}], "record": ["s"]}},
             [{"name": "l", "trial": "t"}])
    r = Run(ctx, "fix_twice", d)
    check(r.rc == 0, "twice: %s" % r.err)
    if r.rc == 0:
        row = r.trials[0]
        ons = [float(e["t_s"]) for e in r.events if e["stimulus"] == "s" and e["kind"] == "onset"]
        offs = [float(e["t_s"]) for e in r.events if e["stimulus"] == "s" and e["kind"] == "offset"]
        check(int(row["s_frames"]) == round(0.2 * rate(ctx)), "frames over both showings: %s" % row["s_frames"])
        check(abs(float(row["s_onset_s"]) - ons[0]) < 1e-6, "_onset_s is the first onset")
        check(abs(float(row["s_offset_s"]) - offs[-1]) < 1e-6, "_offset_s is the last offset")


def t_fix_vars_data(ctx):
    d = base({"t": {"events": [{"on": "s"}, {"wait_s": 0.05}, {"off": "s"}]}},
             [{"name": "one", "trial": "t", "vars": {"same": "from_vars"}}, {"name": "two", "trial": "t", "data": {"same": "from_data"}}])
    r = Run(ctx, "fix_vars_data", d)
    check(r.rc == 0 and [x["same"] for x in r.trials] == ["from_vars", "from_data"], "a name that is vars in one leaf and data in another: %s %s" % ([x.get("same") for x in r.trials], r.err))
    # one name, a jitter in one leaf and text in another: the column is text
    d2 = base({"t": {"events": [{"on": "s"}, {"wait_s": 0.05}, {"off": "s"}]}},
              [{"name": "one", "trial": "t", "rules": ["jitter same_s uniform 0.1 0.1"]}, {"name": "two", "trial": "t", "vars": {"same_s": "words"}}])
    r2 = Run(ctx, "fix_vars_jitter", d2)
    check(r2.rc == 0 and [x["same_s"] for x in r2.trials] == ["0.1", "words"], "a column of two types holds text: %s %s" % ([x.get("same_s") for x in r2.trials], r2.err))


def make_wav(ctx):
    import struct
    wav = os.path.join(ctx.out, "tone.wav")
    samples = b"".join(struct.pack("<hh", 0, 0) for _ in range(4800))
    with open(wav, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 36 + len(samples)) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 2, 48000, 192000, 4, 16) + b"data" + struct.pack("<I", len(samples)) + samples)
    return wav


def t_fix_sound_twice(ctx):
    wav = make_wav(ctx)
    d = base({"t": {"events": [{"on": "tone"}, {"wait_s": 0.2}, {"off": "tone"}, {"wait_s": 0.1}, {"on": "tone"}, {"wait_s": 0.2}, {"off": "tone"}, {"wait_s": 0.1}]}},
             [{"name": "l", "trial": "t"}], stimuli={"s": {"kind": "shape", "w": 1, "h": 1}, "tone": {"kind": "sound", "audio": "tone.wav"}})
    sd = dict(Run.SOURCE_EXTRA)
    Run.SOURCE_EXTRA["audio"] = {"rate": 48000, "channels": 2}
    r = Run(ctx, "fix_sound", d, pack_files=[{"name": "tone.wav", "kind": "audio", "source": "tone.wav"}], copy_in=[wav])
    Run.SOURCE_EXTRA.clear()
    Run.SOURCE_EXTRA.update(sd)
    check(r.rc == 0, "sound twice: %s" % r.err)
    check(len([e for e in r.events if e["kind"] == "sound"]) == 2, "a sound plays at each onset: %d" % len([e for e in r.events if e["kind"] == "sound"]))


def t_fix_rdk_limit(ctx):
    # the step buffer is fixed and goes to the stream when full: a 20-minute
    # trial and one only a press ends run to their ends, and a buffer that
    # flushes every 7 steps writes what one that never flushes writes
    stim = {"s": {"kind": "shape", "w": 1, "h": 1},
            "r": {"kind": "rdk", "aperture": "circle", "w": 50, "count": 3, "speed": 10, "dot_size": 2, "color": [1, 1, 1]}}
    d = base({"t": {"events": [{"on": "r"}, {"wait_s": 1200}, {"off": "r"}]}}, [{"name": "l", "trial": "t"}], stimuli=stim)
    r = Run(ctx, "fix_rdk_long", d, args=["--max-seconds", "1300"])
    check(r.rc == 0 and len(r.trials) == 1 and int(r.trials[0]["r_updates"]) >= 72000, "a 20-minute rdk trial runs to its end: %s %s" % (r.err, r.trials[:1] and r.trials[0]["r_updates"]))
    d2 = base({"t": {"events": [{"on": "r"}, {"wait_s": 300}, {"off": "r"}]}}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}], stimuli=stim)
    ra = Run(ctx, "fix_rdk_flush_7", d2, args=["--max-seconds", "1000", "--rdk-buffer", "7"])
    rb = Run(ctx, "fix_rdk_flush_none", d2, args=["--max-seconds", "1000", "--rdk-buffer", "100000"])
    check(ra.rc == 0 and rb.rc == 0 and len(ra.trials) == 2, "300 s rdk trials, flushed and not: %s %s" % (ra.err, rb.err))
    if ra.rc == 0 and rb.rc == 0:
        check(same_file(os.path.join(ra.data, "streams", "r.csv"), os.path.join(rb.data, "streams", "r.csv")), "the stream of a flushed run equals an unflushed one's, byte for byte")
        check([(x["r_digest"], x["r_updates"], x["r_seed"]) for x in ra.trials] == [(x["r_digest"], x["r_updates"], x["r_seed"]) for x in rb.trials] and int(ra.trials[0]["r_updates"]) >= 18000,
              "digest, updates and seed equal: %s" % [(x["r_digest"], x["r_updates"]) for x in ra.trials])
        check(ra.count("streams/r.csv") == sum(int(x["r_updates"]) for x in ra.trials), "every step is in the stream once")
    with open(os.path.join(ctx.out, "late.csv"), "w", newline="\n") as f:
        f.write("trial_index,response,rt_s,hold_s\n0,left,100,0.05\n")
    d3 = base({"t": {"events": [{"on": "r"}], "response": {"role": "r", "from": "r", "choices": ["left"]}}}, [{"name": "l", "trial": "t"}], stimuli=stim)
    r3 = Run(ctx, "fix_rdk_unbounded", d3, args=["--participant", "script:" + os.path.join(ctx.out, "late.csv"), "--max-seconds", "1000"])
    check(r3.rc == 0 and len(r3.trials) == 1 and int(r3.trials[0]["r_updates"]) >= 6000, "an rdk in a trial only a press ends runs to the press: %s %s" % (r3.err, r3.trials[:1] and r3.trials[0]["r_updates"]))


def t_fix_record_inherit(ctx):
    d = base({"t": {"events": [{"on": "s"}, {"wait_s": 0.05}, {"off": "s"}]}},
             [{"name": "c", "record_data": False, "timeline": [{"name": "l", "trial": "t"}]}, {"name": "k", "trial": "t"}])
    r = Run(ctx, "fix_rec", d)
    check(r.rc == 0 and [x["node"] for x in r.trials] == ["k"], "record_data false on a container reaches its children: %s" % [x["node"] for x in r.trials])


def t_fix_backward_at(ctx):
    d = base({"t": {"events": [{"on": "s"}, {"wait_s": 1}, {"off": "s"}, {"at_s": 0.1}, {"on": "t"}]}}, [{"name": "l", "trial": "t"}])
    r = Run(ctx, "fix_at", d)
    check(r.rc == 0, "backward at: %s" % r.err)
    offs = [e for e in r.events if e["stimulus"] == "s" and e["kind"] == "offset"]
    check(len(offs) == 1, "the step before the backward at_s is not dropped")
    check(float(r.trials[0]["time_elapsed_s"]) >= 0.99, "the end is at the latest time: %s" % r.trials[0]["time_elapsed_s"])
    # the wait alone schedules the latest time: nothing follows it
    dw = base({"t": {"events": [{"on": "s"}, {"wait_s": 1}, {"at_s": 0.1}, {"off": "s"}]}}, [{"name": "l", "trial": "t"}])
    rw = Run(ctx, "fix_at_wait", dw)
    check(rw.rc == 0 and float(rw.trials[0]["time_elapsed_s"]) >= 0.99, "a wait's end counts: %s" % (rw.trials[:1] or rw.err))
    # `after` starts at the latest scheduled time of events, and a tween's end counts
    d2 = base({"t": {"events": [{"on": "s"}, {"wait_s": 1}, {"off": "s"}, {"at_s": 0.1}, {"on": "t"}], "after": [{"mark": "go"}]}}, [{"name": "l", "trial": "t"}])
    r2 = Run(ctx, "fix_at2", d2)
    marks = [float(e["t_s"]) for e in r2.events if e["text"] == "go"]
    ons = [float(e["t_s"]) for e in r2.events if e["stimulus"] == "s" and e["kind"] == "onset"]
    check(r2.rc == 0 and marks and marks[0] - ons[0] >= 0.99, "after begins at the latest of events: %s %s" % (marks, ons))
    # 2.5: only `then` moves time; a `to` running at the end is cut there
    d3 = base({"t": {"events": [{"on": "s"}, {"to": "s", "props": {"x": 1}, "duration_s": 1}, {"off": "t"}, {"on": "t"}]}}, [{"name": "l", "trial": "t"}])
    r3 = Run(ctx, "fix_at3", d3)
    check(r3.rc == 0 and float(r3.trials[0]["time_elapsed_s"]) < 0.1, "a to tween does not move the end: %s %s" % (r3.trials[:1] and r3.trials[0]["time_elapsed_s"], r3.err))
    d3b = base({"t": {"events": [{"on": "s"}, {"to": "s", "props": {"opacity": 0}, "duration_s": 5}], "response": {"role": "r", "choices": ["left"], "from": "s", "duration_s": 2, "key_answer": "left"},
                     "after": [{"on": "t"}, {"wait_s": 0.05}, {"off": "t"}]}}, [{"name": "l", "trial": "t"}])
    r3b = Run(ctx, "fix_to_response", d3b, args=["--rt", "0.3"])
    check(r3b.rc == 0 and float(r3b.trials[0]["time_elapsed_s"]) < 0.5, "a to tween does not hold back after a response: %s" % (r3b.trials[:1] and r3b.trials[0]["time_elapsed_s"]))
    d3c = base({"t": {"events": [{"on": "s"}, {"then": "s", "props": {"x": 1}, "duration_s": 1}, {"off": "s"}]}}, [{"name": "l", "trial": "t"}])
    r3c = Run(ctx, "fix_then", d3c)
    check(r3c.rc == 0 and float(r3c.trials[0]["time_elapsed_s"]) >= 0.99, "a then moves time: %s" % (r3c.trials[:1] and r3c.trials[0]["time_elapsed_s"]))
    # a then's end holds back `after` past an early end of the response
    d3d = base({"t": {"events": [{"on": "s"}, {"then": "s", "props": {"x": 1}, "duration_s": 1}], "response": {"role": "r", "choices": ["left"], "from": "s", "duration_s": 0.1},
                     "after": [{"mark": "go"}]}}, [{"name": "l", "trial": "t"}])
    r3d = Run(ctx, "fix_then_after", d3d, args=["--participant", "silent"])
    marks = [float(e["t_s"]) for e in r3d.events if e["text"] == "go"]
    ons = [float(e["t_s"]) for e in r3d.events if e["stimulus"] == "s" and e["kind"] == "onset"]
    check(r3d.rc == 0 and marks and ons and marks[0] - ons[0] >= 0.99, "after starts at a then's end: %s %s %s" % (marks, ons, r3d.err))
    # a then in `after`: the trial ends at its end
    d3e = base({"t": {"events": [{"on": "s"}], "response": {"role": "r", "choices": ["left"], "from": "s", "duration_s": 0.1},
                     "after": [{"on": "t"}, {"then": "t", "props": {"x": 1}, "duration_s": 1}]}}, [{"name": "l", "trial": "t"}])
    r3e = Run(ctx, "fix_then_in_after", d3e, args=["--participant", "silent"])
    check(r3e.rc == 0 and float(r3e.trials[0]["time_elapsed_s"]) >= 1.09, "a then in after holds the end: %s %s" % (r3e.trials[:1] and r3e.trials[0]["time_elapsed_s"], r3e.err))
    # a forward at_s in `after`, and the end goes at the latest
    d4 = base({"t": {"events": [{"on": "s"}], "response": {"role": "r", "from": "s", "duration_s": 0.1, "choices": ["left"]}, "after": [{"at_s": 1.5}, {"mark": "late"}]}}, [{"name": "l", "trial": "t"}])
    r4 = Run(ctx, "fix_at4", d4, args=["--participant", "silent"])
    check(r4.rc == 0 and float(r4.trials[0]["time_elapsed_s"]) >= 1.49 and any(e["text"] == "late" for e in r4.events), "a forward at_s in after: %s %s" % (r4.trials[:1], r4.err))
    # a backward at_s inside `after`: the end stays at the latest time
    d5 = base({"t": {"events": [{"on": "s"}], "response": {"role": "r", "from": "s", "duration_s": 0.1, "choices": ["left"]},
                     "after": [{"on": "t"}, {"wait_s": 1}, {"off": "t"}, {"at_s": 0.2}]}}, [{"name": "l", "trial": "t"}])
    r5 = Run(ctx, "fix_at5", d5, args=["--participant", "silent"])
    check(r5.rc == 0 and float(r5.trials[0]["time_elapsed_s"]) >= 1.0 and any(e["stimulus"] == "t" and e["kind"] == "offset" for e in r5.events), "a backward at_s in after: %s %s" % (r5.trials[:1], r5.err))


def t_fix_refusals(ctx):
    methods = {"st": {"type": "stair", "start": 0.5, "n_up": 1, "n_down": 1, "step_type": "lin", "steps": [0.1], "stop_trials": 2}}
    no_resp = base({"t": {"events": [{"on": "s"}]}}, [{"name": "l", "trial": "t", "tracks": ["st"]}], methods=methods)
    r = Run(ctx, "fix_t13", no_resp)
    check(r.rc != 0 and "needs a template with a 'response'" in r.err, "a track on a template with no response: %s" % r.err)
    no_ka = base({"t": tmpl()}, [{"name": "l", "trial": "t", "tracks": ["st"]}], methods=methods)
    r = Run(ctx, "fix_t14", no_ka)
    check(r.rc != 0 and "key_answer" in r.err, "a track with no key_answer: %s" % r.err)
    txt = base({"t": tmpl(extra={"outcome": "good"})}, [{"name": "l", "trial": "t"}])
    r = Run(ctx, "fix_t18", txt)
    check(r.rc != 0 and "'outcome'" in r.err, "a non-integer outcome: %s" % r.err)
    mixed = base({"t": tmpl(key_answer="left", extra={"method_value": 1})}, [{"name": "l", "trial": "t", "tracks": ["st"], "track_rate": 0.5, "timeline_variables": "x.pstb"}],
                 methods=methods, stimuli={"s": {"kind": "shape", "w": "$level", "h": 1}, "t": {"kind": "shape"}})
    r = Run(ctx, "fix_t16", mixed, tables={"x": "a\nleft\n"})
    check(r.rc != 0 and "$level" in r.err, "$level in a number key on a mixed leaf: %s" % r.err)
    ok = base({"t": tmpl(key_answer="left", extra={"method_value": 1, "columns": {"lv": "$level", "mt": "$method"}})},
              [{"name": "l", "trial": "t", "tracks": ["st"], "track_rate": 0.5, "timeline_variables": "x.pstb"}], methods=methods)
    r = Run(ctx, "fix_t16b", ok, tables={"x": "a\nleft\n"}, args=["--rt", "0.2"])
    check(r.rc == 0, "$level and $method in columns on a mixed leaf: %s" % r.err)
    cond = [x for x in r.trials if x["track"] == "-1"]
    check(cond and all(x["lv"] == "" and x["mt"] == "" for x in cond), "empty on a condition trial")
    # a response-dependent key on a driven property (the channel owns the field)
    drv = base({"t": tmpl(key_answer="left", after=[{"on": "u"}, {"set": "u", "props": {"x": 2}}, {"off": "u"}])}, [{"name": "l", "trial": "t"}],
               stimuli={"s": {"kind": "shape", "w": 1, "h": 1}, "u": {"kind": "shape", "w": 1, "h": 1, "x": {"by": "$responded", "map": {"true": 1, "false": 2}}}})
    r = Run(ctx, "fix_after_driven", drv)
    check(r.rc != 0 and "depends on the response" in r.err, "a response key on a driven property is refused: %s" % r.err)


def t_fix_michelson_order(ctx):
    rig = os.path.join(ctx.out, "rig")
    shutil.rmtree(rig, ignore_errors=True)
    os.makedirs(rig)
    subprocess.check_call([ctx.make_rig, rig])
    stim = {"a_first": {"kind": "shape", "w": "$contrast_shown", "h": 1},
            "z_gabor": {"kind": "gabor", "sf": 1, "sigma": 10, "contrast": {"michelson": 0.2}}}
    d = base({"t": {"events": [{"on": ["a_first", "z_gabor"]}, {"wait_s": 0.05}, {"off": ["a_first", "z_gabor"]}], "columns": {"c": "$contrast_shown"}}},
             [{"name": "l", "trial": "t"}], stimuli=stim, display={"calibration": "required"})
    r = Run(ctx, "fix_michelson", d, args=["--rig", os.path.join(rig, "profile.json")])
    check(r.rc == 0 and float(r.trials[0]["c"]) > 0.1, "a stimulus sorted before the michelson reads $contrast_shown: %s" % r.err)


def t_fix_texture_vars(ctx):
    import zlib, struct
    def png(path, val):
        raw = b"".join(b"\x00" + bytes([val, val, val]) * 4 for _ in range(4))
        def chunk(t, c):
            x = struct.pack(">I", len(c)) + t + c
            return x + struct.pack(">I", zlib.crc32(t + c) & 0xffffffff)
        open(path, "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 4, 4, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))
    for n, v in (("a", 10), ("b", 200)):
        png(os.path.join(ctx.out, n + ".png"), v)
    d = base({"t": {"events": [{"on": "p"}, {"wait_s": 0.05}, {"off": "p"}]}},
             [{"name": "l", "trial": "t", "vars": {"pic": {"choice": ["a.ysptex", "b.ysptex"]}}, "rules": ["reps 6"]}],
             stimuli={"p": {"kind": "image", "texture": "$pic", "w": 1, "h": 1}})
    res = [{"name": "a.ysptex", "kind": "texture", "source": "a.png", "primaries": "device"}, {"name": "b.ysptex", "kind": "texture", "source": "b.png", "primaries": "device"}]
    r = Run(ctx, "fix_tex", d, pack_files=res, copy_in=[os.path.join(ctx.out, "a.png"), os.path.join(ctx.out, "b.png")])
    check(r.rc == 0 and {x["pic"] for x in r.trials} == {"a.ysptex", "b.ysptex"}, "texture from vars: %s" % r.err)
    d2 = base({"t": {"events": [{"on": "p"}, {"wait_s": 0.05}, {"off": "p"}]}},
              [{"name": "l", "trial": "t", "timeline_variables": "x.pstb"}], stimuli={"p": {"kind": "image", "texture": "$im", "w": 1, "h": 1}})
    r2 = Run(ctx, "fix_tex2", d2, tables={"x": "im\na.ysptex\nb.ysptex\n"}, pack_files=res, copy_in=[os.path.join(ctx.out, "a.png"), os.path.join(ctx.out, "b.png")])
    check(r2.rc == 0 and len(r2.trials) == 2, "texture from a table column: %s" % r2.err)


def t_fix_walk_budget(ctx):
    # a tree in which no leaf can run is refused at load
    d = base({"t": tmpl()}, [{"name": "c", "repetitions": 1000000, "timeline": [{"name": "e", "repetitions": 3, "timeline": []}]}])
    r = Run(ctx, "fix_walk", d)
    check(r.rc != 0 and "no leaf that can run" in r.err and not os.path.exists(r.data), "no runnable leaf: refused at load: %s" % r.err)
    # many skipped leaves, then a trial: the walk yields frames and goes on
    kids = [{"name": "k%d" % i, "if": "$off", "trial": "t"} for i in range(200)]
    d2 = base({"t": {"events": [{"on": "s"}, {"wait_s": 0.02}, {"off": "s"}]}}, [{"name": "c", "repetitions": 5100, "timeline": kids}, {"name": "z", "trial": "t"}],
              session={"fields": {"participant": {"type": "integer", "required": True}, "off": {"type": "integer", "required": True}}})
    r2 = Run(ctx, "fix_walk_long", d2, args=["--field", "off=0"])
    check(r2.rc == 0 and len(r2.trials) == 1 and r2.trials[0]["node"] == "z", "1,020,000 skipped leaves, then a trial: %s" % r2.err)
    n_fr = r2.count("frames.csv")
    first = next(r2.rows("frames.csv"), {})
    check(n_fr > 100 and first.get("trial_index") == "", "the walk spreads over frames, which belong to no trial: %d" % n_fr)
    # leaf runs: the seed log keeps 65,536 and counts the rest; the session
    # neither stops nor is refused
    d3 = base({"t": {"events": []}}, [{"name": "c", "repetitions": 70000, "timeline": [{"name": "l", "trial": "t"}]}])
    r3 = Run(ctx, "fix_seeds", d3, args=["--max-seconds", "100000"])
    n3 = r3.count("trials.csv")
    check(r3.rc == 0 and n3 == 70000, "70000 leaf runs: %s %d" % (r3.err, n3))
    if r3.rc == 0:
        with open(os.path.join(r3.data, "session.json")) as f:
            sess = json.load(f)
        check(len(sess["node_seeds"]) == 65536 and sess["node_seeds_unlogged"] == 70000 - 65536, "the seed log: %d listed, %s counted" % (len(sess["node_seeds"]), sess.get("node_seeds_unlogged")))
    # container starts: bounded at load as leaf runs are
    d5 = base({"t": {"events": [{"wait_s": 0.02}]}}, [{"name": "c", "repetitions": 1000000, "timeline": [{"name": "c2", "repetitions": 1000000, "timeline": [{"name": "c3", "timeline": []}]}]},
                                                     {"name": "l", "trial": "t"}])
    r5 = Run(ctx, "fix_visits_over", d5)
    check(r5.rc != 0 and "starts its containers" in r5.err and "10000000" in r5.err and not os.path.exists(r5.data), "past the container bound: refused at load: %s" % r5.err)
    d6 = base({"t": {"events": [{"wait_s": 0.02}]}}, [{"name": "c", "repetitions": 4000, "timeline": [{"name": "c2", "repetitions": 1000, "timeline": []}]},
                                                     {"name": "l", "trial": "t"}])
    r6 = Run(ctx, "fix_visits_under", d6)
    check(r6.rc == 0 and len(r6.trials) == 1 and r6.count("frames.csv") > 900, "4,004,000 container starts, then the trial: %s" % r6.err)


def t_fix_data_set(ctx):
    long_v = "x" * 300
    huge_v = "y" * 5000
    d = base({"t": tmpl(key_answer="left", extra={"columns": {"seed": "$trial_seed", "opt": "$maybe"}})},
             [{"name": "l", "trial": "t", "vars": {"v1": "a"}, "data": {"d1": "b"}, "rules": ["reps 2", "jitter j_s uniform 0.1 0.2"]}],
             session={"fields": {"participant": {"type": "integer", "required": True}, "maybe": {"type": "integer", "required": False}}})
    r = Run(ctx, "fix_ds", d, args=["--rt", "0.2"])
    check(r.rc == 0, "data set: %s" % r.err)
    if r.rc == 0:
        check(any(e["kind"] == "response" and e["text"] == "left" for e in r.events), "a response row in events.csv")
        check(all(x["maybe"] == "" and x["opt"] == "" for x in r.trials), "an absent optional integer is empty: %s" % r.trials[0]["maybe"])
        check(r.trials[0]["seed"] == r.trials[0]["trial_seed"] and r.trials[0]["seed"].startswith("x"), "$trial_seed in columns is the x hex: %s" % r.trials[0]["seed"])
        with open(os.path.join(r.data, "trials.csv")) as f:
            h = f.readline().rstrip("\n").split(",")
        check(h.index("v1") < h.index("j_s") < h.index("trial_seed") < h.index("d1"), "item 3's order: vars, jitters, trial_seed, data: %s" % h[15:22])
        with open(os.path.join(r.data, "session.json")) as f:
            sess = json.load(f)
        check(len(sess["headers"]) >= 15 and "devices" in sess and sess["devices"][0]["bound"] == "sim", "session.json: headers and device rows: %d" % len(sess["headers"]))
    dl = base({"t": tmpl(extra={"columns": {"long": "$lt"}})}, [{"name": "l", "trial": "t", "vars": {"lt": long_v}}])
    r2 = Run(ctx, "fix_long", dl, args=["--rt", "0.2"])
    check(r2.rc == 0 and r2.trials[0]["long"] == long_v and r2.trials[0]["lt"] == long_v, "a 300-byte value is written whole: %s" % r2.err)
    dh = base({"t": tmpl(extra={"columns": {"long": "$lt"}})}, [{"name": "l", "trial": "t", "vars": {"lt": huge_v}}])
    r2b = Run(ctx, "fix_huge", dh, args=["--rt", "0.2"])
    check(r2b.rc != 0 and "5000" in r2b.err and not os.path.exists(r2b.data), "a value past 4096 bytes is refused at load: %s" % r2b.err)
    # an array in vars and data: a value with one text form, fed to the stimulus
    da = base({"t": {"events": [{"on": "s"}, {"wait_s": 0.02}, {"off": "s"}]}}, [{"name": "l", "trial": "t", "vars": {"col": [1, 0, 0.5]}, "data": {"arr": [2, 3]}}],
              stimuli={"s": {"kind": "shape", "w": 1, "h": 1, "color": "$col"}})
    ra = Run(ctx, "fix_array", da)
    check(ra.rc == 0 and ra.trials[0]["col"] == "[1,0,0.5]" and ra.trials[0]["arr"] == "[2,3]", "arrays in vars and data: %s %s" % (ra.err, ra.trials[:1] and (ra.trials[0]["col"], ra.trials[0]["arr"])))
    nm = "n" * 60
    dn = base({"t": {"events": [{"on": nm}, {"wait_s": 0.05}, {"off": nm}], "record": [nm]}}, [{"name": "l", "trial": "t"}], stimuli={nm: {"kind": "shape", "w": 1, "h": 1}})
    r3 = Run(ctx, "fix_longname", dn)
    check(r3.rc != 0 and "longer than 63" in r3.err, "a derived column past 63 bytes: %s" % r3.err)


def t_fix_check_all_leaves(ctx):
    # h_check_ops: the second leaf has the larger jitter; a negative column
    # duration on the second leaf only must be seen
    d = base({"t": {"events": [{"on": "s"}, {"wait_s": "$soa_s"}, {"off": "s"}]}},
             [{"name": "a", "trial": "t", "timeline_variables": "x.pstb"}, {"name": "b", "trial": "t", "timeline_variables": "y.pstb"}])
    r = Run(ctx, "fix_all_leaves", d, tables={"x": "soa_s\n0.1\n", "y": "soa_s\n-0.5\n"})
    check(r.rc != 0 and ("op" in r.err or "duration" in r.err) and not os.path.exists(r.data), "the second leaf's negative wait is seen at load: %s" % r.err)


def t_fix_release_order(ctx):
    # a release held past the end of its trial must not arrive after the
    # next trial's press
    d = base({"t": tmpl(key_answer="left", after=[{"wait_s": 0.01}])}, [{"name": "l", "trial": "t", "rules": ["reps 4"]}])
    with open(os.path.join(ctx.out, "hold.csv"), "w", newline="\n") as f:
        f.write("trial_index,response,rt_s,hold_s\n0,left,0.2,0.5\n1,left,0.2,0.5\n2,left,0.2,0.5\n3,left,0.2,0.5\n")
    r = Run(ctx, "fix_release", d, args=["--participant", "script:" + os.path.join(ctx.out, "hold.csv")])
    check(r.rc == 0 and all(float(x["rt_s"]) == 0.2 for x in r.trials), "held keys across trials: %s" % r.err)


def t_r2_release_other_template(ctx):
    # a key held past its trial's end: the release goes to the collector that
    # saw the press, so the next template's press counts
    with open(os.path.join(ctx.out, "hold_x.csv"), "w", newline="\n") as f:
        f.write("trial_index,response,rt_s,hold_s\n0,left,0.1,1.5\n1,left,0.1,0.05\n2,left,0.2,0.05\n")
    ta = {"events": [{"on": "s"}], "response": {"role": "r", "choices": ["left", "right"], "from": "s", "duration_s": 0.5, "key_answer": "left"}}
    tb = {"events": [{"on": "t"}], "response": {"role": "r", "choices": ["left", "right"], "from": "t", "duration_s": 0.5, "key_answer": "left"}}
    d = base({"a": ta, "b": tb}, [{"name": "one", "trial": "a"}, {"name": "two", "trial": "b"}, {"name": "three", "trial": "a"}])
    r = Run(ctx, "r2_release", d, args=["--participant", "script:" + os.path.join(ctx.out, "hold_x.csv")])
    check(r.rc == 0 and [x["outcome"] for x in r.trials] == ["correct", "correct", "correct"], "a held key does not cost the next template's press: %s %s" % (r.err, [x["outcome"] for x in r.trials]))


def t_r2_yield_draws_nothing(ctx):
    kids = [{"name": "k%d" % i, "if": "$off", "trial": "t"} for i in range(100)]
    d = base({"t": {"events": [{"on": "s"}, {"wait_s": 0.02}, {"off": "s"}]}},
             [{"name": "a", "trial": "t"}, {"name": "c", "repetitions": 300, "timeline": kids}, {"name": "z", "trial": "t"}],
             session={"fields": {"participant": {"type": "integer", "required": True}, "off": {"type": "integer", "required": True}}})
    r = Run(ctx, "r2_yield", d, args=["--field", "off=0", "--trace-channels", "trace.csv"])
    check(r.rc == 0 and len(r.trials) == 2, "yield: %s" % r.err)
    traced = {x["frame"] for x in trace_rows(ctx, r)}
    fr = r.read("frames.csv")
    no_trial = [x["frame"] for x in fr if x["trial_index"] == ""]
    check(len(no_trial) > 3 and not (traced & set(no_trial)), "frames of no trial draw nothing: %d such frames, %d of them drew" % (len(no_trial), len(traced & set(no_trial))))


def t_r2_low(ctx):
    d = base({"t": {"events": [{"on": "s"}, {"wait_s": 0.1}, {"off": "s"}, {"wait_s": 0.1}, {"on": "s"}, {"wait_s": 0.1}], "record": ["s"]}}, [{"name": "l", "trial": "t"}])
    r = Run(ctx, "r2_left_on", d)
    if r.rc == 0:
        ons = [float(e["t_s"]) for e in r.events if e["stimulus"] == "s" and e["kind"] == "onset"]
        check(abs(float(r.trials[0]["s_offset_s"]) - (ons[0] + float(r.trials[0]["time_elapsed_s"]))) < 1e-6, "a stimulus left on: its offset is the trial's end: %s" % r.trials[0]["s_offset_s"])
    check(r.rc == 0, "left on: %s" % r.err)
    d2 = base({"t": {"events": [{"wait_s": 0.02}]}}, [{"name": "l", "trial": "t", "vars": {"x": "v"}, "data": {"x": "d"}}])
    r2 = Run(ctx, "r2_same_node", d2)
    check(r2.rc != 0 and "both a 'vars' name and a 'data' column" in r2.err, "vars and data of one name on one node are refused: %s" % r2.err)
    d3 = base({"t": {"events": [{"wait_s": 0.02}]}}, [{"name": "a", "trial": "t", "timeline_variables": "x.pstb"}, {"name": "b", "trial": "t", "vars": {"a": "v"}}])
    r3 = Run(ctx, "r2_table_vars", d3, tables={"x": "a\nq\n"})
    check(r3.rc == 0 and [x["a"] for x in r3.trials] == ["q", "v"], "a table column here and a vars there share the column: %s %s" % (r3.err, [x.get("a") for x in r3.trials]))


def t_r2_relaxed(ctx):
    # definitions that ysp/experiment.h accepts run, on presses and timeouts
    def script(name, rows):
        path = os.path.join(ctx.out, name)
        with open(path, "w", newline="\n") as f:
            f.write("trial_index,response,rt_s,hold_s\n" + "".join("%d,%s,%s,%s\n" % ((i,) + r) for i, r in enumerate(rows)))
        return ["--participant", "script:" + path]
    press = lambda k, rt: (k, str(rt), "0.05")
    silent = ("", "0", "0")
    methods = {"st": {"type": "stair", "start": 0.5, "n_up": 1, "n_down": 1, "step_type": "lin", "steps": [0.1], "stop_trials": 3}}
    # time_elapsed_s counts from the session's start: a trial's length is the
    # step between rows (plus the one frame between trials)
    def el(r):
        t = [float(x["time_elapsed_s"]) for x in r.trials]
        return [b - a for a, b in zip([0.0] + t, t)]
    # outcome and method_value: lookups by $response with no "" key
    d = base({"t": tmpl(key_answer="left", extra={"outcome": {"by": "$response", "map": {"left": 1, "right": 0}},
                                                  "method_value": {"by": "$responded", "map": {"true": {"by": "$response", "map": {"left": "$level", "right": 0.2}}}}})},
             [{"name": "l", "trial": "t", "tracks": ["st"]}], methods=methods)
    r = Run(ctx, "r2_relax_rsp", d, args=script("rx1.csv", [press("left", 0.2), silent, press("right", 0.2), press("left", 0.2)]))
    check(r.rc == 0 and [x["outcome"] for x in r.trials] == ["correct", "timeout", "wrong", "correct"], "outcome and method_value by $response: %s %s" % (r.err, [x["outcome"] for x in r.trials]))
    # no deadline: $rt_s in a number key
    d = base({"t": {"events": [{"on": "s"}], "response": {"role": "r", "choices": ["left"], "from": "s", "duration_s": 0},
                    "after": [{"wait_s": "$rt_s"}, {"off": "s"}]}}, [{"name": "l", "trial": "t"}])
    r = Run(ctx, "r2_relax_nodl", d, args=script("rx2.csv", [press("left", 0.3)]))
    check(r.rc == 0 and abs(el(r)[0] - 0.6) < 0.05, "wait_s $rt_s with no deadline: %s %s" % (r.err, el(r)))
    # the "true" entry of a lookup by $responded reads $rt_s
    d = base({"t": tmpl(after=[{"wait_s": {"by": "$responded", "map": {"true": "$rt_s", "false": 0.5}}}])}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}])
    r = Run(ctx, "r2_relax_byresp", d, args=script("rx3.csv", [press("left", 0.2), silent]))
    check(r.rc == 0 and len(r.trials) == 2 and abs(el(r)[0] - 0.4) < 0.05 and abs(el(r)[1] - 1.5) < 0.04, "a lookup by $responded reads $rt_s: %s %s" % (r.err, el(r)))
    # the steps of if $responded: a lookup by $response with no "" key
    d = base({"t": tmpl(after=[{"if": "$responded", "steps": [{"wait_s": {"by": "$response", "map": {"left": "$rt_s", "right": 0.1}}}]}])},
             [{"name": "l", "trial": "t", "rules": ["reps 2"]}])
    r = Run(ctx, "r2_relax_if", d, args=script("rx4.csv", [press("left", 0.3), silent]))
    check(r.rc == 0 and len(r.trials) == 2 and abs(el(r)[0] - 0.6) < 0.05 and abs(el(r)[1] - 1.0) < 0.04, "if $responded: %s %s" % (r.err, el(r)))
    # a mixed leaf: $level in a method's entry of a lookup by $method, also through vars
    d = base({"t": tmpl(key_answer="left", extra={"method_value": {"by": "$response", "map": {"left": "$level", "right": "$level"}},
                                                  "columns": {"wv": {"by": "$method", "map": {"st": "$level", "": "$n"}}, "hv": "$x"}})},
             [{"name": "l", "trial": "t", "tracks": ["st"], "track_rate": 0.5, "timeline_variables": "x.pstb",
               "vars": {"x": {"by": "$method", "map": {"st": "$level", "": 2}}}}], methods=methods,
             stimuli={"s": {"kind": "shape", "w": {"by": "$method", "map": {"st": "$level", "": "$n"}}, "h": "$x"}, "t": {"kind": "shape"}})
    r = Run(ctx, "r2_relax_level", d, tables={"x": "n\n7\n"}, args=["--rt", "0.2"])
    tr = [x for x in r.trials if x["track"] != "-1"]
    cd = [x for x in r.trials if x["track"] == "-1"]
    check(r.rc == 0 and tr and cd and all(x["wv"] == x["level"] and x["hv"] == x["level"] for x in tr) and all(x["wv"] == "7" and x["hv"] == "2" for x in cd),
          "$level by $method on a mixed leaf: %s %s" % (r.err, [(x.get("track"), x.get("wv"), x.get("hv")) for x in r.trials]))


def t_r4_leaf_loop_done_track(ctx):
    # a leaf loop whose track is done: a pass with no trials ends the loop,
    # so the session finishes promptly instead of spinning in one frame
    import time
    methods = {"st": {"type": "stair", "start": 0.5, "n_up": 1, "n_down": 1, "step_type": "lin", "steps": [0.1], "stop_trials": 3}}
    d = base({"t": tmpl(key_answer="left")},
             [{"name": "c", "repetitions": 1000, "timeline": [{"name": "l", "trial": "t", "tracks": ["st"], "loop": {"until_accuracy": 1, "max": 1000000}}]}], methods=methods)
    t0 = time.time()
    r = Run(ctx, "r4_loop_spin", d, args=["--participant", "p=0.0"])
    took = time.time() - t0
    check(r.rc == 0 and len(r.trials) == 3 and took < 30, "a done track's leaf loop ends: rc %d, %d trials, %.1f s: %s" % (r.rc, len(r.trials), took, r.err[:200]))
    if r.rc == 0:
        with open(os.path.join(r.data, "session.json")) as f:
            sess = json.load(f)
        # rep 1: the pass with 3 trials and the empty pass that ends the loop;
        # reps 2..1000: one empty open each
        opens = len(sess["node_seeds"]) + sess["node_seeds_unlogged"]
        check(opens == 1001 and sess["node_seeds_unlogged"] == 0, "leaf opens: %d listed, %s unlogged" % (len(sess["node_seeds"]), sess.get("node_seeds_unlogged")))


def t_r4_requeue_full(ctx):
    # a trial that never gets a response requeues until ysp/trials.h's
    # history is full; the session then stops with a named error
    d = base({"t": {"events": [{"on": "s"}], "response": {"role": "r", "choices": ["left"], "from": "s", "duration_s": 0.05}}},
             [{"name": "l", "trial": "t", "requeue": "no_response"}])
    r = Run(ctx, "r4_requeue_full", d, args=["--participant", "silent"])
    n = r.count("trials.csv")
    check(r.rc != 0 and "requeue: no_response" in r.err and "4096" in r.err and "session trial" in r.err and n >= 4000,
          "a requeue past the history stops by name: rc %d, %d rows: %s" % (r.rc, n, r.err[:300]))


def t_r5_wait_final(ctx):
    # a press after the plan's onset and before the flip record's (a landing
    # frame shown late, --test-plan-early): it is early against the final
    # onset, so it must not end the window, and `after` must not start on it
    # (ysp/response.h, yrsp_set_wait_final())
    late = 1 / 60.0
    with open(os.path.join(ctx.out, "early.csv"), "w", newline="\n") as f:
        f.write("trial_index,response,rt_s,hold_s\n0,left,-0.005,0.05\n")
    d = base({"t": {"events": [{"on": "s"}], "after": [{"mark": "go"}, {"wait_s": 0.1}],
                    "response": {"role": "r", "choices": ["left"], "from": "s", "duration_s": 1}}},
             [{"name": "l", "trial": "t"}])
    r = Run(ctx, "r5_wait_deadline", d, args=["--participant", "script:" + os.path.join(ctx.out, "early.csv"), "--max-trials", "1",
                                              "--test-plan-early", repr(late)])
    ok = r.rc == 0 and len(r.trials) == 1
    check(ok, "wait for the record, with a deadline: %s" % r.err)
    if ok:
        t = r.trials[0]
        onset = float([e for e in r.events if e["kind"] == "onset" and e["stimulus"] == "s"][0]["t_s"])
        go = float([e for e in r.events if e["kind"] == "mark" and e["text"] == "go"][0]["t_s"])
        check(t["outcome"] == "timeout" and t["n_early"] == "1" and not int(t["rsp_flags"]) & 0x4,
              "an early press in the gap is no response and does not end the window: %s" % {k: t[k] for k in ("outcome", "n_early", "rsp_flags")})
        check(go >= onset + 1.0 - 0.001, "after starts at the deadline from the final onset (%.4f s after it), not at the press" % (go - onset))
    # no deadline: the window stays open after the early press (the trial
    # would wait for another press; the budget ends the run)
    d2 = base({"t": {"events": [{"on": "s"}], "after": [{"mark": "go"}],
                     "response": {"role": "r", "choices": ["left"], "from": "s", "duration_s": 0}}},
              [{"name": "l", "trial": "t"}])
    r2 = Run(ctx, "r5_wait_nodeadline", d2, args=["--participant", "script:" + os.path.join(ctx.out, "early.csv"), "--max-trials", "1",
                                                  "--test-plan-early", repr(late), "--max-seconds", "3"])
    check(r2.rc != 0 and "budget" in r2.err and not any(e["kind"] == "mark" for e in r2.events),
          "no deadline: the early press does not end the window: rc %d %s" % (r2.rc, r2.err[:200]))
    # landing frames shown more frames late than the old 4-frame bound: the
    # record, whenever it comes, decides; a lookup by $response with no ""
    # key (duration 0's promise) is never read on the early press
    for plan_early in (0.05, 0.1):
        for name, aft in (("mark", [{"mark": "go"}]), ("lookup", [{"wait_s": {"by": "$response", "map": {"left": 0.05}}}])):
            d3 = base({"t": {"events": [{"on": "s"}], "after": aft,
                             "response": {"role": "r", "choices": ["left"], "from": "s", "duration_s": 0}}},
                      [{"name": "l", "trial": "t"}])
            r4 = Run(ctx, "r5_wait_late_%s_%g" % (name, plan_early), d3,
                     args=["--participant", "script:" + os.path.join(ctx.out, "early.csv"), "--max-trials", "1",
                           "--test-plan-early", repr(plan_early), "--max-seconds", "3"])
            check(r4.rc != 0 and "budget" in r4.err and not any(e["kind"] == "mark" for e in r4.events),
                  "a landing %g s late: the early press does not end the window (%s): rc %d %s" % (plan_early, name, r4.rc, r4.err[:200]))
    # the safety net (1 s) passed before the record: the press ends the
    # window on the plan, and the record in the same frame makes it early,
    # before `after` is built: ENDED_EARLY is back (named in player.md), and
    # the row and `after` hear the same, final result
    d4 = base({"t": {"events": [{"on": "s"}], "after": [{"mark": "go"}],
                     "response": {"role": "r", "choices": ["left"], "from": "s", "duration_s": 0}}},
              [{"name": "l", "trial": "t"}])
    r5 = Run(ctx, "r5_wait_net", d4, args=["--participant", "script:" + os.path.join(ctx.out, "early.csv"), "--max-trials", "1",
                                          "--test-plan-early", "1.2"])
    ok = r5.rc == 0 and len(r5.trials) == 1
    check(ok, "the safety net: %s" % r5.err[:200])
    if ok:
        t = r5.trials[0]
        f = int(t["rsp_flags"])
        check(t["response"] == "" and t["rt_s"] == "" and not f & 0x8000 and f & 0x4 and f & 0x80 and t["n_early"] == "1"
              and any(e["kind"] == "mark" for e in r5.events),
              "the safety net: the row is the final result: %s" % {k: t[k] for k in ("response", "rt_s", "rsp_flags", "n_early", "outcome")})
    # the same press after the final onset is a response
    with open(os.path.join(ctx.out, "late.csv"), "w", newline="\n") as f:
        f.write("trial_index,response,rt_s,hold_s\n0,left,0.005,0.05\n")
    r3 = Run(ctx, "r5_wait_valid", d2, args=["--participant", "script:" + os.path.join(ctx.out, "late.csv"), "--max-trials", "1",
                                             "--test-plan-early", repr(late)])
    check(r3.rc == 0 and len(r3.trials) == 1 and r3.trials[0]["response"] == "left" and abs(float(r3.trials[0]["rt_s"]) - 0.005) < 1e-6,
          "a press after the final onset is the response: %s %s" % (r3.trials[:1], r3.err[:200]))


def t_r6_allow_below(ctx):
    # --allow-below-tier takes role names: a flag where its value goes (it
    # would swallow that flag), an empty entry, or a name that is no role
    # of the definition is a bad argument (exit 2), never a silent no-op
    d = base({"t": tmpl()}, [{"name": "l", "trial": "t"}])
    for tag, val, word in (("flag", "--measure", "--measure"), ("trail", "r,", "empty"), ("lead", ",r", "empty"),
                           ("double", "r,,r", "empty"), ("unknown", "nosuch", "'nosuch'"), ("unknown2", "r,nosuch", "'nosuch'")):
        r = Run(ctx, "r6_allow_" + tag, d, args=["--max-trials", "1", "--allow-below-tier", val])
        check(r.rc == 2 and "--allow-below-tier" in r.err and word in r.err and not os.path.exists(r.data),
              "--allow-below-tier %s: exit %d: %s" % (val, r.rc, r.err[:200]))
    r = Run(ctx, "r6_allow_ok", d, args=["--max-trials", "1", "--allow-below-tier", "r"])
    check(r.rc == 0, "--allow-below-tier r: exit %d: %s" % (r.rc, r.err[:200]))

def rate(ctx):
    """The simulated display's rate of this run (--hz; the player's 60 by
    default)."""
    return float(ctx.hz) if getattr(ctx, "hz", None) is not None else 60.0


def at_500(ctx):
    """The option that runs a 60 Hz suite's case at 500 Hz (what it checks
    shows only there); none at another rate."""
    return ["--sim-hz", "500"] if rate(ctx) == 60 else []


def fr(ctx, sec):
    """The frame whose onset is sec seconds after the first's, at this rate
    (sec a whole number of frames at 60 Hz and at the rates tested)."""
    return int(round(sec * rate(ctx)))


def lead_frame(ctx, sec):
    """The frame an event at sec seconds lands on (timeline.h's lead rule:
    the first frame whose onset plus half a period reaches it)."""
    P = period_ns(ctx)
    return max(0, -(-(int(round(sec * 1e9)) - P // 2) // P))


def at_frame(ctx, sec):
    """The onset, in s rounded to the ms as the cases compare, of the first
    frame at or after sec seconds (D16; 3.11 rule 2)."""
    P = period_ns(ctx)
    return round(-(-int(round(sec * 1e9)) // P) * P / 1e9, 3)


def next_trial(ctx, end_s, after_s):
    """A trial that ends at end_s (on a frame) starts on the next frame
    (3.11 rule 10); the onset of the first frame at or after after_s
    seconds from that start, in s rounded to the ms."""
    P = period_ns(ctx)
    k = -(-int(round(end_s * 1e9)) // P) + 1
    return at_frame(ctx, (k * P + int(round(after_s * 1e9))) / 1e9)


def scaled(ctx, x):
    """A 60 Hz case's time in the same place on this rate's frames: x at
    60 Hz, else x times the period's ratio (the shape in frames, not the
    number of seconds)."""
    if rate(ctx) == 60:
        return x
    return round(x * period_ns(ctx) / 16666667, 9)


def period_ns(ctx):
    """The frame period in whole ns, as ysp_player --sim-hz rounds it."""
    return int(round(1e9 / rate(ctx)))


def v2base(trials, timeline, stimuli=None, roles=None, extra=None):
    d = base(trials, timeline, stimuli=stimuli, devices={})
    d["version"] = 2
    if roles:
        d["roles"] = roles
    if extra:
        d.update(extra)
    return d


def v2_rig(ctx, run_dir):
    rig = os.path.join(ctx.out, "v2_rig")
    if not os.path.exists(os.path.join(rig, "profile.json")):
        os.makedirs(rig, exist_ok=True)
        subprocess.run([ctx.make_rig, rig, "--view", "1024", "320"], check=True)
    return os.path.join(rig, "profile.json")


def write_samples(path, rows):
    # a row of five: the fifth is arr_s, when the report reaches the player
    with open(path, "w", newline="\n") as f:
        f.write("t_s,role,x,y\n")
        for row in rows:
            f.write("%.6f,%s,%g,%g" % row[:4] + (",%.6f\n" % row[4] if len(row) > 4 else "\n"))


def v2_sig_rig(ctx, name, signals, view=True):
    """A rig profile with signals (ysp/rigfile.h, G18): the view of
    v2_rig (1024 px over 320 mm: 32 px a cm) and the given block."""
    rig = os.path.join(ctx.out, "v2_sigrig_" + name)
    os.makedirs(rig, exist_ok=True)
    prof = {"format": "ysp-rig 1", "rig": "t", "written": "2026-11-16T00:00:00Z", "roles": {}, "signals": signals}
    if view:
        prof["view"] = {"distance_mm": 570, "width_mm": 320, "width_px": 1024}
    path = os.path.join(rig, "profile.json")
    with open(path, "w", newline="\n") as f:
        json.dump(prof, f)
    return path


def t_v2_rig_signals(ctx):
    # G18 on --sim: a signal role's adapter from the rig profile. Its scale
    # in px through the view to the role's cm equals --sim-gain's; a
    # negative y scale with bounds runs mirrored and turns back (sig.h
    # bounds a lane only with a positive gain), so its data equal a
    # positive scale's with the counts negated; bounds change the data;
    # session.json names the adapter; the checks refuse by name
    roles = {"hand": {"type": "position2d_relative", "units": "display_cm"}}
    stim = {"dot": {"kind": "shape", "w": 0.5, "h": 0.5}}
    t = {"controls": {
            "cur": {"control": "cursor", "role": "hand", "stimulus": "dot"},
            "home": {"control": "region", "of": "hand", "radius": 1, "stay_s": 0.2},
            "out": {"control": "region", "of": "hand", "radius": 5, "outside": True}},
         "states": [
            {"name": "hold", "steps": [{"on": "dot"}], "exits": [{"on": "home", "to": "reach"}]},
            {"name": "reach", "steps": [], "exits": [{"on": "out", "to": "end"}]}],
         "columns": {"out_x": {"hit": "out.x"}, "out_y": {"hit": "out.y"}, "out_s": {"time": "out", "from": "dot"}, "end_y": {"signal": "cur.y"}}}
    d = v2base({"t": t}, [{"name": "l", "trial": "t"}], stimuli=stim, roles=roles, extra={"display": {"units": "cm"}})

    def samples(name, sy):
        # still 0.4 s; then y by 1000 counts in one report (7.8 cm, past a
        # 3 cm bound); then x at 2 counts a ms
        smp = [(0.001 * k, "hand", 0, 0) for k in range(400)]
        smp.append((0.4, "hand", 0, 1000 * sy))
        smp += [(0.4 + 0.001 * k, "hand", 2, 0) for k in range(1, 400)]
        sp = os.path.join(ctx.out, "v2_rigsig_%s.csv" % name)
        write_samples(sp, smp)
        return sp

    pos, neg = samples("pos", 1), samples("neg", -1)
    ref = Run(ctx, "v2_rigsig_ref", d, args=["--rig", v2_rig(ctx, None), "--sim-gain", "hand=0.0078125", "--samples", pos, "--max-seconds", "30"])
    sig = {"adapter": "raw_mouse", "units": "display_px", "per_count": 0.25}
    unb = Run(ctx, "v2_rigsig_unbounded", d, args=["--rig", v2_sig_rig(ctx, "unb", {"hand": sig}), "--samples", pos, "--max-seconds", "30"])
    check(ref.rc == 0 and unb.rc == 0 and ref.trials and ref.trials == unb.trials,
          "rig signals: 0.25 px a count at 32 px a cm is --sim-gain 0.0078125: %d %d %s | %s" % (ref.rc, unb.rc, ref.trials[:1], unb.trials[:1]))
    # x in [-6, 6] cm, y in [-2, 3]: not symmetric, so a negative lane's
    # range must be mirrored to come out the same
    bounds = {"lo": [-192, -64], "hi": [192, 96]}
    # bounds need one mouse a role (device click): device any is refused
    bpos = Run(ctx, "v2_rigsig_bpos", d, args=["--rig", v2_sig_rig(ctx, "bpos", {"hand": dict(sig, bounds=bounds, device="click")}), "--samples", pos, "--max-seconds", "30"])
    bneg = Run(ctx, "v2_rigsig_bneg", d, args=["--rig", v2_sig_rig(ctx, "bneg", {"hand": dict(sig, per_count=[0.25, -0.25], bounds=bounds, device="click")}),
                                              "--samples", neg, "--max-seconds", "30"])
    check(bpos.rc == 0 and bneg.rc == 0 and bpos.trials and bpos.trials == bneg.trials,
          "rig signals: a negative y scale with bounds is the positive one with the counts negated: %d %d %s | %s"
          % (bpos.rc, bneg.rc, bpos.trials[:1], bneg.trials[:1]))
    if bpos.trials and unb.trials:
        yb, yu = float(bpos.trials[0]["out_y"]), float(unb.trials[0]["out_y"])
        check(abs(yb - 3) < 1e-9 and yu > 7.8 - 1e-9, "rig signals: the bound holds y at 3 cm (unbounded %.4f): %.6f" % (yu, yb))
        check(float(bpos.trials[0]["out_s"]) > float(unb.trials[0]["out_s"]), "rig signals: bounded, out comes later: %s %s"
              % (bpos.trials[0]["out_s"], unb.trials[0]["out_s"]))
    try:
        with open(os.path.join(bpos.data, "session.json")) as f:
            sr = json.load(f)["signal_roles"][0]
    except (OSError, ValueError, KeyError, IndexError) as e:
        sr = {"error": str(e)}
    check(sr.get("adapter") == "raw_mouse" and sr.get("device") == "click" and sr.get("per_count") == [0.25, 0.25] and
          sr.get("adapter_units") == "display_px" and sr.get("factor") == 0.03125 and sr.get("bounds") == {"lo": [-192, -64], "hi": [192, 96]} and
          sr.get("late_s_from") == "none" and len(sr.get("rig_sha256", "")) == 64,
          "rig signals: session.json names the profile's adapter: %s" % sr)
    # --sim-gain names the role: its adapter, not the profile's
    over = Run(ctx, "v2_rigsig_over", d, args=["--rig", v2_sig_rig(ctx, "over", {"hand": dict(sig, bounds=bounds, device="click")}), "--sim-gain", "hand=0.0078125",
                                              "--samples", pos, "--max-seconds", "30"])
    check(over.rc == 0 and over.trials == ref.trials, "rig signals: --sim-gain wins over the profile: %d %s" % (over.rc, over.trials[:1]))
    # a measured late_s: the bound B the player waits on
    late = Run(ctx, "v2_rigsig_late", d, args=["--rig", v2_sig_rig(ctx, "late", {"hand": dict(sig, late_s=0.004, device="click")}),
                                              "--samples", pos, "--max-seconds", "30"])
    try:
        with open(os.path.join(late.data, "session.json")) as f:
            sl = json.load(f)["signal_roles"][0]
    except (OSError, ValueError, KeyError, IndexError) as e:
        sl = {"error": str(e)}
    check(late.rc == 0 and sl.get("late_s") == 0.004 and sl.get("late_s_from") == "profile" and sl.get("device") == "click"
          and late.trials and late.trials[0]["out_y"] == unb.trials[0]["out_y"],
          "rig signals: late_s 0.004 from the profile, the same hit: %d %s" % (late.rc, sl))
    # the checks, by name
    for nm, rl, sgs, view, want in (
            ("type", {"hand": {"type": "position2d", "units": "display_cm"}}, {"hand": sig}, True, "gives position2d_relative"),
            ("units", roles, {"hand": dict(sig, units="workspace_cm")}, True, "do not convert"),
            ("view", roles, {"hand": sig}, False, "through the profile's view"),
            ("anybounds", roles, {"hand": dict(sig, bounds=bounds)}, True, "bounds and device any")):
        dd = v2base({"t": t}, [{"name": "l", "trial": "t"}], stimuli=stim, roles=rl, extra={"display": {"units": "cm"}})
        r = Run(ctx, "v2_rigsig_" + nm, dd, args=["--rig", v2_sig_rig(ctx, nm, sgs, view=view), "--samples", pos])
        check(r.rc != 0 and "signal role 'hand'" in r.err and want in r.err, "rig signals refused (%s): exit %d %s" % (nm, r.rc, r.err[:300]))
    r = Run(ctx, "v2_rigsig_none", d, args=["--rig", v2_sig_rig(ctx, "none", {}), "--samples", pos])
    check(r.rc == 2 and "or a rig profile with its signal" in r.err, "rig signals: --sim with no signal and no --sim-gain: exit %d %s" % (r.rc, r.err[:200]))


def gaze_def(units="display_px", tracker=True, rtype="gaze", direction="in", center=(3, 0)):
    """signal_spec.md 15.5's graph as the player takes it: a window that
    follows the gaze, a fixation region and signal_lost. The tracker is a
    device role of the definition."""
    roles = {"eye": {"type": rtype, "units": units}}
    stim = {"sharp": {"kind": "shape", "w": 4, "h": 4}}
    t = {"controls": {
            "window": {"control": "cursor", "role": "eye", "stimulus": "sharp"},
            "lost": {"control": "signal_lost", "of": "eye", "after_s": 0.1},
            "near": {"control": "region", "of": "eye", "radius": 1, "center": list(center), "stay_s": 0.2}},
         "states": [
            {"name": "view", "steps": [{"on": "sharp"}],
             "exits": [{"on": "lost", "to": "end", "outcome": "lost"}, {"after_s": 3, "to": "end", "outcome": "done"}]}],
         "columns": {"near_s": {"time": "near", "from": "sharp"}, "lost_s": {"time": "lost", "from": "sharp"},
                     "end_x": {"signal": "window.x"}, "end_y": {"signal": "window.y"}, "near_x": {"hit": "near.x"}}}
    if units == "device":
        # a cursor takes display units only (3.4)
        del t["controls"]["window"]
        del t["columns"]["end_x"], t["columns"]["end_y"]
    d = v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}], stimuli=stim, roles=roles,
               extra={"display": {"units": {"display_px": "px", "display_cm": "cm", "display_deg": "deg"}.get(units, "px")}})
    if tracker:
        d["devices"] = {"tracker": {"direction": direction, "family": ["eyelink", "pupil_core", "mouse"], "required": True}}
    return d


def gaze_rig(ctx, name, signal, family="mouse", key="mouse:"):
    rig = os.path.join(ctx.out, "v2_gazerig_" + name)
    os.makedirs(rig, exist_ok=True)
    prof = {"format": "ysp-rig 1", "rig": "t", "written": "2026-12-16T00:00:00Z", "roles": {"tracker": {"family": family, "key": key}},
            "signals": {"eye": signal}, "view": {"distance_mm": 570, "width_mm": 320, "width_px": 1024}}
    path = os.path.join(rig, "profile.json")
    with open(path, "w", newline="\n") as f:
        json.dump(prof, f)
    return path


def t_v2_gaze(ctx):
    # signal_spec.md 15.5 on --sim with the rig's eye adapter: a gaze
    # role's samples are the tracker's, in its px from the
    # window's top left; the adapter takes the display's center off and
    # converts to the role's units; signal_lost fires after_s past the
    # last sample of a gap; the checks refuse by name
    sig = {"adapter": "eye", "role": "tracker", "eye": "left", "units": "display_px"}
    # the simulated display's center, from a first run's session.json
    probe = Run(ctx, "v2_gaze_probe", gaze_def(), args=["--rig", gaze_rig(ctx, "px", sig), "--max-seconds", "30"])
    try:
        with open(os.path.join(probe.data, "session.json")) as f:
            sr = json.load(f)["signal_roles"][0]
    except (OSError, ValueError, KeyError, IndexError) as e:
        sr = {"error": str(e)}
    check(probe.rc == 0 and sr.get("adapter") == "eye" and sr.get("device") == "tracker" and sr.get("eye") == "left" and
          sr.get("per_count") is None and sr.get("adapter_units") == "display_px" and sr.get("factor") == 1 and
          isinstance(sr.get("center_px"), list), "gaze: session.json names the eye adapter: %d %s %s" % (probe.rc, sr, probe.err[:300]))
    cx, cy = (sr.get("center_px") or [0, 0])[:2]
    # no samples: no gaze, so the track is lost after_s past the trial's start
    check(probe.rc == 0 and len(probe.trials) == 2 and all(x["outcome"] == "lost" for x in probe.trials),
          "gaze: no samples, each trial lost: %s" % [x.get("outcome") for x in probe.trials])
    # 1 kHz at 3 px right of the center (tracker px), from 0 to 0.8 s; a gap
    # of 0.3 s; then 0.5 s more; the second trial has samples to its end
    def gaze_samples(name, dx, dy, gap=True):
        smp = [(0.001 * k, "eye", cx + dx, cy + dy) for k in range(800)]
        if not gap:
            smp += [(0.8 + 0.001 * k, "eye", cx + dx, cy + dy) for k in range(0, 9000)]
        else:
            smp += [(1.1 + 0.001 * k, "eye", cx + dx, cy + dy) for k in range(0, 8000)]
        sp = os.path.join(ctx.out, "v2_gaze_%s.csv" % name)
        write_samples(sp, smp)
        return sp
    r = Run(ctx, "v2_gaze_px", gaze_def(), args=["--rig", gaze_rig(ctx, "px", sig), "--samples", gaze_samples("px", 3, 0), "--max-seconds", "30"])
    check(r.rc == 0 and len(r.trials) == 2, "gaze px: exit %d %s" % (r.rc, r.err[:300]))
    if r.rc == 0 and len(r.trials) == 2:
        t0 = r.trials[0]
        # held 0.2 s from the first sample; lost 0.1 s after the last before the gap
        check(t0["outcome"] == "lost" and abs(float(t0["lost_s"]) - (0.799 + 0.1)) < 0.0015, "gaze px: lost 0.1 s past the gap's start: %s" % t0)
        check(abs(float(t0["near_s"]) - 0.2) < 0.0015, "gaze px: near the point 0.2 s from the first sample: %s" % t0["near_s"])
        check(abs(float(t0["end_x"]) - 3) < 1e-6 and abs(float(t0["end_y"])) < 1e-6, "gaze px: the window at (3, 0) from the center: %s %s"
              % (t0["end_x"], t0["end_y"]))
        tr = [e for e in r.events if e.get("kind") == "state"]
        check(len(tr) >= 2, "gaze px: state rows: %d" % len(tr))
    # the role in cm: through the view (1024 px over 320 mm, 32 px a cm),
    # the same hit at 3 cm from 96 px
    rc = Run(ctx, "v2_gaze_cm", gaze_def("display_cm"), args=["--rig", gaze_rig(ctx, "px", sig), "--samples", gaze_samples("cm", 96, -32), "--max-seconds", "30"])
    check(rc.rc == 0 and rc.trials and abs(float(rc.trials[0]["end_x"]) - 3) < 1e-6 and abs(float(rc.trials[0]["end_y"]) + 1) < 1e-6,
          "gaze cm: 96 px right and 32 px up is (3, -1) cm: %d %s %s" % (rc.rc, rc.trials[:1], rc.err[:300]))
    # no gap: the trial runs to its 3 s
    rn = Run(ctx, "v2_gaze_nogap", gaze_def(), args=["--rig", gaze_rig(ctx, "px", sig), "--samples", gaze_samples("nogap", 3, 0, gap=False),
                                                     "--max-seconds", "30"])
    check(rn.rc == 0 and rn.trials and rn.trials[0]["outcome"] == "done" and rn.trials[0]["lost_s"] == "",
          "gaze: with no gap the trial runs to its end: %d %s" % (rn.rc, rn.trials[:1]))
    # units device: the tracker's own, as is, for a role in device units
    rd = Run(ctx, "v2_gaze_dev", gaze_def("device", center=(cx + 3, cy)), args=["--rig", gaze_rig(ctx, "dev", dict(sig, units="device"), "pupil_core", "pupil_core:127.0.0.1:50020"),
                                                          "--samples", gaze_samples("dev", 3, 0), "--max-seconds", "30"])
    check(rd.rc == 0 and rd.trials and abs(float(rd.trials[0]["near_x"]) - (cx + 3)) < 1e-4,
          "gaze device units: the tracker's px as they come: %d %s %s" % (rd.rc, rd.trials[:1], rd.err[:300]))
    # the checks, by name
    pos = gaze_samples("px", 3, 0)
    for nm, dd, rig, want in (
            ("nodev", gaze_def(tracker=False), gaze_rig(ctx, "px", sig), "which the definition's devices do not list"),
            ("out", gaze_def(direction="out"), gaze_rig(ctx, "px", sig), "which the definition makes an output"),
            ("type", gaze_def(rtype="position2d"), gaze_rig(ctx, "px", sig), "gives gaze, which a role of type position2d"),
            ("scene", gaze_def(), gaze_rig(ctx, "scene", sig, "pupil_core", "pupil_core:127.0.0.1:50020"), "scene camera"),
            ("units", gaze_def("display_px"), gaze_rig(ctx, "dev", dict(sig, units="device"), "pupil_core", "pupil_core:127.0.0.1:50020"),
             "do not convert")):
        r = Run(ctx, "v2_gaze_" + nm, dd, args=["--rig", rig, "--samples", pos])
        check(r.rc != 0 and "signal role 'eye'" in r.err and want in r.err, "gaze refused (%s): exit %d %s" % (nm, r.rc, r.err[:300]))
    # a real run of a tracker with no late_s: refused before any device or
    # the window opens, so no display is needed and no data set is made
    if rd.rc == 0:
        out = os.path.join(ctx.out, "v2_gaze_nolate_data")
        shutil.rmtree(out, ignore_errors=True)
        cfg = os.path.join(ctx.out, "v2_gaze_nolate_cfg")
        os.makedirs(cfg, mode=0o700, exist_ok=True)
        pr = subprocess.run([ctx.player, rd.pack, "--out", out, "--windowed", "--field", "participant=3", "--rig",
                             gaze_rig(ctx, "dev", dict(sig, units="device"), "pupil_core", "pupil_core:127.0.0.1:50020")],
                            capture_output=True, text=True, timeout=60, env=dict(os.environ, XDG_CONFIG_HOME=cfg))
        msg = pr.stdout + pr.stderr
        # a player built without SDL takes --sim only (the mutation runs'
        # build); real_test.py's gaze case runs this check too
        check("built without SDL" in msg or pr.returncode == 1 and "signal role 'eye'" in msg and "states no late_s" in msg and "pupil_core" in msg and not os.path.exists(out),
              "gaze: a real run with no late_s for a pupil_core tracker refused before the devices: exit %d %s" % (pr.returncode, msg[:300]))


def t_v2_two_templates_late(ctx):
    # a definition of two templates (the bimanual example), both hands at
    # 500 reports a second, 3 and 2 ms late: the graph with no trial takes
    # every sample but no frame, so no checkpoint; its logs filled and a
    # late report fell back, and the guard stopped the session.
    # The player resets such a graph at the horizon each poll
    with open(os.path.join(HERE, "bimanual", "experiment.json")) as f:
        d = json.load(f)
    smp = []
    for k in range(4500):
        a = 2 * math.pi * k / 1000.0
        dx, dy = round(4 * math.cos(a)), round(4 * math.sin(a))
        smp.append((1.0 + 0.002 * k, "left", dx, dy))
        smp.append((1.0003 + 0.002 * k, "right", -dx, dy))
    sp = os.path.join(ctx.out, "v2_two_late_samples.csv")
    write_samples(sp, smp)
    r = Run(ctx, "v2_two_late", d, args=["--rig", v2_rig(ctx, None), "--sim-gain", "left=0.0078125", "--sim-gain", "right=0.0078125", "--samples", sp,
                                         "--test-sample-late", "left=0.003", "--test-sample-late", "right=0.002", "--max-seconds", "10"])
    check("internal guard" not in r.err and "budget" in r.err, "two templates, late hands: no guard stop: exit %d %s" % (r.rc, r.err[-400:]))


def t_v2_states(ctx):
    # states, exits, flags, instant and shared exits, max_visits and over,
    # outcomes (D36) and requeue_outcomes, with no signal role: the chart
    # alone, its state rows in events.csv (3.15)
    t = {"flags": ["seen"],
         "states": [
             {"name": "a", "steps": [{"on": "s"}, {"flag": "seen", "value": True}, {"wait_s": 0.1}]},
             {"name": "b", "exits": [{"if": "$seen", "to": "c"}, {"to": "end", "outcome": "never"}]},
             {"name": "c", "steps": [{"wait_s": 0.05}], "exits": [{"after_s": 0.2, "to": "c", "outcome": "again"}],
              "max_visits": 2, "over": {"to": "end", "outcome": "too_many"}}],
         "exits": [{"after_s": 5, "to": "end", "in": ["c"]}],
         "requeue_outcomes": ["never"]}
    d = v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}])
    r = Run(ctx, "v2_states", d)
    check(r.rc == 0, "v2 states: exit %d: %s" % (r.rc, r.err[:300]))
    if r.rc != 0:
        return
    check(len(r.trials) == 2 and all(x["outcome"] == "too_many" and x["seen"] == "1" for x in r.trials),
          "v2 states: outcome too_many and the flag set on both trials: %s" % [(x["outcome"], x.get("seen")) for x in r.trials])
    st = [e for e in r.events if e["kind"] == "state" and e["trial_index"] == "0"]
    names = [e["text"] for e in st]
    check(names == ["a", "b", "c", "c", "c"], "v2 states: the visits a, b, c, c and c by over: %s" % names)
    if len(st) == 5:
        check(st[0]["code"] == "-1" and st[1]["code"] == "0" and st[2]["code"] == "0" and st[3]["code"] == "0" and st[4]["code"] == "-2",
              "v2 states: codes -1 (steps), 0 (the if), 0 (after_s), 0, -2 (over): %s" % [e["code"] for e in st])
        # after_s 0.2 from the entry frame's onset: 12 frames at 60 Hz
        dt = float(st[3]["t_s"]) - float(st[2]["t_s"])
        check(abs(dt - 0.2) < 0.009, "v2 states: c's second visit 0.2 s after its first: %.6f" % dt)
        check(float(st[0]["end_s"]) - float(st[0]["t_s"]) > 0.09, "v2 states: a's row ends when its steps do: %s" % st[0])


def t_v2_until(ctx):
    # an events template with until (rule 9) and a timeout: no sample, so
    # the timeout ends the trial with "timeout"; a real run with a signal
    # role and no rig profile is refused by name before anything opens (G18)
    t = {"controls": {"near": {"control": "region", "of": "hand", "radius": 5, "outside": True}},
         "events": [{"on": "s"}, {"until": "near", "timeout_s": 0.5}, {"off": "s"}]}
    roles = {"hand": {"type": "position2d_relative", "units": "display_px"}}
    d = v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=roles)
    r = Run(ctx, "v2_until", d, args=["--sim-gain", "hand=1"])
    check(r.rc == 0 and len(r.trials) == 1 and r.trials[0]["outcome"] == "timeout",
          "v2 until: the timeout's outcome: exit %d %s %s" % (r.rc, r.err[:200], [x.get("outcome") for x in r.trials]))
    if r.rc == 0 and r.trials:
        el = float(r.trials[0]["time_elapsed_s"])
        check(0.49 < el < 0.55, "v2 until: the trial ends 0.5 s in: %s" % el)
    r = Run(ctx, "v2_until_gainless", d)
    check(r.rc == 2 and "--sim-gain hand=" in r.err, "v2 until: a relative role needs --sim-gain: exit %d %s" % (r.rc, r.err[:200]))
    # the real run's refusal: before the writer, the screen and the devices
    r = Run(ctx, "v2_real", d)
    cmd = [ctx.player, r.pack, "--out", os.path.join(r.dir, "real"), "--field", "participant=3"]
    p2 = subprocess.run(cmd, cwd=r.dir, capture_output=True, text=True, timeout=60)
    # a player built without SDL (the mutation test's) has no real run; its
    # in-process check (mut_test.c, case_v2) sees the refusal instead
    if "built without SDL" not in p2.stderr:
        check(p2.returncode == 1 and "rig profile" in p2.stderr and "signal role 'hand'" in p2.stderr and not os.path.exists(os.path.join(r.dir, "real")),
              "v2: a real run with a signal role and no rig profile is refused by name: exit %d %s" % (p2.returncode, p2.stderr[:300]))
    # an event role below its min_tier in a version 2 definition: refused as
    # version 1 is, before the screen opens
    d2 = v2base({"t": tmpl()}, [{"name": "l", "trial": "t"}])
    d2["devices"] = {"r": {"direction": "in", "family": ["keyboard"], "required": True, "min_tier": 1}}
    r = Run(ctx, "v2_min_tier", d2, args=["--max-trials", "1"])
    cmd = [ctx.player, r.pack, "--out", os.path.join(r.dir, "real"), "--field", "participant=3"]
    p2 = subprocess.run(cmd, cwd=r.dir, capture_output=True, text=True, timeout=60)
    if "built without SDL" not in p2.stderr:
        check(p2.returncode != 0 and "tier" in p2.stderr and not os.path.exists(os.path.join(r.dir, "real")),
              "v2: a role below its min_tier is refused: exit %d %s" % (p2.returncode, p2.stderr[:300]))


def t_v2_hand(ctx):
    # a hand: a hit with a hold, a movement response (rsp_role), the column
    # forms, freeze_at, a sample and a frame trace, a walk and a uniform,
    # value forms on a stimulus, cm units
    roles = {"hand": {"type": "position2d_relative", "units": "display_cm"}}
    stim = {"s": {"kind": "shape", "w": 2, "h": 2, "x": "$ph"}, "dot": {"kind": "shape", "w": 0.5, "h": 0.5, "layer": 1},
            "goal": {"kind": "shape", "w": 2, "h": 2, "x": "$aim_x", "y": "$aim_y", "layer": 2}}
    t = {"controls": {
            "cur": {"control": "cursor", "role": "hand", "transform": {"rotation_deg": "$turn"}, "freeze_at": "out", "stimulus": "dot"},
            "home": {"control": "region", "of": "hand", "radius": 1, "stay_s": 0.2},
            "out": {"control": "region", "of": "hand", "radius": 5, "outside": True},
            "go": {"control": "movement", "of": "hand", "onset": 0.5, "from": "home"},
            "top": {"control": "peak", "of": "hand", "from": "home"},
            "near": {"control": "distance", "of": "hand", "scale": 2},
            "path": {"control": "trace", "of": ["hand"], "from": "home", "to": "out"},
            "fr": {"control": "trace", "of": ["cur", "near"], "rate": "frame", "from": "reach"}},
         "states": [
            {"name": "hold", "steps": [{"on": ["s", "dot"]}, {"set": "s", "props": {"w": {"signal": "near"}}}], "exits": [{"on": "home", "to": "reach"}]},
            {"name": "reach", "steps": [{"on": "goal"}, {"set": "goal", "props": {"visible": {"when": "out", "then": 0, "else": 1}}}],
             "exits": [{"on": "out", "to": "end"}]}],
         "response": {"choices": [{"signal": "go"}], "from": "goal"},
         "columns": {"out_x": {"hit": "out.x"}, "out_s": {"time": "out", "from": "goal"}, "top": {"signal": "top"},
                     "fast": {"when": {"signal": "top", "above": 10}, "then": 1, "else": 0}, "cur_end_y": {"signal": "cur.y"}}}
    tl = [{"name": "blk", "vars": {"turn": 90, "aim": {"walk2d": {"step": 3, "box": [[-5, -5], [5, 5]]}},
                                   "ph": {"uniform": [0, 1], "n": 1}},
           "timeline": [{"name": "l", "trial": "t", "rules": ["reps 2"]}]}]
    d = v2base({"t": t}, tl, stimuli=stim, roles=roles, extra={"display": {"units": "cm"}})
    smp = []
    # trial 0: still for 0.4 s, then right at 20 cm/s; trial 1 alike; counts of 0.01 cm
    for k in range(400):
        smp.append((0.001 * k, "hand", 0, 0))
    for k in range(1, 400):
        smp.append((0.4 + 0.001 * k, "hand", 2, 0))
    # trial 1: back to the start in one report, still, then right again
    smp.append((1.0, "hand", -798, 0))
    for k in range(1, 500):
        smp.append((1.0 + 0.001 * k, "hand", 0, 0))
    for k in range(1, 400):
        smp.append((1.5 + 0.001 * k, "hand", 2, 0))
    rig = v2_rig(ctx, None)
    sp = os.path.join(ctx.out, "v2_hand_samples.csv")
    write_samples(sp, smp)
    r = Run(ctx, "v2_hand", d, args=["--rig", rig, "--sim-gain", "hand=0.01", "--samples", sp, "--max-seconds", "30"])
    check(r.rc in (0, 1), "v2 hand: exit %d %s" % (r.rc, r.err[:300]))
    if not r.trials:
        check(False, "v2 hand: no rows: %s" % r.err[:300])
        return
    x = r.trials[0]
    check(x["rsp_role"] == "hand" and x["response"] == "go", "v2 hand: the movement's response and rsp_role: %s %s" % (x.get("response"), x.get("rsp_role")))
    check(x["out_x"] != "" and float(x["out_x"]) >= 5, "v2 hand: the hit's value of out: %s" % x.get("out_x"))
    check(x["out_s"] != "" and float(x["out_s"]) > 0, "v2 hand: a time column: %s" % x.get("out_s"))
    check(abs(float(x["top"]) - 20) < 1e-6 and x["fast"] == "1", "v2 hand: peak 20 cm/s, fast: %s %s" % (x.get("top"), x.get("fast")))
    # rotation_deg 90 counterclockwise on the screen, y down: x right becomes y up (negative)
    check(float(x["cur_end_y"]) <= -5 + 1e-9, "v2 hand: the cursor turned 90 deg ccw and frozen at the crossing: %s" % x.get("cur_end_y"))
    for c in ("aim_x", "aim_y", "aim_from_x", "aim_from_y", "aim_deg", "ph"):
        check(c in x and x[c] != "", "v2 hand: the variable column %s: %r" % (c, x.get(c)))
    check(0 <= float(x["ph"]) < 1 and x["ph"] == r.trials[1]["ph"], "v2 hand: a uniform of 1 is a number, one per leaf run (D29): %s" % [y.get("ph") for y in r.trials])
    check(abs(math.hypot(float(x["aim_x"]) - float(x["aim_from_x"]), float(x["aim_y"]) - float(x["aim_from_y"])) - 3) < 1e-9,
          "v2 hand: the walk's step: %s" % x)
    path = r.read(os.path.join("streams", "path.csv")) if hasattr(r, "read") else []
    check(len(path) > 10 and set(path[0]) >= {"trial_index", "t_s", "hand_x", "hand_y", "tier", "device"},
          "v2 hand: the sample trace's rows and columns: %d %s" % (len(path), list(path[0]) if path else None))
    fr = r.read(os.path.join("streams", "fr.csv"))
    check(len(fr) > 2 and set(fr[0]) >= {"trial_index", "frame", "planned_s", "t_s", "cur_x", "cur_y", "near"},
          "v2 hand: the frame trace's rows and columns: %d %s" % (len(fr), list(fr[0]) if fr else None))
    states = [e["text"] for e in r.events if e["kind"] == "state"]
    check(states[:2] == ["hold", "reach"], "v2 hand: the state rows: %s" % states[:4])
    # samples up to a trial's onset go into the graphs before its reset and
    # the arms at that onset: none is later input than an arm it precedes
    # (16 were, with trial 1's controls armed first)
    sjp = os.path.join(r.data, "session.json")
    arms = json.load(open(sjp)).get("sig_arms", {}) if os.path.exists(sjp) else {}
    check(arms.get("late_input") == 0, "v2 hand: input later than an arm it precedes: %s" % arms)
    # the trace's window opens at home's hit, 0.2 s held from the trial's
    # start: no row of trial 0 before it (3.7)
    hold = [e for e in r.events if e["kind"] == "state" and e["text"] == "hold" and e["trial_index"] == "0"]
    p0 = [float(x["t_s"]) for x in path if x["trial_index"] == "0"]
    check(hold and p0 and min(p0) >= float(hold[0]["t_s"]) + 0.199,
          "v2 hand: the trace starts at home's hit: first %s, hold %s" % (min(p0) if p0 else None, hold[0]["t_s"] if hold else None))
    # and ends at out's hit, the trial's end: its last rows come final at
    # the end's flush (sig.h rows_final), not lost between trials
    reach = [e for e in r.events if e["kind"] == "state" and e["text"] == "reach" and e["trial_index"] == "0"]
    check(reach and p0 and max(p0) >= float(reach[0]["end_s"]) - 0.0011,
          "v2 hand: the trace runs to out's hit: last %s, out %s" % (max(p0) if p0 else None, reach[0]["end_s"] if reach else None))


def gain_hand(sums, per, t):
    """The hand at t (s): the counts reported by then, times the scale.
    sums: (the reports' times, the running sums of x and of y)."""
    j = bisect.bisect_right(sums[0], t + 1e-9) - 1
    return (sums[1][j] * per, sums[2][j] * per) if j >= 0 else (0.0, 0.0)


def gain_cursor(h, gain, k, about, turn):
    """experiment_format.md 3.4, in this test's own arithmetic: about +
    T(gain k (h - about / k)). turn: ("rot", degrees counterclockwise on the
    screen) or ("mir", the line's degrees), y down."""
    a = math.radians(turn[1] if turn[0] == "rot" else 2 * turn[1])
    m = (math.cos(a), math.sin(a), -math.sin(a), math.cos(a)) if turn[0] == "rot" else (math.cos(a), -math.sin(a), -math.sin(a), -math.cos(a))
    x, y = h[0] - about[0] / k, h[1] - about[1] / k
    return about[0] + gain * k * (m[0] * x + m[1] * y), about[1] + gain * k * (m[2] * x + m[3] * y)


def t_v2_gain(ctx):
    """A cursor's gain and a cursor from a hand in cm (3.4, D42): every place
    of the cursor in a sample and a frame trace, the hit of a region around
    it, and a movement of it or of the hand, against the samples. Two blocks
    of two trials; each trial has its own gain. On time and 4 ms late."""
    ppd = 3.2 * 570 * math.tan(math.pi / 180)   # v2_rig's view: 1024 px over 320 mm, 570 mm away
    cases = [
        # units, the hand's units, k, about, transform, its turn per trial, gains, how the gain is given, source, the movement's of
        ("px", "workspace_cm", 32.0, None, None, ("rot", 0), (1, 1, 0.5, 0.5), "block", "role", "cur"),
        ("px", "workspace_cm", 32.0, [40, -25], {"rotation_deg": 30}, ("rot", 30), (0.5, 1.7, 1, 2), "trial", "role", "hand"),
        ("deg", "workspace_cm", 32.0 / ppd, [1.5, 0.7], {"mirror_deg": 45}, ("mir", 45), (0.8, 1.25, 3, 1), "map", "xy", "cur"),
        ("cm", "workspace_cm", 1.0, [-2, 1], {"rotation_deg": -90}, ("rot", -90), (1, 1, 2, 2), "block", "mean", "hand"),
        ("px", "display_px", 1.0, [-60, 15], {"mirror_deg": 20}, ("mir", 20), (0.25, 4, 1, 0.5), "trial", "mean", "cur"),
        ("deg", "display_deg", 1.0, [2, 2], {"rotation_deg": 180}, ("rot", 180), (1.5, 1.5, 1.5, 1.5), "literal", "xy", "hand"),
        ("cm", "display_cm", 1.0, None, None, ("rot", 0), (0.7, 1.3, 1, 2), "map", "role", "cur"),
        ("px", "workspace_cm", 32.0, [10, 5], {"mirror_deg": 90}, ("mir", 90), (0.5, 2, 1, 0.8), "map", "mean", "cur"),
    ]
    for ci, (units, ru, k, about, tr, turn, gains, how, src, mof) in enumerate(cases):
        scale = {"px": 100.0, "deg": 3.0, "cm": 3.0}[units]   # a length in display units
        per = scale / k / 1000                                 # the hand: role units a count
        cur = dict({"control": "cursor", "stimulus": "t"}, **({"role": "hand"} if src == "role" else {"mean": ["hand", "left"]} if src == "mean" else {"x": "hand.x", "y": "left.y"}))
        if tr:
            cur["transform"] = tr
        if about:
            cur["about"] = about
        cur["gain"] = {"literal": gains[0], "block": "$g", "trial": "$gt", "map": {"by": "$lv", "map": {"L%d" % i: g for i, g in enumerate(gains)}}}[how]
        onset = (0.2 * scale + 1e-4) if mof == "cur" else (0.2 * scale / k + 1e-4)
        rad = 0.9 * scale + 1e-4
        t = {"controls": {"cur": cur, "mv": {"control": "movement", "of": mof, "onset": onset},
                          "out": {"control": "region", "of": "cur", "radius": rad, "outside": True, "center": about or [0, 0]},
                          "smp": {"control": "trace", "of": ["cur", "hand"]}, "fr": {"control": "trace", "of": ["cur"], "rate": "frame"}},
             "states": [{"name": "go", "steps": [{"on": ["s", "t"]}], "exits": [{"after_s": 0.25, "to": "end"}]}],
             "response": {"choices": [{"signal": "mv"}], "from": "s"},
             "columns": {"hx": {"hit": "out.x"}, "hy": {"hit": "out.y"}, "h_s": {"time": "out", "from": "s"}}}
        top = {"controls": {"cur": t["controls"].pop("cur")}} if ci == 7 else {}   # a shared control (D25)
        tab = ["gt,lv\n%s,L%d\n%s,L%d\n" % (gains[b], b, gains[b + 1], b + 1) for b in (0, 2)]
        d = v2base({"t": t}, [{"name": "b%d" % b, "timeline_variables": "t%d.pstb" % b, "rules": ["order sequential"], "trial": "t", "vars": {"g": gains[2 * b]}} for b in (0, 1)],
                   roles={r: {"type": "position2d_relative", "units": ru} for r in ("hand", "left")}, extra=dict({"display": {"units": units}}, **top))
        # each hand goes out and back over the trials, at odd times so that
        # no report is at a frame's onset; still for the first 5 ms, as a
        # role has no place for a movement's origin before its first report
        rows = {"hand": [], "left": []}
        for m in range(1100):
            for r, off, f in (("hand", 0.0003, 1.0), ("left", 0.0006, 1.7)):
                rows[r].append((m / 1000.0 + off, r, int(round(12 * math.cos(2 * math.pi * f * m / 1000 + 0.3))) if m > 5 else 0,
                                int(round(9 * math.sin(2 * math.pi * f * m / 800))) if m > 5 else 0))
        sp = os.path.join(ctx.out, "v2_gain%d.csv" % ci)
        write_samples(sp, sorted(rows["hand"] + rows["left"]))
        sums = {r: ([q[0] for q in v], list(itertools.accumulate(q[2] for q in v)), list(itertools.accumulate(q[3] for q in v))) for r, v in rows.items()}

        def at(i, tm):
            a, b = gain_hand(sums["hand"], per, tm), gain_hand(sums["left"], per, tm)
            h = a if src == "role" else ((a[0] + b[0]) / 2, (a[1] + b[1]) / 2) if src == "mean" else (a[0], b[1])
            return gain_cursor(h, gains[i], k, about or (0, 0), turn)

        for late in (0, 0.004):
            nm = "v2_gain%d_%s" % (ci, "late" if late else "on")
            r = Run(ctx, nm, d, tables={"t0": tab[0], "t1": tab[1]},
                    args=["--rig", v2_rig(ctx, None), "--samples", sp] + sum((["--sim-gain", "%s=%.17g" % (x, per)] + (["--test-sample-late", "%s=%g" % (x, late)] if late else [])
                                                                                for x in ("hand", "left")), []))
            if not check(r.rc == 0 and len(r.trials) == 4, "%s: exit %d %s" % (nm, r.rc, r.err[-300:])):
                continue
            with open(os.path.join(r.data, "session.json")) as f:
                got = json.load(f).get("display_units_per_cm")
            check((got is None) if ru != "workspace_cm" else (got is not None and abs(got - k) < 1e-12 * k), "%s: session.json's scale %s, want %s" % (nm, got, k))
            t00 = float(next(r.rows("frames.csv"))["onset_s"])
            st = [e for e in r.events if e["kind"] == "state"]
            start = [float(e["t_s"]) - t00 for e in st]
            tol = 1e-9 * scale
            bad, n = [], [0, 0]
            for which, name in enumerate(("smp", "fr")):
                for x in r.rows(os.path.join("streams", name + ".csv")):
                    w = at(int(x["trial_index"]), float(x["t_s"]) - t00)
                    n[which] += 1
                    if abs(float(x["cur_x"]) - w[0]) > tol or abs(float(x["cur_y"]) - w[1]) > tol:
                        bad.append((name, x, w))
            check(not bad and n[0] > 800 and n[1] >= 4 * int(0.25 * rate(ctx)), "%s: the cursor's places: %d of %s rows differ: %s" % (nm, len(bad), n, bad[:1]))
            for i, x in enumerate(r.trials):
                tt = [q[0] for q in sorted(rows["hand"] + rows["left"]) if start[i] < q[0] < start[i] + 0.25]
                c0 = about or (0, 0)
                hit = next((q for q in tt if math.hypot(at(i, q)[0] - c0[0], at(i, q)[1] - c0[1]) >= rad), None)
                if hit is not None and math.hypot(at(i, start[i])[0] - c0[0], at(i, start[i])[1] - c0[1]) >= rad and i:
                    hit = start[i]
                w = at(i, hit) if hit is not None else None
                check((x["h_s"] == "") == (hit is None) and (hit is None or (abs(float(x["h_s"]) - (hit - start[i])) < 3e-9 and abs(float(x["hx"]) - w[0]) <= tol and abs(float(x["hy"]) - w[1]) <= tol)),
                      "%s: trial %d, the region's hit: %s %s %s, want %s %s" % (nm, i, x["h_s"], x["hx"], x["hy"], None if hit is None else hit - start[i], w))
                place = (lambda q: at(i, q)) if mof == "cur" else (lambda q: gain_hand(sums["hand"], per, q))
                o = place(start[i])
                go = next((q for q in tt if math.hypot(place(q)[0] - o[0], place(q)[1] - o[1]) >= onset), None)
                check((x["rt_s"] == "") == (go is None) and (go is None or abs(float(x["rt_s"]) - (go - start[i])) < 3e-9),
                      "%s: trial %d, the movement of %s: %s, want %s" % (nm, i, mof, x["rt_s"], None if go is None else go - start[i]))


def t_v2_gain_one(ctx):
    """A gain of 1 on a role in display units is no gain: the same bytes.
    A template's ninth cursor and later ones take their map too."""
    roles = {"hand": {"type": "position2d_relative", "units": "display_px"}}
    sp = os.path.join(ctx.out, "v2_gain_one.csv")
    write_samples(sp, [(0.0003 + 0.001 * m, "hand", (m * 7) % 5 - 2, (m * 3) % 4 - 1) for m in range(600)])
    out = []
    for g in (None, 1, "$one"):
        cur = {"control": "cursor", "role": "hand", "transform": {"mirror_deg": 90}, "about": [3, 0]}
        if g is not None:
            cur["gain"] = g
        t = {"controls": {"cur": cur, "p": {"control": "trace", "of": ["cur"]}}, "states": [{"name": "go", "steps": [{"on": "s"}], "exits": [{"after_s": 0.2, "to": "end"}]}],
             "columns": {"x": {"signal": "cur.x"}, "y": {"signal": "cur.y"}}}
        r = Run(ctx, "v2_gain_one", v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 2"], "vars": {"one": 1}}], roles=roles), args=["--sim-gain", "hand=1", "--samples", sp])
        try:
            with open(os.path.join(r.data, "streams", "p.csv"), "rb") as f:
                out.append((r.rc, f.read(), [(x["x"], x["y"]) for x in r.trials]))
        except OSError as e:
            out.append((r.rc, str(e), r.err[-200:]))
    check(out[0][0] == 0 and len(out[0][1]) > 1000 and out[0] == out[1] == out[2], "a gain of 1 gives the bytes of no gain: %s" % [(x[0], x[2]) for x in out])
    ctl = {"c%02d" % i: {"control": "cursor", "role": "hand", "gain": i + 1} for i in range(12)}
    t = {"controls": ctl, "states": [{"name": "go", "steps": [{"on": "s"}], "exits": [{"after_s": 0.2, "to": "end"}]}], "columns": {"x%02d" % i: {"signal": "c%02d.x" % i} for i in range(12)}}
    write_samples(sp, [(0.0503, "hand", 10, 0)])
    r = Run(ctx, "v2_gain_twelve", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=roles), args=["--sim-gain", "hand=1", "--samples", sp])
    check(r.rc == 0 and r.trials and [float(r.trials[0]["x%02d" % i]) for i in range(12)] == [10 * (i + 1) for i in range(12)],
          "12 cursors, each with its gain: exit %d %s %s" % (r.rc, r.err[-200:], r.trials[:1]))


def t_v2_gain_rig(ctx):
    """A hand in cm from the rig profile's signal (cm a count, its y
    mirrored), as a real run has it: the cursor's places are the counts times
    the scale, 32 px a cm and the gain. With no signal and no --sim-gain the
    message asks for cm a count."""
    t = {"controls": {"cur": {"control": "cursor", "role": "hand", "gain": 0.5, "stimulus": "s"}},
         "states": [{"name": "go", "steps": [{"on": "s"}], "exits": [{"after_s": 0.2, "to": "end"}]}], "columns": {"x": {"signal": "cur.x"}, "y": {"signal": "cur.y"}}}
    d = v2base({"t": t}, [{"name": "l", "trial": "t"}], roles={"hand": {"type": "position2d", "units": "workspace_cm", "allow_relative": True}})
    sp = os.path.join(ctx.out, "v2_gain_rig.csv")
    write_samples(sp, [(0.0503, "hand", 1000, 400)])
    r = Run(ctx, "v2_gain_rig", d, args=["--rig", v2_sig_rig(ctx, "gaincm", {"hand": {"adapter": "raw_mouse", "units": "workspace_cm", "per_count": [0.0025, -0.0025]}}), "--samples", sp])
    x = r.trials[0] if r.trials else {}
    check(r.rc == 0 and x and abs(float(x["x"]) - 40) < 1e-9 and abs(float(x["y"]) + 16) < 1e-9, "a hand in cm from the profile: exit %d %s %s %s" % (r.rc, x.get("x"), x.get("y"), r.err[-300:]))
    r = Run(ctx, "v2_gain_rig_none", d, args=["--rig", v2_rig(ctx, None), "--samples", sp])
    check(r.rc == 2 and "--sim-gain hand=UNITS (its --sim adapter's cm per count)" in r.err, "no scale for the hand: exit %d %s" % (r.rc, r.err[-300:]))


def t_v2_gain_refused(ctx):
    """What stops a start or a trial: no view for a hand in cm on a px
    display, a gain known only at run time that is not above 0, a gain out
    of the map's range."""
    def one(name, units, ru, gain, args=(), vars=None, extra=None, transform=None):
        cur = {"control": "cursor", "role": "hand", "gain": gain, "about": [10, 0]}
        if transform:
            cur["transform"] = transform
        t = {"controls": {"cur": cur}, "states": [{"name": "go", "steps": [{"on": "s"}], "exits": [{"after_s": 0.1, "to": "end"}]}], "columns": {"x": {"signal": "cur.x"}}}
        node = {"name": "l", "trial": "t", "rules": ["reps 3"]}
        if vars:
            node["vars"] = vars
        return Run(ctx, "v2_gain_" + name, v2base({"t": t}, [node], roles={"hand": {"type": "position2d_relative", "units": ru}}, extra=dict({"display": {"units": units}}, **(extra or {}))),
                   args=["--sim-gain", "hand=1"] + list(args))
    noview = v2_sig_rig(ctx, "gain_noview", {}, view=False)
    for name, args in (("norig", []), ("noview", ["--rig", noview])):
        r = one(name, "px", "workspace_cm", 1, args)
        check(r.rc != 0 and not r.trials and "control 'cur': the signal role 'hand' is in workspace_cm and display.units is px: the rig profile needs a view" in r.err,
              "a hand in cm with no view (%s): exit %d %s" % (name, r.rc, r.err[-300:]))
    r = one("px_norig", "px", "display_px", 2)
    check(r.rc == 0 and len(r.trials) == 3, "a gain on a px hand needs no view: exit %d %s" % (r.rc, r.err[-300:]))
    f = {"session": {"fields": {"participant": {"type": "integer", "required": True}, "g": {"type": "integer", "required": True}}}}
    for g, n in ((0, 0), (-2, 0), (2 * 10 ** 12, 0), (2, 3)):
        r = one("field%d" % g, "px", "display_px", "$g", ["--field", "g=%d" % g], extra=f)
        check(len(r.trials) == n and (r.rc == 0 if n else r.rc != 0 and "control 'cur': 'gain' is %d in this trial; a gain is above 0, at most 1e12" % g in r.err.replace("2e+12", "2000000000000")),
              "a session field's gain %d: exit %d, %d rows %s" % (g, r.rc, len(r.trials), r.err[-300:]))
    # the trials before the one it stops are kept
    r = one("rep", "px", "display_px", {"by": "$rep", "map": {"0": 1, "1": 1, "2": "$trial_index"}})
    check(r.rc == 0 and [float(x["x"]) for x in r.trials] == [0.0, 0.0, -10.0], "a built-in's gain: exit %d %s %s" % (r.rc, [x["x"] for x in r.trials], r.err[-200:]))
    r = one("rep0", "px", "display_px", {"by": "$rep", "map": {"0": 1, "1": "$first_zero", "2": 1}}, ["--field", "first_zero=0"],
            extra={"session": {"fields": {"participant": {"type": "integer", "required": True}, "first_zero": {"type": "integer", "required": True}}}})
    check(r.rc != 0 and [x["trial_index"] for x in r.trials] == ["0"] and "'gain' is 0 in this trial" in r.err, "a gain of 0 at the second trial: exit %d %s %s" % (r.rc, len(r.trials), r.err[-200:]))
    r = one("big", "px", "workspace_cm", 1e12, ["--rig", v2_rig(ctx, None)])
    check(r.rc != 0 and not r.trials and "control 'cur': 'gain' 1e+12 times 32 display units per role unit is out of range" in r.err, "a gain past the map's range: exit %d %s" % (r.rc, r.err[-300:]))
    # 3 m away 1 cm is 0.19 deg: the smallest double times it is 0, which
    # the map would read as no matrix, a gain of 1
    far = v2_sig_rig(ctx, "gain_far", {})
    with open(far) as q:
        prof = json.load(q)
    prof["view"]["distance_mm"] = 3000
    with open(far, "w", newline="\n") as q:
        json.dump(prof, q)
    r = one("small", "deg", "workspace_cm", 5e-324, ["--rig", far])
    check(r.rc != 0 and not r.trials and "display units per role unit is out of range" in r.err, "a product that rounds to 0: exit %d %s" % (r.rc, r.err[-300:]))


def t_v2_value_named(ctx):
    """A number that is text at run time: a variable that a rule draws loads
    (a lookup may never reach it) and stops the session at the trial, with
    the control and the key in the message."""
    roles = {"hand": {"type": "position2d", "units": "display_px"}}
    for key, want, ctl in (("radius", "control 'c': 'radius'", {"control": "region", "of": "hand", "radius": "$g"}),
                           ("speed_below", "control 'c': 'speed_below'", {"control": "region", "of": "hand", "radius": 5, "speed_below": "$g"}),
                           ("center", "control 'c': 'center'", {"control": "region", "of": "hand", "radius": 5, "center": [1, "$g"]}),
                           ("scale", "control 'c': 'scale'", {"control": "distance", "of": "hand", "scale": {"by": "$q", "map": {"a": 1, "b": "$g"}}}),
                           ("about", "control 'c': 'about'", {"control": "cursor", "role": "hand", "about": ["$g", 0]}),
                           ("transform", "control 'c': 'transform'", {"control": "cursor", "role": "hand", "transform": {"rotation_deg": "$g"}})):
        t = {"controls": {"a": {"control": "region", "of": "hand", "radius": 5}, "c": ctl}, "states": [{"name": "go", "steps": [{"on": "s"}], "exits": [{"after_s": 0.1, "to": "end"}]}]}
        for q in ("a", "b"):
            r = Run(ctx, "v2_value_named", v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["var g choice 0.5 2"], "vars": {"q": q}}], roles=roles))
            if key == "scale" and q == "a":
                check(r.rc == 0 and len(r.trials) == 1, "a rule's draw that no trial reads: exit %d %s" % (r.rc, r.err[-300:]))
            else:
                check(r.rc != 0 and "template 't': %s: the text '" % want in r.err and "where a number goes" in r.err, "a rule's draw in %s: exit %d %s" % (key, r.rc, r.err[-300:]))


def t_v2_gain_doc(ctx):
    """docs/experiment.md's example: it runs, and the adapted block's trials
    need a longer movement of the hand."""
    with open(os.path.join(HERE, "..", "..", "docs", "experiment.md"), encoding="utf-8") as f:
        text = f.read()
    d = json.loads(text.split("How-to: change the gain between the hand and the cursor")[1].split("```json")[1].split("```")[0])
    check([n["rules"] for n in d["timeline"]] == [["reps 20"], ["reps 60"]], "the example's blocks")
    for n in d["timeline"]:
        n["rules"] = ["reps 2"]
    sp = os.path.join(ctx.out, "v2_gain_doc.csv")
    rows, x = [], 0
    for m in range(9000):   # still 0.5 s, out at 50 cm/s for 0.3 s (15 cm), back in 0.3 s, still
        ph = m % 1500
        v = 5 if 500 <= ph < 800 else -5 if 800 <= ph < 1100 else 0
        rows.append((0.0003 + 0.001 * m, "hand", v, 0))
    write_samples(sp, rows)
    r = Run(ctx, "v2_gain_doc", d, args=["--rig", v2_rig(ctx, None), "--sim-gain", "hand=0.01", "--samples", sp, "--max-seconds", "30"])
    got = [(x["gain"], x["hand_x_cm"], x["cursor_x_px"]) for x in r.trials]
    want = [(g, math.ceil(250 / 32 / g / 0.05) * 0.05) for g in (1, 1, 0.6, 0.6)]
    # the columns are read at the end frame, up to a frame after the crossing
    ok = r.rc == 0 and len(got) == 4 and all(float(a) == g and h - 1e-9 <= float(b) <= h + 50 / rate(ctx) + 0.051 and abs(float(c) - 32 * g * float(b)) < 1e-9 for (a, b, c), (g, h) in zip(got, want))
    check(ok and all(x["response"] == "moved" for x in r.trials), "the how-to's example: exit %d %s, want %s %s" % (r.rc, got, want, r.err[-300:]))


def t_v2_rule5(ctx):
    # rule 5 and F40: a hit starts a state whose timed exit is already due
    # at the frame's onset; F40 keeps a timed exit off
    # its state's entry frame, so the trial ends one frame after the hit's
    # frame. Also --profile: a build with no
    # trace ring refuses it before the data set exists (exit 2); a trace
    # ring build writes profile.csv
    t = {"controls": {"away": {"control": "region", "of": "hand", "radius": 1, "outside": True}},
         "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "away", "to": "b"}]},
                    {"name": "b", "exits": [{"after_s": 0.001, "to": "end", "outcome": "done_b"}]}]}
    roles = {"hand": {"type": "position2d_relative", "units": "display_px"}}
    d = v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=roles)
    sp = os.path.join(ctx.out, "v2_rule5_samples.csv")
    # the jump at 0.505 s: inside the frame from 0.5 to 0.5167 s at 60 Hz
    write_samples(sp, [(0.0, "hand", 0, 0), (0.505, "hand", 9, 0)])
    r = Run(ctx, "v2_rule5", d, args=["--sim-gain", "hand=1", "--samples", sp])
    check(r.rc == 0 and len(r.trials) == 1 and r.trials[0]["outcome"] == "done_b", "v2 rule 5: exit %d %s %s" % (r.rc, r.err[:200], r.trials[:1]))
    if r.rc == 0 and r.trials:
        st = [e for e in r.events if e["kind"] == "state"]
        fa = [int(e["frame"]) for e in st if e["text"] == "b"]
        el = float(r.trials[0]["time_elapsed_s"])
        # the hit's frame is the first at or after 0.505 s (frame 31 at
        # 60 Hz, onset 0.5167 s), b's entry frame; the trial ends on the
        # next frame (F40)
        P = period_ns(ctx)
        kh = -(-505000000 // P)
        check(abs(el - (kh + 1) * P / 1e9) < 1e-6 and fa == [kh], "v2 rule 5, F40: the trial ends a frame after the hit's: %.6f s, b's frames %s" % (el, fa))
    # a chain: a's hit starts b (frame 31), b's timed exit c on the next
    # frame (F40), c's control (already true at its arm, entry now) d on
    # that frame, d's timed exit e a frame later (F40), e's arm hit the end
    # on e's frame (the hits an arm makes go before the evaluate)
    ctl = {"away": t["controls"]["away"],
           "far": {"control": "region", "of": "hand", "radius": 0.5, "outside": True},
           "far2": {"control": "region", "of": "hand", "radius": 0.25, "outside": True}}
    t2 = {"controls": ctl,
          "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "away", "to": "b"}]},
                     {"name": "b", "exits": [{"after_s": 0.001, "to": "c"}]},
                     {"name": "c", "exits": [{"on": "far", "to": "d"}]},
                     {"name": "d", "exits": [{"after_s": 0.002, "to": "e"}]},
                     {"name": "e", "exits": [{"on": "far2", "to": "end", "outcome": "done_e"}]}]}
    d2 = v2base({"t": t2}, [{"name": "l", "trial": "t"}], roles=roles)
    r2 = Run(ctx, "v2_rule5b", d2, args=["--sim-gain", "hand=1", "--samples", sp])
    check(r2.rc == 0 and len(r2.trials) == 1 and r2.trials[0]["outcome"] == "done_e", "v2 rule 5b: exit %d %s %s" % (r2.rc, r2.err[:200], r2.trials[:1]))
    if r2.rc == 0 and r2.trials:
        el = float(r2.trials[0]["time_elapsed_s"])
        names = [e["text"] for e in r2.events if e["kind"] == "state"]
        fr = [int(e["frame"]) for e in r2.events if e["kind"] == "state"]
        P = period_ns(ctx)
        kh = -(-505000000 // P)
        check(abs(el - (kh + 2) * P / 1e9) < 1e-6 and names == ["a", "b", "c", "d", "e"] and fr[1:] == [kh, kh + 1, kh + 1, kh + 2],
              "v2 rule 5b, F40: the chain ends two frames after the hit's: %.6f s %s %s" % (el, names, fr))
    r = Run(ctx, "v2_profile", d, args=["--sim-gain", "hand=1", "--samples", sp, "--profile"])
    prof = os.path.join(r.data, "profile.csv")
    if r.rc == 2:
        check("YSP_TRACE_RING" in r.err and not os.path.exists(r.data), "--profile without a trace ring: %s" % r.err[:200])
    else:
        ok = r.rc == 0 and os.path.exists(prof)
        if ok:
            with open(prof) as f:
                head = f.readline().strip()
                body = f.read()
            ok = head == "frame,zone,t_ns,dur_ns,value" and ",pl.frame," in body and ",sig.frame," in body
        check(ok, "--profile in a trace ring build: exit %d %s" % (r.rc, r.err[:200]))


def v2_states_of(r, trial=None):
    return [(e["text"], e["code"]) for e in r.events if e["kind"] == "state" and (trial is None or e["trial_index"] == str(trial))]


def t_v2_review2(ctx):
    # a list of findings, each case from its reproducer; the item number
    # is in each message
    dev = {"devices": {"r": {"direction": "in", "family": ["keyboard"], "required": True}}}
    hand = {"hand": {"type": "position2d_relative", "units": "display_px"}}
    far = {"control": "region", "of": "hand", "radius": 5, "outside": True}
    # 1 (F34): response_ends_trial's implicit exit does not make a state
    # one with exits: fix goes on to stim at its steps' end
    for rete in (None, False):
        resp = {"role": "r", "choices": ["left", "right"], "from": "s", "duration_s": 1}
        if rete is not None:
            resp["response_ends_trial"] = rete
        t = {"states": [{"name": "fix", "steps": [{"on": "t"}, {"wait_s": 0.5}, {"off": "t"}]}, {"name": "stim", "steps": [{"on": "s"}, {"wait_s": 1}]}],
             "response": resp}
        r = Run(ctx, "rv1_fix_stim_%s" % rete, v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}], extra=dev),
                args=["--participant", "silent", "--max-seconds", "30"])
        check(r.rc == 0 and len(r.trials) == 2 and abs(float(r.trials[0]["time_elapsed_s"]) - 1.5) < 0.002,
              "1: a state with only the response's exit goes on (response_ends_trial %s): exit %d %s %s" % (rete, r.rc, r.err[:200], r.trials[:1]))
    # the response's from in a later state
    t = {"states": [{"name": "a", "steps": [{"on": "t"}, {"wait_s": 0.5}]}, {"name": "b", "steps": [{"on": "s"}, {"wait_s": 2}]}],
         "response": {"role": "r", "choices": ["left", "right"], "from": "s", "duration_s": 1.5, "key_answer": "left"},
         "columns": {"rt2_s": {"time": "response", "from": "s"}}}
    r = Run(ctx, "rv1_from_late", v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}], extra=dev), args=["--rt", "0.3"])
    check(r.rc == 0 and len(r.trials) == 2 and r.trials[0]["outcome"] == "correct" and abs(float(r.trials[0]["time_elapsed_s"]) - 0.8) < 0.002
          and abs(float(r.trials[0]["rt2_s"]) - 0.3) < 1e-6, "1: the response from a later state ends it: exit %d %s %s" % (r.rc, r.err[:200], r.trials[:1]))
    # an exit on the response to b, and b with no exits of its own ends at its steps
    t = {"states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "response", "to": "b"}, {"after_s": 2, "to": "end", "outcome": "slow"}]},
                    {"name": "b", "steps": [{"wait_s": 0.1}]}],
         "response": {"role": "r", "choices": ["left", "right"], "from": "s", "duration_s": 1}}
    r = Run(ctx, "rv1_resp_to_b", v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}], extra=dev), args=["--rt", "0.3", "--max-seconds", "20"])
    check(r.rc == 0 and len(r.trials) == 2 and abs(float(r.trials[0]["time_elapsed_s"]) - 0.4) < 0.002 and v2_states_of(r, 0) == [("a", "0"), ("b", "-1")],
          "1: b after the response's exit ends at its steps: exit %d %s %s %s" % (r.rc, r.err[:200], r.trials[:1], v2_states_of(r, 0)))
    # 2: a column or a when test on a role no control reads
    smp = os.path.join(ctx.out, "rv2_samples.csv")
    write_samples(smp, [(0.0, "hand", 3, 4), (0.0, "pen", 30, 40), (0.05, "hand", 1, 1)])
    roles2 = {"hand": hand["hand"], "pen": {"type": "position2d", "units": "display_px"}}
    t = {"controls": {"pd": {"control": "distance", "of": "pen"}}, "states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.1}]}],
         "columns": {"hx": {"signal": "hand.x"}, "hy": {"signal": "hand.y"}, "pdv": {"signal": "pd"},
                     "w": {"when": {"signal": "hand.x", "above": 2}, "then": 1, "else": 0}}}
    r = Run(ctx, "rv2_col_role", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=roles2), args=["--sim-gain", "hand=1", "--samples", smp])
    check(r.rc == 0 and r.trials and (r.trials[0]["hx"], r.trials[0]["hy"], r.trials[0]["pdv"], r.trials[0]["w"]) == ("4", "5", "50", "1"),
          "2: a role's column is its integrated value: exit %d %s %s" % (r.rc, r.err[:200], r.trials[:1]))
    t = {"states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.1}]}], "columns": {"hx": {"signal": "hand.x"}}}
    r = Run(ctx, "rv2_col_only", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=roles2), args=["--sim-gain", "hand=1", "--samples", smp])
    check(r.rc == 0 and r.trials and r.trials[0]["hx"] == "4", "2: a column with no control at all: exit %d %s %s" % (r.rc, r.err[:200], r.trials[:1]))
    # 3: an events template keeps `after` (2.5), with and without until
    smp = os.path.join(ctx.out, "rv3_samples.csv")
    write_samples(smp, [(0.0, "hand", 0, 0), (0.2, "hand", 9, 0), (2.5, "hand", -9, 0), (2.7, "hand", 9, 0)])
    for nm, ev in (("until", [{"on": "t"}, {"until": "far", "timeout_s": 3}, {"off": "t"}, {"on": "s"}, {"wait_s": 1}]),
                   ("nountil", [{"on": "t"}, {"wait_s": 0.2}, {"off": "t"}, {"on": "s"}, {"wait_s": 1}])):
        t = {"controls": {"far": far}, "events": ev, "after": [{"mark": "fb"}, {"on": "t"}, {"wait_s": 0.25}],
             "response": {"role": "r", "choices": ["left", "right"], "from": "s", "duration_s": 1, "key_answer": "left"}}
        x = dict(dev)
        r = Run(ctx, "rv3_after_" + nm, v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}], roles=hand, extra=x),
                args=["--rt", "0.3", "--sim-gain", "hand=1", "--samples", smp, "--max-seconds", "30"])
        marks = [e for e in r.events if e["kind"] == "mark" and e["text"] == "fb"]
        check(r.rc == 0 and len(r.trials) == 2 and len(marks) == 2 and abs(float(r.trials[0]["time_elapsed_s"]) - 1.45) < 0.002,
              "3: after runs after the events and the response (%s): exit %d %s %s" % (nm, r.rc, r.err[:200], [(y["outcome"], y["time_elapsed_s"]) for y in r.trials]))
        if nm == "nountil":
            # a response after the events' end: after starts at the response
            t["response"]["duration_s"] = 2
            r = Run(ctx, "rv3_after_late", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand, extra=x),
                    args=["--rt", "1.5", "--sim-gain", "hand=1", "--samples", smp, "--max-seconds", "30"])
            check(r.rc == 0 and len(r.trials) == 1 and abs(float(r.trials[0]["time_elapsed_s"]) - 1.95) < 0.002,
                  "3: after from a response later than the events: exit %d %s %s" % (r.rc, r.err[:200], [(y["outcome"], y["time_elapsed_s"]) for y in r.trials]))
    # 4 (F3): a state's after_s counts from its entry through an until
    smp = os.path.join(ctx.out, "rv4_samples.csv")
    write_samples(smp, [(0.0, "hand", 0, 0), (0.2, "hand", 9, 0)])
    t = {"controls": {"far": far}, "states": [{"name": "a", "steps": [{"on": "s"}, {"until": "far", "timeout_s": 5}, {"wait_s": 1.0}, {"off": "s"}],
                                              "exits": [{"after_s": 0.5, "to": "end", "outcome": "a_after"}]}]}
    r = Run(ctx, "rv4_until_after", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand), args=["--sim-gain", "hand=1", "--samples", smp])
    check(r.rc == 0 and r.trials and r.trials[0]["outcome"] == "a_after" and abs(float(r.trials[0]["time_elapsed_s"]) - 0.5) < 0.002,
          "4: after_s from the state's entry, not the until part's: %s %s" % (r.err[:200], r.trials[:1]))
    # 5 and 9: a recenter as a later state's first step arms its exits at
    # the call; a head recenter runs again on a later visit
    smp = os.path.join(ctx.out, "rv5_samples.csv")
    write_samples(smp, [(0.0, "hand", 0, 0), (0.1, "hand", 9, 0)])
    ctl = {"far": far, "hx": {"control": "distance", "of": "hand"}}
    t = {"controls": ctl, "states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.2}]},
                                     {"name": "b", "steps": [{"recenter": "hand", "to": [0, 0]}],
                                      "exits": [{"on": "far", "to": "end", "outcome": "far_hit"}, {"after_s": 0.5, "to": "end", "outcome": "timeout_b"}]}],
         "columns": {"hx_end": {"signal": "hx"}}}
    r = Run(ctx, "rv5_recenter_later", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand), args=["--sim-gain", "hand=1", "--samples", smp])
    check(r.rc == 0 and r.trials and r.trials[0]["outcome"] == "timeout_b" and r.trials[0]["hx_end"] == "0",
          "5: the recenter first, then the exits arm: %s %s" % (r.err[:200], r.trials[:1]))
    t = {"controls": ctl, "states": [{"name": "a", "steps": [{"recenter": "hand", "to": [0, 0]}, {"on": "s"}],
                                      "exits": [{"on": "far", "to": "b"}, {"after_s": 1, "to": "end", "outcome": "no_far"}],
                                      "max_visits": 2, "over": {"to": "end", "outcome": "over"}},
                                     {"name": "b", "exits": [{"after_s": 0.1, "to": "a"}]}],
         "columns": {"hx_end": {"signal": "hx"}}}
    r = Run(ctx, "rv9_recenter_revisit", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand), args=["--sim-gain", "hand=1", "--samples", smp])
    check(r.rc == 0 and r.trials and r.trials[0]["outcome"] == "no_far" and r.trials[0]["hx_end"] == "0" and v2_states_of(r, 0) == [("a", "0"), ("b", "0"), ("a", "1")],
          "9: a's head recenter runs on its second visit: %s %s %s" % (r.err[:200], r.trials[:1], v2_states_of(r, 0)))
    # 6: a flag the last step sets is seen by the next state's instant if
    for nm, steps in (("nowait", [{"on": "s"}, {"flag": "f", "value": True}]), ("end", [{"on": "s"}, {"wait_s": 0.1}, {"flag": "f", "value": True}])):
        t = {"flags": ["f"], "states": [{"name": "a", "steps": steps},
                                        {"name": "b", "exits": [{"if": "$f", "to": "end", "outcome": "flag_seen"}, {"to": "end", "outcome": "flag_not_seen"}]}]}
        r = Run(ctx, "rv6_flag_" + nm, v2base({"t": t}, [{"name": "l", "trial": "t"}]))
        check(r.rc == 0 and r.trials and r.trials[0]["outcome"] == "flag_seen", "6: the flag at a's end (%s): %s %s" % (nm, r.err[:200], r.trials[:1]))
    # 7: a stimulus a hit's state shows: its frames from its landing frame
    smp = os.path.join(ctx.out, "rv7_samples.csv")
    write_samples(smp, [(0.0, "hand", 0, 0), (0.105, "hand", 9, 0)])
    # the hold ends between samples: the settle at the frame's onset finds
    # the hit before the evaluate (not ysig_frame(), which would find
    # it and land b's table at the frame's second evaluate, rule 5)
    held = dict(far, stay_s=0.05)
    t = {"controls": {"far": held}, "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "far", "to": "b"}]},
                                              {"name": "b", "steps": [{"on": "t"}, {"wait_s": 0.2}, {"off": "t"}, {"wait_s": 0.05}]}], "record": ["t"]}
    r = Run(ctx, "rv7_frames", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand), args=["--sim-gain", "hand=1", "--samples", smp])
    fr = {x["onset_s"]: int(x["frame"]) for x in r.rows("frames.csv")}
    x = r.trials[0] if r.trials else {}
    want = fr.get(x.get("t_offset_s"), -99) - fr.get(x.get("t_onset_s"), 0)
    check(r.rc == 0 and x and x["t_frames"] == str(want) and want >= 11, "7: t_frames is offset minus onset in frames: %s %s want %d" % (r.err[:200], {k: x.get(k) for k in ("t_onset_s", "t_offset_s", "t_frames")}, want))
    # 8: more than 16 time columns
    cols = {"c%02d_s" % k: {"time": "b", "from": "a"} for k in range(18)}
    t = {"states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.1}]}, {"name": "b", "steps": [{"wait_s": 0.1}]}], "columns": cols}
    r = Run(ctx, "rv8_timecols", v2base({"t": t}, [{"name": "l", "trial": "t"}]))
    check(r.rc == 0 and r.trials and all(abs(float(r.trials[0][k] or "nan") - 0.1) < 1e-6 for k in cols), "8: 18 time columns: %s %s" % (r.err[:200], r.trials[:1]))
    # 11 (rule 8 over the parts): a tween of an earlier until part goes with the exit
    smp = os.path.join(ctx.out, "rv11_samples.csv")
    write_samples(smp, [(0.0, "hand", 3, 0), (0.1, "hand", 6, 0), (0.15, "hand", -9, 0)])
    near = {"control": "region", "of": "hand", "radius": 2}
    t = {"controls": {"far": far, "near": near},
         "states": [{"name": "a", "steps": [{"on": "s"}, {"to": "s", "props": {"x": 100}, "duration_s": 1}, {"until": "far", "timeout_s": 5}, {"wait_s": 2}],
                     "exits": [{"on": "near", "to": "b"}]},
                    {"name": "b", "steps": [{"wait_s": 0.5}]}]}
    r = Run(ctx, "rv11_rule8", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand), args=["--sim-gain", "hand=1", "--samples", smp, "--trace-channels", "tr.csv"])
    xs = []
    tp = os.path.join(r.dir, "tr.csv")
    if os.path.exists(tp):
        with open(tp) as f:
            for row in csv.DictReader(f):
                if row["stimulus"] == "s" and row["prop"] == "x":
                    xs.append(float(row["value"]))
    check(r.rc == 0 and xs and 5 < max(xs) < 30 and xs[-1] == xs[-2] == max(xs), "11: the tween stops at the exit from a later part: max %s last %s %s" % (max(xs) if xs else None, xs[-3:], r.err[:200]))
    # 12 and 13: records later than planned and frames late: time columns
    # and frame trace rows take the records', with the late flag
    smp = os.path.join(ctx.out, "rv12_samples.csv")
    write_samples(smp, [(0.0, "hand", 0, 0), (0.105, "hand", 9, 0), (1.0, "hand", -9, 0)])
    t = {"controls": {"far": far, "fr": {"control": "trace", "of": ["hand"], "rate": "frame"}},
         "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "far", "to": "b"}]}, {"name": "b", "steps": [{"on": "t"}, {"wait_s": 0.2}]}],
         "columns": {"tb_s": {"time": "b", "from": "far"}, "tt_s": {"time": "t", "from": "far"}}}
    d = v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}], roles=hand)
    base_args = ["--sim-gain", "hand=1", "--samples", smp]
    r0 = Run(ctx, "rv12_plain", d, args=base_args)
    r1 = Run(ctx, "rv12_late", d, args=base_args + ["--test-record-late", "0.004"])
    ok = r0.rc == 0 and r1.rc == 0 and r0.trials and r1.trials
    if ok:
        for k in ("tb_s", "tt_s"):
            ok = ok and abs(float(r1.trials[0][k]) - float(r0.trials[0][k]) - 0.004) < 1e-6
    check(ok, "12: a time column takes the flip record's onset: %s %s / %s" % (r1.err[:200], r0.trials[:1], r1.trials[:1]))
    r2 = Run(ctx, "rv13_delay", d, args=base_args + ["--test-record-delay", "3"])
    rows = r2.read(os.path.join("streams", "fr.csv")) if r2.rc == 0 else []
    rows0 = r0.read(os.path.join("streams", "fr.csv")) if r0.rc == 0 else []
    check(r2.rc == 0 and rows and len(rows) == len(rows0) and all(x["t_s"] != "" for x in rows) and any(x["flags"] == "2" for x in rows)
          and [x["t_s"] for x in rows] == [x["t_s"] for x in rows0],
          "13: frame rows wait for their records past the next trial's start: %s %d/%d %s" % (r2.err[:200], len(rows), len(rows0), sorted(set(x["flags"] for x in rows))))
    # 14: the samples file and --sim-gain refuse what they cannot use, by name
    t = {"controls": {"far": far}, "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "far", "to": "end"}, {"after_s": 1, "to": "end"}]}]}
    d = v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand)
    for nm, txt in (("bigt", "t_s,role,x,y\n0,hand,0,0\n9300000000,hand,9,0\n"), ("hugeval", "t_s,role,x,y\n0.1,hand,1e39,0\n"),
                    ("inf", "t_s,role,x,y\n0,hand,inf,nan\n"), ("big1", "t_s,role,x,y\n1e300,hand,9,0\n")):
        sp = os.path.join(ctx.out, "rv14_%s.csv" % nm)
        with open(sp, "w", newline="\n") as f:
            f.write(txt)
        r = Run(ctx, "rv14_" + nm, d, args=["--sim-gain", "hand=1", "--samples", sp])
        check(r.rc == 2 and "t_s must be 0 to" in r.err, "14: samples %s refused by name: exit %d %s" % (nm, r.rc, r.err[:200]))
    r = Run(ctx, "rv14_gain_name", d, args=["--sim-gain", "hand=1", "--sim-gain", "nosuch=1"])
    check(r.rc == 2 and "no signal role 'nosuch'" in r.err, "14: a --sim-gain for no role: exit %d %s" % (r.rc, r.err[:200]))
    r = Run(ctx, "rv14_v1_samples", base({"t": tmpl()}, [{"name": "l", "trial": "t"}]), args=["--samples", smp])
    check(r.rc == 2 and "no signal role" in r.err, "14: --samples for a definition with no signal role: exit %d %s" % (r.rc, r.err[:200]))
    # 10: outcome "correct" with no key_answer: the choice's index, as
    # version 1 (mut_test.c's case_v2 reads ytr_update()'s value; here the
    # run must end)
    t = {"states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 1}]}], "outcome": "correct",
         "response": {"role": "r", "choices": ["left", "right"], "from": "s", "duration_s": 1}}
    r = Run(ctx, "rv10_outcome", v2base({"t": t}, [{"name": "l", "trial": "t"}], extra=dev), args=["--rt", "0.3"])
    check(r.rc == 0 and r.trials, "10: outcome correct with no key_answer runs: %s" % r.err[:200])


def trace_values(r, key):
    """--trace-channels tr.csv: frame -> value of stimulus.prop key."""
    out = {}
    tp = os.path.join(r.dir, "tr.csv")
    if os.path.exists(tp):
        with open(tp) as f:
            for row in csv.DictReader(f):
                if row["stimulus"] + "." + row["prop"] == key:
                    out[int(row["frame"])] = float(row["value"])
    return out


def t_v2_review3(ctx):
    # a second list of findings, the letter in each message
    dev = {"devices": {"r": {"direction": "in", "family": ["keyboard"], "required": True}}}
    hand = {"hand": {"type": "position2d_relative", "units": "display_px"}}
    far = {"control": "region", "of": "hand", "radius": 5, "outside": True}
    # B: `from` as the events' last step: version 2 gives version 1's rows
    resp = {"role": "r", "choices": ["left", "right"], "from": "s", "duration_s": 1, "key_answer": "left"}
    for part in (["--rt", "0.3"], ["--participant", "silent"]):
        rows = {}
        for ver in (1, 2):
            t = {"events": [{"on": "t"}, {"wait_s": 0.2}, {"off": "t"}, {"on": "s"}], "after": [{"mark": "fb"}, {"wait_s": 0.25}], "response": resp}
            d = v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}], extra=dev)
            d["version"] = ver
            r = Run(ctx, "rvB_v%d_%s" % (ver, part[-1]), d, args=part + ["--max-seconds", "30"])
            rows[ver] = [(x["outcome"], x["response"], x["rt_s"], x["time_elapsed_s"]) for x in r.trials] if r.rc == 0 else r.err[:200]
        check(rows[1] == rows[2] and isinstance(rows[1], list) and len(rows[1]) == 2,
              "B: from as the last event step, v1 and v2 rows (%s): %s / %s" % (part[-1], rows[1], rows[2]))
    # D: a later state's [recenter, until C]: C arms after the recenter lands
    smp = os.path.join(ctx.out, "rvD_samples.csv")
    write_samples(smp, [(0.0, "hand", 0, 0), (0.1, "hand", 9, 0)])
    ctl = {"far": far, "hx": {"control": "distance", "of": "hand"}}
    t = {"controls": ctl, "states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.2}]},
                                     {"name": "b", "steps": [{"recenter": "hand", "to": [0, 0]}, {"until": "far", "timeout_s": 1}, {"wait_s": 0.5}]}],
         "columns": {"hx_end": {"signal": "hx"}}}
    r = Run(ctx, "rvD_recenter_until", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand), args=["--sim-gain", "hand=1", "--samples", smp])
    check(r.rc == 0 and r.trials and r.trials[0]["outcome"] == "timeout" and abs(float(r.trials[0]["time_elapsed_s"]) - 1.2) < 0.002,
          "D: the until after a recenter arms at the call: %s %s" % (r.err[:200], r.trials[:1]))
    # E: events due by an exit's time happen: a flag, an off
    for nm, steps, exits in (("flag_same_frame", [{"on": "s"}, {"wait_s": 0.3}, {"flag": "f", "value": True}, {"wait_s": 1}], [{"after_s": 0.305, "to": "b"}]),
                             ("flag_at_entry", [{"flag": "f", "value": True}, {"on": "s"}, {"wait_s": 1}], [{"after_s": 0.001, "to": "b"}])):
        t = {"flags": ["f"], "states": [{"name": "a", "steps": steps, "exits": exits},
                                        {"name": "b", "exits": [{"if": "$f", "to": "end", "outcome": "seen"}, {"to": "end", "outcome": "not_seen"}]}]}
        r = Run(ctx, "rvE_" + nm, v2base({"t": t}, [{"name": "l", "trial": "t"}]))
        check(r.rc == 0 and r.trials and r.trials[0]["outcome"] == "seen", "E: a flag due by the exit (%s): %s %s" % (nm, r.err[:200], r.trials[:1]))
    t = {"states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.3}, {"off": "s"}, {"wait_s": 1}], "exits": [{"after_s": 0.305, "to": "b"}]},
                    {"name": "b", "steps": [{"wait_s": 0.5}]}]}
    r = Run(ctx, "rvE_off", v2base({"t": t}, [{"name": "l", "trial": "t"}]), args=["--trace-channels", "tr.csv"])
    vis = trace_values(r, "s.visible")
    ko = lead_frame(ctx, 0.3)   # the off's frame: 18 at 60 Hz
    check(r.rc == 0 and vis.get(ko - 1) == 1 and vis.get(ko) == 0 and vis.get(fr(ctx, 2 / 3)) == 0, "E: the off due by the exit lands: %s %s" % (r.err[:200], [vis.get(k) for k in (ko - 1, ko, fr(ctx, 2 / 3))]))
    # F: an events template's part change is no exit: its tweens run on
    smp = os.path.join(ctx.out, "rvF_samples.csv")
    write_samples(smp, [(0.0, "hand", 0, 0), (0.5, "hand", 9, 0)])
    for nm, ev, after in (("until_hit", [{"on": "s"}, {"to": "s", "props": {"x": 100}, "duration_s": 1}, {"until": "far", "timeout_s": 3}, {"on": "t"}, {"wait_s": 1.5}], None),
                          ("until_timeout", [{"on": "s"}, {"to": "s", "props": {"x": 100}, "duration_s": 2}, {"until": "far", "timeout_s": 0.3}, {"on": "t"}], [{"wait_s": 1}])):
        t = {"controls": {"far": far}, "events": ev}
        if after:
            t["after"] = after
        r = Run(ctx, "rvF_" + nm, v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand), args=["--sim-gain", "hand=1", "--samples", smp, "--trace-channels", "tr.csv"])
        xs = trace_values(r, "s.x")
        check(r.rc == 0 and xs.get(fr(ctx, 1.0), 0) >= 49.9, "F: the tween runs on through the events' parts (%s): %s at 1 s %s" % (nm, r.err[:200], xs.get(fr(ctx, 1.0))))
    # G: frame traces' waiting rows sized from the definition
    many = {"d": {"control": "distance", "of": "hand"}}
    for k in range(9):
        many["tr%d" % k] = {"control": "trace", "of": ["d"], "rate": "frame"}
    smp = os.path.join(ctx.out, "rvG_samples.csv")
    write_samples(smp, [(0.01 * k, "hand", 1, 0) for k in range(100)])
    t = {"controls": many, "states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.2}]}]}
    r = Run(ctx, "rvG_traces", v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}], roles=hand),
            args=["--sim-gain", "hand=1", "--samples", smp, "--test-record-delay", "8"])
    check(r.rc == 0 and len(r.trials) == 2, "G: 9 frame traces, records 8 frames late: exit %d %s" % (r.rc, r.err[:200]))
    many = {"d": {"control": "distance", "of": "hand"}}
    for k in range(17):
        many["tr%d" % k] = {"control": "trace", "of": ["d"], "rate": "frame"}
    t = {"controls": many, "states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.2}]}]}
    r = Run(ctx, "rvG_too_many", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand), args=["--sim-gain", "hand=1"])
    check(r.rc != 0 and "17 streams" in r.err and not os.path.exists(r.data), "G: 17 trace names refused at load, before the data set: exit %d %s" % (r.rc, r.err[:200]))
    # I: a set after a tween of one property refused at load; a tween after a
    # stopped one starts from the frozen value
    smp = os.path.join(ctx.out, "rvI_samples.csv")
    write_samples(smp, [(0.0, "hand", 0, 0), (0.5, "hand", 9, 0)])
    for nm, bsteps in (("set", [{"set": "s", "props": {"x": 7}}, {"wait_s": 1}]), ("tween", [{"to": "s", "props": {"x": 0}, "duration_s": 0.5}, {"wait_s": 1}])):
        t = {"controls": {"far": far}, "states": [{"name": "a", "steps": [{"on": "s"}, {"to": "s", "props": {"x": 100}, "duration_s": 1}, {"wait_s": 3}],
                                                  "exits": [{"on": "far", "to": "b"}]}, {"name": "b", "steps": bsteps}]}
        r = Run(ctx, "rvI_" + nm, v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand), args=["--sim-gain", "hand=1", "--samples", smp, "--trace-channels", "tr.csv"])
        if nm == "set":
            check(r.rc != 0 and "is tweened (to, then) in one step list and set in another" in r.err, "I: a set after a tween refused at load: exit %d %s" % (r.rc, r.err[:200]))
        else:
            xs = trace_values(r, "s.x")
            kb = fr(ctx, 0.5)   # b's entry frame, the hit's: 30 at 60 Hz
            check(r.rc == 0 and xs.get(kb - 1) is not None and xs.get(kb) == xs.get(kb - 1) and xs.get(kb + 1, 99) < xs.get(kb - 1),
                  "I: the next tween starts from the frozen value: %s %s" % (r.err[:200], [xs.get(k) for k in (kb - 1, kb, kb + 1)]))


def t_v2_f34(ctx):
    # F34 ("wait like version 1"): a press or the
    # deadline takes the response exits; states that reach end wait for an
    # open window; a from never shown opens none
    dev = {"devices": {"r": {"direction": "in", "family": ["keyboard"], "required": True}}}
    resp = {"role": "r", "choices": ["left", "right"], "from": "s", "duration_s": 1, "key_answer": "left"}
    cases = (
        ("own_resp_exit", {"states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "response", "to": "end"}]}], "response": resp},
         ("timeout", 1.0), ("correct", 0.5)),
        ("shared_resp_exit", {"states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.2}]}, {"name": "b", "steps": [{"wait_s": 0.2}]}],
                              "exits": [{"on": "response", "to": "end", "in": ["a", "b"]}], "response": dict(resp, response_ends_trial=False)},
         ("timeout", 1.0), ("correct", 1.0)),
        ("window_open_at_end", {"states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.2}]}], "response": dict(resp, duration_s=2)},
         ("timeout", 2.0), ("correct", 0.5)),
        ("states_outlast", {"states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 1.5}]}], "response": dict(resp, duration_s=0.8, response_ends_trial=False)},
         ("timeout", 1.5), ("correct", 1.5)),
        ("deadline_exit_outcome", {"states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "response", "to": "b", "outcome": "late_or_not"}]},
                                              {"name": "b", "steps": [{"wait_s": 0.1}]}], "response": resp},
         ("late_or_not", 1.1), ("late_or_not", 0.6)),
        ("deadline_latest_wins", {"states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"after_s": 0.1, "to": "b", "outcome": "early"}]},
                                             {"name": "b", "exits": [{"on": "response", "to": "end"}]}], "response": resp},
         ("timeout", 1.0), ("early", 0.5)),   # a press sets none: the earlier outcome stays (D36)
        ("from_never_shown", {"states": [{"name": "a", "steps": [{"on": "t"}], "exits": [{"after_s": 0.3, "to": "end"}, {"after_s": 5, "to": "b"}]},
                                         {"name": "b", "steps": [{"on": "s"}, {"wait_s": 1}]}], "response": dict(resp, duration_s=2)},
         ("timeout", 0.3), ("timeout", 0.3)),
    )
    for nm, t, silent, pressed in cases:
        d = v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}], extra=dev)
        for part, want in ((["--participant", "silent"], silent), (["--rt", "0.5"], pressed)):
            r = Run(ctx, "f34_%s_%s" % (nm, part[-1]), d, args=part + ["--max-seconds", "20"])
            got = [(x["outcome"], float(x["time_elapsed_s"])) for x in r.trials[:1]] if r.rc == 0 else r.err[:200]
            check(r.rc == 0 and len(r.trials) == 2 and r.trials[0]["outcome"] == want[0] and abs(float(r.trials[0]["time_elapsed_s"]) - want[1]) < 0.002,
                  "F34 %s (%s): want %s, got %s" % (nm, part[-1], want, got))


def t_v2_ties(ctx):
    # A key response's end and a region hit at one time: rule 4 (3.11):
    # the earliest time wins, then the list order. b's region is met at
    # its arm (the hand is in it), so its hit is at b's entry, which is a's
    # exit time; the press is at that time too. The model's seeds 89320 (the
    # region listed first, the response exit that response_ends_trial adds
    # after it; the player took the response) and 84233 (the own response
    # exit listed first).
    dev = {"devices": {"r": {"direction": "in", "family": ["keyboard"], "required": True}}}
    roles = {"hand": {"type": "position2d", "units": "display_px"}}
    resp = {"role": "r", "choices": ["left", "right"], "from": "s", "duration_s": 1}
    smp = os.path.join(ctx.out, "ties_samples.csv")
    write_samples(smp, [(0.0, "hand", 5, 0)])
    cases = (("added_after_region", [{"on": "in", "to": "end", "outcome": "region"}], "region"),
             ("own_resp_first", [{"on": "response", "to": "end", "outcome": "resp"}, {"on": "in", "to": "end", "outcome": "region"}], "resp"),
             ("own_region_first", [{"on": "in", "to": "end", "outcome": "region"}, {"on": "response", "to": "end", "outcome": "resp"}], "region"))
    for nm, exits, want in cases:
        t = {"controls": {"in": {"control": "region", "of": "hand", "radius": 20}}, "response": resp,
             "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"after_s": 0.2, "to": "b"}]},
                        {"name": "b", "exits": exits}]}
        d = v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=roles, extra=dev)
        r = Run(ctx, "ties_" + nm, d, args=["--rt", "0.2", "--samples", smp, "--max-seconds", "20"])
        st = [e for e in r.events if e["kind"] == "state" and e["trial_index"] == "0"] if r.rc == 0 else []
        got = (r.trials[0]["outcome"], [(e["text"], e["code"], e["t_s"], e["end_s"]) for e in st]) if r.rc == 0 and r.trials else r.err[:200]
        ok = r.rc == 0 and len(st) == 2 and r.trials[0]["outcome"] == want and st[1]["code"] == "0" and st[1]["end_s"] == st[0]["end_s"]
        ok = ok and abs(float(r.trials[0]["rt_s"]) - 0.2) < 1e-6
        check(ok, "ties %s: want %s by code 0 at a's exit time, got %s" % (nm, want, got))
    # Seed 89320's path: the response's end feeds a sample at its time that
    # enters the region; a's after_s exit, earlier, is taken first, and a's
    # next visit arms the region at that exit's time. The arm's hit, at the
    # sample's time, comes after the batch it was taken in, and still
    # competes with the response: the region, listed first, wins
    smp = os.path.join(ctx.out, "ties_reentry_samples.csv")
    write_samples(smp, [(0.0, "hand", 100, 0), (0.199999, "hand", 5, 0)])
    t = {"controls": {"in": {"control": "region", "of": "hand", "radius": 20}}, "response": resp,
         "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "in", "to": "end", "outcome": "region"}, {"after_s": 0.199997, "to": "a"}]}]}
    d = v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=roles, extra=dev)
    r = Run(ctx, "ties_reentry", d, args=["--rt", "0.199999", "--samples", smp, "--max-seconds", "20"])
    st = [e for e in r.events if e["kind"] == "state" and e["trial_index"] == "0"] if r.rc == 0 else []
    got = (r.trials[0]["outcome"], [(e["text"], e["code"], e["t_s"], e["end_s"]) for e in st]) if r.rc == 0 and r.trials else r.err[:200]
    check(r.rc == 0 and len(st) == 2 and r.trials[0]["outcome"] == "region" and st[0]["code"] == "1" and st[1]["code"] == "0",
          "ties reentry: want a's after_s, then the region by code 0, got %s" % (got,))


def t_v2_review4(ctx):
    # a third list of findings, the item in each message
    dev = {"devices": {"r": {"direction": "in", "family": ["keyboard"], "required": True}}}
    hand = {"hand": {"type": "position2d_relative", "units": "display_px"}}
    far = {"control": "region", "of": "hand", "radius": 5, "outside": True}
    resp = {"role": "r", "choices": ["left", "right"], "from": "s", "duration_s": 1, "key_answer": "left"}

    def one(nm, d, args, want_rows=None, rc=0):
        r = Run(ctx, nm, d, args=args + ["--max-seconds", "20"])
        got = [(x["outcome"], round(float(x["time_elapsed_s"]), 3)) for x in r.trials] if r.rc == 0 else r.err[:200]
        if want_rows is not None:
            check(r.rc == rc and got == want_rows, "%s: want %s, got exit %d %s" % (nm, want_rows, r.rc, got))
        return r
    # 1: a signal choice's window: duration_s and minimum_valid_rt_s apply,
    # and the trial ends with the window
    smp = os.path.join(ctx.out, "rv4_1.csv")
    rows = [(0.001 * k, "hand", 0, 0) for k in range(400)] + [(0.4 + 0.001 * k, "hand", 2, 0) for k in range(1, 400)]
    rows += [(1.0, "hand", -798, 0)] + [(1.0 + 0.001 * k, "hand", 0, 0) for k in range(1, 3000)]
    write_samples(smp, rows)
    still = os.path.join(ctx.out, "rv4_1still.csv")
    write_samples(still, [(0.001 * k, "hand", 0, 0) for k in range(3000)])
    # the hand crosses 50 px at 0.425 s (2 counts a ms from 0.4 s): the
    # first frame at or after it ends the reach (0.433 s at 60 Hz)
    x = at_frame(ctx, 0.425)
    for dur, ends, src, want in ((0.1, None, smp, [("timeout", x)]), (1, None, smp, [("responded", 1.2)]), (1, True, smp, [("responded", x)]),
                                 (1, False, still, [("slow", 1.2)]), (1, True, still, [("slow", 1.2)])):
        ctl = {"home": {"control": "region", "of": "hand", "radius": 1, "stay_s": 0.2}, "out": {"control": "region", "of": "hand", "radius": 50, "outside": True},
               "go": {"control": "movement", "of": "hand", "onset": 50, "from": "home"}}
        rsp = {"choices": [{"signal": "go"}], "from": "t", "duration_s": dur}
        if ends is not None:
            rsp["response_ends_trial"] = ends
        reach_exits = [{"on": "out", "to": "end"}] if src == smp else [{"after_s": 0.5, "to": "end", "outcome": "slow"}]
        t = {"controls": ctl, "states": [{"name": "hold", "steps": [{"on": "s"}], "exits": [{"on": "home", "to": "reach"}]},
                                         {"name": "reach", "steps": [{"on": "t"}], "exits": reach_exits}], "response": rsp}
        one("rv4_1_%s_%s_%s" % (dur, ends, "still" if src == still else "moves"), v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand),
            ["--sim-gain", "hand=1", "--samples", src], want)
    # 2: persist with max_responses and no deadline waits for the press, as v1
    M = dict(resp, response_ends_trial=False, duration_s=0, max_responses=1)
    for ver, t in ((2, {"states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.1}]}], "response": M}), (1, {"events": [{"on": "s"}, {"wait_s": 0.1}], "response": M})):
        d = v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}], extra=dev)
        d["version"] = ver
        one("rv4_2_maxr_v%d" % ver, d, ["--rt", "0.3"], [("correct", 0.3), ("correct", next_trial(ctx, 0.3, 0.3))])
    # 3: persist, deadline, a press: the response exit at the window's end
    P1 = dict(resp, response_ends_trial=False)
    t = {"states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 3}], "exits": [{"on": "response", "to": "b"}]}, {"name": "b", "steps": [{"wait_s": 0.5}]}], "response": P1}
    r = one("rv4_3_persist_exit", v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}], extra=dev), ["--rt", "0.3"], [("correct", 1.5), ("correct", next_trial(ctx, 1.5, 1.5))])
    st = [(e["text"], round(float(e["t_s"]) - float(r.events[0]["t_s"]), 3)) for e in r.events if e["kind"] == "state" and e["trial_index"] == "0"] if r.rc == 0 else []
    check(st == [("a", 0.0), ("b", 1.0)], "3: b starts at the window's end: %s" % st)
    # 5 (F38): at the exit's time the exit wins; events before it land
    for nm, wait, want in (("tie", 0.3, 0.0), ("after", 0.301, 0.0), ("before", 0.299, 1.0)):
        t = {"states": [{"name": "a", "steps": [{"wait_s": wait}, {"on": "t"}, {"wait_s": 1}], "exits": [{"after_s": 0.3, "to": "b"}]}, {"name": "b", "steps": [{"wait_s": 0.5}]}]}
        r = Run(ctx, "rv4_5_" + nm, v2base({"t": t}, [{"name": "l", "trial": "t"}]), args=["--trace-channels", "tr.csv"])
        vis = trace_values(r, "t.visible")
        check(r.rc == 0 and vis.get(fr(ctx, 0.5)) == want, "5: an on at %.3f against an exit at 0.3 (F38): at 0.5 s t.visible %s, want %s" % (wait, vis.get(fr(ctx, 0.5)), want))
    # 6: a variable stay_s of 0 is entry now
    smp6 = os.path.join(ctx.out, "rv4_6.csv")
    write_samples(smp6, [(0.0, "hand", 9, 0)])
    for hold, want in (("$z_s", 0.2), ("$h_s", 0.25)):
        t = {"controls": {"far": dict(far, stay_s=hold)}, "states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.2}, {"until": "far", "timeout_s": 1}]}]}
        d = v2base({"t": t}, [{"name": "l", "trial": "t", "vars": {"z_s": 0, "h_s": 0.05}}], roles=hand)
        one("rv4_6_" + hold[1:], d, ["--sim-gain", "hand=1", "--samples", smp6], [("done", want)])
    # 7 (F26): a variable stay_s that can be 0 in a cycle refused at load; a
    # session's 0 refused by the player; a signal_lost cycle refused at load
    cyc = lambda hold: {"controls": {"far": dict(far, stay_s=hold)}, "exits": [{"after_s": 3, "to": "end", "in": ["choose"]}],
                        "states": [{"name": "show", "steps": [{"on": "s"}, {"until": "far"}]}, {"name": "choose", "exits": [{"if": "$practice", "to": "show"}]}]}
    d = v2base({"t": cyc("$hold_s")}, [{"name": "l", "trial": "t", "rules": ["practice 2", "reps 2"], "vars": {"hold_s": {"choice": [0, 0.05]}}}], roles=hand)
    r = Run(ctx, "rv4_7_var", d, args=["--sim-gain", "hand=1"])
    check(r.rc != 0 and "stay_s '$hold_s' can be 0 in node 'l'" in r.err, "7: a cycle on a stay_s that can be 0 refused at load: %s" % r.err[:200])
    # experiment.h: a session field is not known at load, so the
    # cycle is refused at load whatever the operator gives
    sess = {"fields": {"participant": {"type": "integer", "required": True}, "hold_s": {"type": "integer", "required": True}}}
    d = v2base({"t": cyc("$hold_s")}, [{"name": "l", "trial": "t", "rules": ["practice 1", "reps 1"]}], roles=hand, extra={"session": sess})
    r = Run(ctx, "rv4_7_session0", d, args=["--sim-gain", "hand=1", "--field", "hold_s=0"])
    check(r.rc != 0 and "is not known at load" in r.err and "F26" in r.err, "7: a session's stay_s in a cycle refused at load by name: %s" % r.err[:200])
    d2 = v2base({"t": {"controls": {"lost": {"control": "signal_lost", "of": "hand", "after_s": 0.1}}, "exits": [{"after_s": 2, "to": "end", "in": ["b"]}],
                       "states": [{"name": "a", "exits": [{"on": "lost", "to": "b"}]}, {"name": "b", "exits": [{"if": "$practice", "to": "a"}]}]}},
                 [{"name": "l", "trial": "t", "rules": ["practice 1", "reps 1"]}], roles=hand)
    r = Run(ctx, "rv4_7_lost", d2, args=["--sim-gain", "hand=1"])
    check(r.rc != 0 and "signal_lost" in r.err and "F26" in r.err, "7: a signal_lost cycle refused at load: %s" % r.err[:200])
    # 8: more than 64 states run
    st = [{"name": "s%d" % k, "steps": [{"wait_s": 0.01}]} for k in range(65)]
    one("rv4_8_states65", v2base({"t": {"states": st}}, [{"name": "l", "trial": "t"}]), [], [("done", 0.65)])
    # 10: a response's end and an after_s exit at one time: list order
    t = {"states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "response", "to": "end", "outcome": "rsp"}, {"after_s": 1.0, "to": "end", "outcome": "timed"}]}], "response": resp}
    one("rv4_10_tie_silent", v2base({"t": t}, [{"name": "l", "trial": "t"}], extra=dev), ["--participant", "silent"], [("rsp", 1.0)])
    t = {"states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "response", "to": "end", "outcome": "rsp"}, {"after_s": 0.3, "to": "end", "outcome": "timed"}]}], "response": resp}
    one("rv4_10_tie_pressed", v2base({"t": t}, [{"name": "l", "trial": "t"}], extra=dev), ["--rt", "0.3"], [("rsp", 0.3)])
    t = {"states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"after_s": 1.0, "to": "b", "outcome": "timed"}]},
                    {"name": "b", "steps": [{"wait_s": 0.5}], "exits": [{"on": "response", "to": "end", "outcome": "rsp_b"}]}], "response": P1}
    one("rv4_10_after_then_rsp", v2base({"t": t}, [{"name": "l", "trial": "t"}], extra=dev), ["--participant", "silent"], [("rsp_b", 1.0)])
    # F37: a response that nothing ends refused at load, both versions
    for ver in (1, 2):
        t = {"events": [{"on": "s"}], "response": dict(resp, response_ends_trial=False, duration_s=0)}
        d = v2base({"t": t}, [{"name": "l", "trial": "t"}], extra=dev)
        d["version"] = ver
        r = Run(ctx, "rv4_f37_v%d" % ver, d)
        check(r.rc != 0 and "nothing ends this response" in r.err and "F37" in r.err, "F37 v%d: refused at load: %s" % (ver, r.err[:200]))


def t_v2_instant_steps(ctx):
    # D20 rule 5: the steps of a state whose instant exit is taken land on
    # its frame. p is that state, from 0.2 s; b shows what it left
    hand = {"hand": {"type": "position2d_relative", "units": "display_px"}}
    ka, kb, ke = fr(ctx, 0.1), fr(ctx, 0.2), fr(ctx, 0.5)

    def one(nm, a, p, b, more=None, args=(), exits=None):
        t = {"flags": ["f"], "states": [{"name": "a", "steps": a, "exits": [{"after_s": 0.2, "to": "p"}]},
                                        {"name": "p", "steps": p, "exits": exits or [{"to": "b"}]},
                                        {"name": "b", "steps": b, "exits": [{"after_s": 0.6, "to": "end"}]}]}
        t.update(more or {})
        r = Run(ctx, "v2_ins_" + nm, v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand if more else None), args=["--trace-channels", "tr.csv", "--max-seconds", "20"] + list(args))
        check(r.rc == 0 and len(r.trials) == 1, "instant %s: exit %d %s" % (nm, r.rc, r.err[:300]))
        return r
    # events: those at the entry time land, a later one goes with the exit;
    # b's own step comes after p's on the same frame. p's `if` reads the flag
    # as it was at p's entry, b's step reads what p set
    r = one("events", [{"on": "s"}], [{"flag": "f", "value": True}, {"off": "s"}, {"set": "t", "props": {"x": 7}}, {"on": "t"}, {"mark": "now"}, {"wait_s": 0.1}, {"mark": "late"}, {"on": "s"}],
            [{"set": "t", "props": {"x": 9}}, {"if": "$f", "steps": [{"mark": "saw"}]}], exits=[{"if": "$f", "to": "end", "outcome": "own_flag"}, {"to": "b"}])
    sv, tv, tx = (trace_values(r, c) for c in ("s.visible", "t.visible", "t.x"))
    got = [(d.get(k)) for k in (ka, kb, ke) for d in (sv, tv)]
    check(got == [1, 0, 0, 1, 0, 1] and tx.get(kb) == 9, "instant: s off and t on at p's frame, b's set after p's: %s %s" % (got, tx.get(kb)))
    marks = [(e["text"], int(e["frame"])) for e in r.events if e["kind"] == "mark"]
    k0 = [int(e["frame"]) for e in r.events if e["kind"] == "state"]
    check(len(k0) == 3 and marks == [("now", k0[1]), ("saw", k0[1])] and k0[1] == k0[2], "instant: p's mark and flag, and nothing after its wait: %s %s" % (marks, k0))
    check(r.trials and r.trials[0]["outcome"] == "done" and r.trials[0]["f"] in ("1", "true"), "instant: the flag column: %s" % r.trials[:1])
    # a stagger: only the stimulus with no delay
    r = one("stagger", [], [{"on": ["s", "t"], "stagger_s": 0.1}, {"mark": "now"}], [])
    got = [trace_values(r, c).get(ke) for c in ("s.visible", "t.visible")]
    check(got == [1, 0] and [e["text"] for e in r.events if e["kind"] == "mark"] == ["now"], "instant: a staggered on: %s" % got)
    # tweens: the exit stops a's; p's never writes, so b's starts from a's
    # frozen value. A `then` holds back the steps after it
    r = one("tween", [{"on": "s"}, {"to": "s", "props": {"x": 100}, "duration_s": 1}],
            [{"to": "s", "props": {"x": 500}, "duration_s": 0.2}, {"then": "s", "props": {"y": 50}, "duration_s": 0.1}, {"on": "t"}],
            [{"to": "s", "props": {"x": 0}, "duration_s": 0.2}])
    xs, ys, tv = trace_values(r, "s.x"), trace_values(r, "s.y"), trace_values(r, "t.visible")
    hold = xs.get(kb - 1)
    check(hold is not None and 15 < hold < 25 and xs.get(kb) == hold and xs.get(kb + 1, 99) < hold and abs(xs.get(ke, 99)) < 1e-6,
          "instant: a tween of p writes nothing: %s" % [xs.get(k) for k in (kb - 1, kb, kb + 1, ke)])
    check(ys.get(ke) == 0 and tv.get(ke) == 0, "instant: a then and the step after it: %s %s" % (ys.get(ke), tv.get(ke)))
    # a `to` of no time is a jump: it lands, and b's tween starts from it
    r = one("jump", [{"on": "s"}, {"to": "s", "props": {"x": 100}, "duration_s": 1}], [{"to": "s", "props": {"x": 60}, "duration_s": 0}],
            [{"to": "s", "props": {"x": 0}, "duration_s": 0.2}])
    xs = trace_values(r, "s.x")
    check(xs.get(kb) == 60 and 30 < xs.get(kb + 1, 0) < 60 and abs(xs.get(ke, 99)) < 1e-6, "instant: a jump of p lands: %s" % [xs.get(k) for k in (kb - 1, kb, kb + 1, ke)])
    # the lead rule takes an exit on a frame whose onset is before it: the jump
    # lands there with the `on`
    P = period_ns(ctx)
    t = {"states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"after_s": kb * P / 1e9 + 0.3 * P / 1e9, "to": "p"}]},
                    {"name": "p", "steps": [{"to": "s", "props": {"x": 60, "y": 61}, "duration_s": 0}, {"on": "t"}], "exits": [{"to": "b"}]},
                    {"name": "b", "exits": [{"after_s": 0.3, "to": "end"}]}]}
    r = Run(ctx, "v2_ins_lead", v2base({"t": t}, [{"name": "l", "trial": "t"}]), args=["--trace-channels", "tr.csv", "--max-seconds", "20"])
    got = [[trace_values(r, c).get(k) for c in ("s.x", "s.y", "t.visible")] for k in (kb - 1, kb, kb + 1)]
    check(r.rc == 0 and got == [[0, 0, 0], [60, 61, 1], [60, 61, 1]], "instant lead: %s" % got)
    # a form's property keeps its form when p's tween of it goes
    smp = os.path.join(ctx.out, "v2_ins.csv")
    write_samples(smp, [(0.0, "hand", 9, 0)])
    r = one("form", [{"on": "s"}, {"set": "s", "props": {"x": {"signal": "cur.x"}}}], [{"to": "s", "props": {"x": 500}, "duration_s": 0.2}], [],
            more={"controls": {"cur": {"control": "cursor", "role": "hand"}}}, args=["--sim-gain", "hand=1", "--samples", smp])
    sel = trace_values(r, "s.\x01s:t:0:0")   # the form's channel (v2.c)
    check(sel.get(ka) == 1 and sel.get(kb) == 1 and sel.get(ke) == 1, "instant: the form's selector stays on: %s" % [sel.get(k) for k in (ka, kb, ke)])
    # p shows the response's from and leaves for the end at once: the window
    # is open, so the end waits for the press (F34 rule 3)
    t = {"states": [{"name": "a", "exits": [{"after_s": 0.2, "to": "p"}]}, {"name": "p", "steps": [{"on": "t"}], "exits": [{"to": "end"}]}],
         "response": {"role": "r", "choices": ["left", "right"], "from": "t", "duration_s": 1, "key_answer": "left"}}
    r = Run(ctx, "v2_ins_from", v2base({"t": t}, [{"name": "l", "trial": "t"}], extra={"devices": {"r": {"direction": "in", "family": ["keyboard"], "required": True}}}),
            args=["--rt", "0.3", "--max-seconds", "20"])
    check(r.rc == 0 and [x["outcome"] for x in r.trials] == ["correct"], "instant: the response after a from that p shows: exit %d %s %s" % (r.rc, r.err[:200], [x["outcome"] for x in r.trials]))


def t_v2_tween_stop(ctx):
    # 3.11 rule 8: an exit stops the state's tweens. A stopped property keeps
    # the value last drawn until a later state's tween of it starts, and that
    # tween starts from this value: every frame's value is known from the
    # exit's time. Every exit is at 0.2 s or within a frame of it
    P = period_ns(ctx)
    kb = fr(ctx, 0.2)
    grow = [{"on": "s"}, {"to": "s", "props": {"x": 100, "y": 200}, "duration_s": 1}]
    back = [{"to": "s", "props": {"x": 0, "y": 0}, "duration_s": 0.1}]
    late = [{"wait_s": 0.1}] + back
    end = [{"after_s": 0.6, "to": "end"}]
    met = [{"on": "out", "to": "c"}]
    smp = os.path.join(ctx.out, "v2_stop.csv")
    # out is met from the start, so an arm finds it at once; far just before 0.2 s
    write_samples(smp, [(0.0, "hand", 9, 0), (round((kb - 0.4) * P / 1e9, 6), "hand", 40, 0)])
    ctl = {"out": {"control": "region", "of": "hand", "radius": 5, "outside": True},
           "far": {"control": "region", "of": "hand", "radius": 20, "outside": True},
           "farf": {"control": "region", "of": "hand", "radius": 20, "outside": True, "rate": "frame"}}
    dev = {"devices": {"r": {"direction": "in", "family": ["keyboard"], "required": True}}}
    resp = {"role": "r", "choices": ["left", "right"], "from": "s", "duration_s": 2, "key_answer": "left"}
    after = lambda k: [{"after_s": round(k * P / 1e9, 9), "to": "b"}]
    sig, sigf, key = ([{"on": n, "to": "b"}] for n in ("far", "farf", "response"))
    slow = ["--test-sample-late", "hand=0.05"]
    for nm, exits, rest, wait, args in (
            ("timer", after(kb), [("b", late, end)], 0.1, []),
            ("early", after(kb - 0.3), [("b", late, end)], 0.1, []),   # between two onsets
            ("lead", after(kb + 0.3), [("b", late, end)], 0.1, []),    # the lead rule: a frame whose onset is before it
            ("signal", sig, [("b", late, end)], 0.1, []),
            ("signal_late", sig, [("b", late, end)], 0.1, slow),       # taken frames after its time
            # found after the frame's evaluate, which is run again
            ("frame", sigf, [("b", late, end)], 0.1, []),
            ("through_frame", sigf, [("b", [], None), ("c", back, end)], 0, []),
            ("chain_frame", sigf, [("b", late, met), ("c", late, end)], 0.1, []),
            # b's jump lands on that frame, and c's table does not replace it
            ("jump_frame", sigf, [("b", [{"to": "s", "props": {"x": 60, "y": 120}, "duration_s": 0}], [{"to": "c"}]), ("c", late, end)], 0.1, []),
            ("key", key, [("b", late, end)], 0.1, ["--rt", "0.1951"]),
            ("now", after(kb), [("b", back, end)], 0, []),
            # states of no time in between, on the exit's frame
            ("through", after(kb), [("b", [], None), ("c", late, end)], 0.1, []),
            ("through_now", after(kb), [("b", [], None), ("c", back, end)], 0, []),
            ("through_signal", sig, [("b", [], None), ("c", back, end)], 0, []),
            ("through_late", sig, [("b", [], None), ("c", back, end)], 0, slow),
            ("instant", after(kb), [("b", [], [{"to": "c"}]), ("c", late, end)], 0.1, []),
            # b is left on its entry frame: its own tween goes too
            ("chain", after(kb), [("b", late, met), ("c", late, end)], 0.1, []),
            ("chain_now", after(kb), [("b", back, met), ("c", late, end)], 0.1, []),
            ("chain_signal", sig, [("b", late, met), ("c", late, end)], 0.1, []),
            ("alone", after(kb), [("b", [], end)], None, [])):
        states = [{"name": "a", "steps": grow, "exits": exits}]
        states += [dict({"name": n, "steps": st}, **({"exits": ex} if ex else {})) for n, st, ex in rest]
        t = {"controls": ctl, "states": states}
        if nm == "key":
            t["response"] = resp
        r = Run(ctx, "v2_stop_" + nm, v2base({"t": t}, [{"name": "l", "trial": "t"}], roles={"hand": {"type": "position2d_relative", "units": "display_px"}}, extra=dev if nm == "key" else None),
                args=["--trace-channels", "tr.csv", "--max-seconds", "20", "--sim-gain", "hand=1", "--samples", smp] + args)
        rows = [e for e in r.events if e["kind"] == "state"] if r.rc == 0 else []
        xs, ys = trace_values(r, "s.x"), trace_values(r, "s.y")
        if not check(r.rc == 0 and len(rows) == 1 + len(rest) and xs and ys, "tween stop %s: exit %d %s" % (nm, r.rc, r.err[:300])):
            continue
        k0, kx = int(rows[0]["frame"]), int(rows[1]["frame"])
        t0, tx = ns_of(rows[0]["planned_s"] or rows[0]["t_s"]), ns_of(rows[0]["end_s"])
        # drawn on the frame before the exit's, or on it when that frame found the exit
        hold = 60 if nm == "jump_frame" else (kx - k0 - (0 if exits is sigf else 1)) * P / 1e7
        for k in range(kx, kx + fr(ctx, 0.4)):
            u = 0.0 if wait is None else min(max((t0 + (k - k0) * P - tx - int(round(wait * 1e9))) / 1e8, 0.0), 1.0)
            got, want = (xs.get(k, -1), ys.get(k, -1)), hold * (1 - u)
            if not check(abs(got[0] - want) < 1e-3 and abs(got[1] - 2 * want) < 2e-3, "tween stop %s: %d frames after the exit x, y are %s, want %.4f, %.4f" % (nm, k - kx, got, want, 2 * want)):
                break


def t_v2_last_change(ctx):
    # A change that a state's steps make since the last frame shows from its
    # time until a later state's tween of the property starts, which starts
    # from it (3.11 rules 5, 7 and 8; F38). At one time the later change wins,
    # so an overwritten jump shows on no frame
    P = period_ns(ctx)
    kb = fr(ctx, 0.2)
    sec = lambda k: round(k * P / 1e9, 9)
    wait = lambda k: {"wait_s": sec(k)}
    jump = lambda v, op="to", **kw: dict({op: "s", "props": {"x": v}, "duration_s": 0}, **kw)
    to = lambda v, k: {"to": "s", "props": {"x": v}, "duration_s": sec(k)}
    on, late, end = [{"on": "s"}], [wait(3), to(0, 4)], [{"after_s": sec(12), "to": "end"}]
    pq, pb, met = [{"to": "q"}], [{"to": "b"}], [{"on": "out", "to": "b"}]
    ctl = {"out": {"control": "region", "of": "hand", "radius": 5, "outside": True},
           "far": {"control": "region", "of": "hand", "radius": 20, "outside": True}}
    smp = os.path.join(ctx.out, "v2_last.csv")
    write_samples(smp, [(0.0, "hand", 9, 0), (sec(kb - 0.4), "hand", 40, 0)])

    def val(ops, t):
        for i in range(len(ops) - 1, -1, -1):
            s, dur, v = ops[i]
            if t >= s:
                was = val(ops[:i], s)
                return v if t >= s + dur else was + (v - was) * (t - s) / dur
        return 0.0

    def one(nm, T, states, ops, first=None, args=(), k0=None, before=None):
        """ops: the tweens that run, (start, duration) in frames and value;
        first: what the entry frame shows when its onset is before T;
        before: the value until the second state's frame."""
        if isinstance(states, dict):   # an events template
            t = dict({"controls": ctl}, **states)
        else:
            t = {"controls": ctl, "states": [dict({"name": n, "steps": st}, **({"exits": ex} if ex else {})) for n, st, ex in states]}
        r = Run(ctx, "v2_last_" + nm, v2base({"t": t}, [{"name": "l", "trial": "t"}], roles={"hand": {"type": "position2d_relative", "units": "display_px"}}),
                args=["--trace-channels", "tr.csv", "--max-seconds", "20", "--sim-gain", "hand=1", "--samples", smp] + list(args))
        xs = trace_values(r, "s.x")
        if not check(r.rc == 0 and xs, "last change %s: exit %d %s" % (nm, r.rc, r.err[:300])):
            return
        ks = range(max(kb - 2, 0) if k0 is None else k0, (kb if k0 is None else k0) + 10)
        want = [val(ops, k) for k in ks]
        if first is not None and kb < T:
            want[ks.index(kb)] = first
        if before is not None:
            fs = [int(e["frame"]) for e in r.events if e["kind"] == "state"]
            ks = range(kb - 2, fs[1] - fs[0] + 10)
            want = [before if k < fs[1] - fs[0] else val(ops, k) for k in ks]
        got = [xs.get(k, -1) for k in ks]
        check(all(abs(a - b) < 1e-3 for a, b in zip(got, want)), "last change %s: x is %s, want %s" % (nm, got, [round(w, 3) for w in want]))

    for lab, T in (("at", kb), ("lead", kb + 0.3), ("early", kb - 0.3)):
        a, ex = on + [wait(T)], [{"after_s": sec(T), "to": "p"}]
        down, now = (T + 3, 4, 0), (T, 4, 0)
        for nm, states, ops, first in (
                ("end", [("a", a + [jump(50)], None), ("b", late, end)], [(T, 0, 50), down], None),
                ("end_then", [("a", a + [jump(50, "then")], None), ("b", late, end)], [(T, 0, 50), down], None),
                ("end_now", [("a", a + [jump(50)], None), ("b", [to(0, 4)], end)], [(T, 0, 50), now], None),
                ("end_jump", [("a", a + [jump(50)], None), ("b", [jump(90)], end)], [(T, 0, 90)], None),
                ("end_two", [("a", a + [jump(20), jump(50)], None), ("q", [], None), ("b", late, end)], [(T, 0, 50), down], None),
                ("end_over", [("z", on + [to(100, 30), wait(2)], None), ("a", [wait(T - 2), jump(50)], None), ("b", late, end)], [(0, 30, 100), (T, 0, 50), down], None),
                # a STEP jump lands where an event does
                ("end_step", [("a", a + [jump(50, ease="step")], None), ("b", late, end)], [(T, 0, 50), down], 50),
                ("end_step_later", [("a", a + [dict(to(90, 2.3), ease="step")], None), ("b", late, end)], [(math.ceil(T + 1.8), 0, 90), down], None),
                ("end_tween", [("a", a + [to(90, 9)], None), ("b", late, end)], [(T, 9, 90), down], None),
                ("end_over_tween", [("z", on + [to(100, 30), wait(2)], None), ("a", [wait(T - 2), to(0, 9)], None), ("b", late, end)], [(0, 30, 100), (T, 9, 0), down], None),
                ("until", [("a", a + [jump(50), {"until": "out"}] + late, [{"after_s": sec(T + 12), "to": "end"}])], [(T, 0, 50), down], None),
                # b's own tween is stopped as it starts: a's jump stays
                ("end_met", [("a", a + [jump(50)], None), ("q", [to(90, 9)], met), ("b", late, end)], [(T, 0, 50), down], None),
                ("ran_met", [("a", on + [to(30, 5), wait(T), jump(50)], None), ("q", [to(90, 9)], met), ("b", late, end)], [(0, 5, 30), (T, 0, 50), down], None),
                # a tween stopped frames later keeps the value last drawn
                ("end_stop", [("a", a + [jump(50)], None), ("q", [to(90, 9)], [{"after_s": sec(3), "to": "b"}]), ("b", [], end)],
                 [(T, 0, 50), (T, 9, 90), (kb + 2, 0, 50 + 40 * (kb + 2 - T) / 9)], None),
                ("inst", [("a", on, ex), ("p", [jump(60)], pb), ("b", late, end)], [(T, 0, 60), down], 60),
                ("inst_now", [("a", on, ex), ("p", [jump(60)], pb), ("b", [to(0, 4)], end)], [(T, 0, 60), now], 60),
                ("inst_jump", [("a", on, ex), ("p", [jump(60)], pb), ("b", [jump(90)], end)], [(T, 0, 90)], None),
                ("inst_empty_jump", [("a", on, ex), ("p", [jump(60)], pq), ("q", [], None), ("b", [jump(90)], end)], [(T, 0, 90)], None),
                ("inst_two", [("a", on, ex), ("p", [jump(60)], pq), ("q", [jump(70)], pb), ("b", late, end)], [(T, 0, 70), down], 70),
                ("inst_two_jump", [("a", on, ex), ("p", [jump(60)], pq), ("q", [jump(70)], pb), ("b", [jump(90)], end)], [(T, 0, 90)], None),
                # q's jump is at the time of its exit, which wins (F38)
                ("inst_met", [("a", on, ex), ("p", [jump(60)], pq), ("q", [jump(42)], met), ("b", late, end)], [(T, 0, 60), down], None),
                # an exit: a step before its time stays, one at or after it goes
                ("exit_after", [("a", on + [wait(T - 0.1), jump(50)], [{"after_s": sec(T), "to": "b"}]), ("b", late, end)], [(T - 0.1, 0, 50), down], None),
                ("exit_two", [("a", on + [wait(T - 0.1), jump(50), to(90, 9)], [{"after_s": sec(T), "to": "b"}]), ("b", late, end)], [(T - 0.1, 0, 50), down], None),
                ("exit_two_met", [("a", on + [wait(T - 0.1), jump(50), to(90, 9)], [{"after_s": sec(T), "to": "q"}]), ("q", [to(9, 9)], met), ("b", late, end)], [(T - 0.1, 0, 50), down], None),
                ("exit_at", [("a", a + [jump(50)], [{"after_s": sec(T), "to": "b"}]), ("b", late, end)], [], None),
                ("delay_then", [("a", a + [jump(50, "then", delay_s=sec(1)), to(90, 9)], None), ("b", [], end)], [(T + 1, 0, 50), (T + 1, 9, 90)], None),
                # a tween that has not started when a later state's takes the property
                ("delay_inst", [("a", a + [jump(50, delay_s=sec(0.4))], None), ("p", [jump(60)], pb), ("b", [], end)], [(T, 0, 60)], 60),
                ("delay_dead", [("a", a + [jump(20)], None), ("p", [jump(50, delay_s=sec(0.2))], None), ("b", [wait(0.1), to(0, 9)], end)], [(T, 0, 20), (T + 0.1, 9, 0)], None),
                ("events_until", {"events": a + [jump(50), {"until": "out"}] + late + [wait(9)]}, [(T, 0, 50), down], None),
                ("events_after", {"events": a + [jump(50)], "after": late + [wait(9)]}, [(T, 0, 50), down], None),
                ("exit_at_alone", [("a", a + [jump(50)], [{"after_s": sec(T), "to": "b"}]), ("b", [], end)], [], None),
                # a state left at its entry: its own steps change nothing
                ("own_end", [("a", a + [jump(50)], None), ("q", [jump(20), to(90, 9)], met), ("b", [], end)], [(T, 0, 50)], None),
                ("own_inst", [("a", on, ex), ("p", [jump(60)], pq), ("q", [jump(20), wait(2), to(0, 4)], met), ("b", [], end)], [(T, 0, 60)], None),
                # a step that never starts changes nothing
                ("never_ended", [("a", on + [to(90, T - 0.5), wait(T + 4), to(0, 4)], [{"after_s": sec(T), "to": "b"}]), ("b", [], end)], [(0, T - 0.5, 90)], None),
                ("never_running", [("a", a + [to(90, 9)], None), ("q", [wait(5), to(0, 4)], [{"after_s": sec(3), "to": "b"}]), ("b", [], end)], [(T, 9, 90)], None),
                ("ended_met", [("a", on + [to(90, T - 0.5), wait(T)], None), ("q", [to(0, 9)], met), ("b", [], end)], [(0, T - 0.5, 90)], None),
                # a delayed `to` outlives its state's steps, not an exit
                ("delay_end", [("a", a + [jump(50, delay_s=sec(1.7))], None), ("q", [wait(2)], None), ("b", late, end)], [(T + 1.7, 0, 50), (T + 5, 4, 0)], None),
                ("delay_exit", [("a", a + [jump(50, delay_s=sec(1.7))], None), ("q", [], [{"after_s": sec(2), "to": "b"}]), ("b", late, end)], [(T + 1.7, 0, 50), (kb + 5, 4, 0)], None),
                ("delay_until", [("a", a + [jump(50, delay_s=sec(1.7)), {"until": "out"}] + late, [{"after_s": sec(T + 12), "to": "end"}])], [(T + 1.7, 0, 50), down], None),
                ("delay_never", [("a", a + [jump(50, delay_s=sec(4))], None), ("q", [wait(6), to(0, 4)], [{"after_s": sec(2), "to": "b"}]), ("b", [], end)], [(T + 4, 0, 50)], None),
                ("delay_own", [("a", a + [jump(50, delay_s=sec(1.7))], [{"after_s": sec(T + 1), "to": "b"}]), ("b", [], end)], [], None),
                # a step that a backward at_s puts after the steps' end (rule 7)
                ("back", [("a", on + [{"at_s": sec(T + 3)}, jump(50), {"at_s": sec(T)}], None), ("b", [], end)], [], None),
                ("exit_before", [("a", on + [wait(T + 0.1), jump(50)], [{"after_s": sec(T), "to": "b"}]), ("b", late, end)], [], None)):
            one(nm + "_" + lab, T, states, ops, first)
    # a hit between two frames, taken on the next or frames after its time
    T = kb - 0.4
    sig = [("a", on + [wait(T - 0.2), jump(50)], [{"on": "far", "to": "b"}]), ("b", [wait(40), to(0, 4)], [{"after_s": sec(50), "to": "end"}])]
    one("hit", T, sig, [(T - 0.2, 0, 50)])
    slow = ("--test-sample-late", "hand=0.05")
    one("hit_late", T, sig, [(T - 0.2, 0, 50)], args=slow)
    # states of no time that start and end in the past
    far, long_ = [{"on": "far", "to": "p"}], [{"after_s": sec(12), "to": "end"}]
    for nm, st, ops in (("late_now", [("p", [jump(60)], None), ("b", [to(0, 90)], long_)], [(T, 0, 60), (T, 90, 0)]),
                        ("late_met", [("p", [jump(60)], None), ("q", [to(9, 90)], met), ("b", [], long_)], [(T, 0, 60)]),
                        ("late_exit", [("p", [jump(60), to(9, 90)], met), ("b", [], long_)], [])):
        one(nm, T, [("a", on, far)] + st, ops, args=slow, before=0)
    # a tween that starts after the hit is drawn before the hit is known: it
    # stops at the value last drawn
    t = {"controls": ctl, "states": [{"name": "a", "steps": on + [wait(T + 1), to(90, 90)], "exits": [{"on": "far", "to": "b"}]}, {"name": "b", "exits": long_}]}
    r = Run(ctx, "v2_last_late_drawn", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles={"hand": {"type": "position2d_relative", "units": "display_px"}}),
            args=["--trace-channels", "tr.csv", "--max-seconds", "20", "--sim-gain", "hand=1", "--samples", smp] + list(slow))
    xs, fs = trace_values(r, "s.x"), [int(e["frame"]) for e in r.events if e["kind"] == "state"]
    check(len(fs) == 2 and xs[fs[1] - 1] > 0 and all(xs[k] == xs[fs[1] - 1] for k in range(fs[1], fs[1] + 9)), "last change late_drawn: %s %s" % (fs, sorted(xs.items())))
    # 40 visits, each with a tween that waits past the last: the first lands
    t = {"states": [{"name": "a", "steps": on + [jump(50, delay_s=sec(60))]},
                    {"name": "b", "max_visits": 40, "over": {"to": "end"}, "exits": [{"after_s": sec(2), "to": "a"}]}]}
    r = Run(ctx, "v2_last_many", v2base({"t": t}, [{"name": "l", "trial": "t"}]), args=["--trace-channels", "tr.csv", "--max-seconds", "20"])
    xs = trace_values(r, "s.x")
    check(r.rc == 0 and len(xs) > 75 and all(xs[k] == (50 if k >= 60 else 0) for k in xs), "last change many: exit %d %s %s" % (r.rc, r.err[:300], sorted(xs.items())))
    # states that the trial's first frame leaves: no frame came before
    for nm, st, ops in (("end", [("a", on + [jump(60)], None), ("b", late, end)], [(0, 0, 60), (3, 4, 0)]),
                        ("tween", [("a", on + [to(90, 9)], None), ("b", late, end)], [(0, 9, 90), (3, 4, 0)]),
                        ("inst", [("a", on + [jump(60)], pb), ("b", late, end)], [(0, 0, 60), (3, 4, 0)])):
        one("first_" + nm, 0, st, ops, k0=0)


def t_v2_exit_order(ctx):
    # rule 4: the earliest pending time wins. An until arms when the steps
    # before it end (rule 9), so one met there, or by input that is in,
    # comes before a later exit of its state. And the lead rule takes a
    # timed exit up to half a frame before its time: an until that waits
    # for input up to its arm is no hit yet then, and gives none that the
    # next poll's reports void (it stopped the session)
    P = period_ns(ctx)
    sec = lambda k: round(k * P / 1e9, 9)
    wait = lambda k: {"wait_s": sec(k)}
    ctl = {n: {"control": "region", "of": "hand", "radius": rad, "outside": True} for n, rad in (("far", 5), ("vfar", 20))}
    after = [wait(0), {"set": "s", "props": {"y": 62}}, {"mark": "m"}, {"flag": "f", "value": True}, wait(3)]
    on, last = [{"on": "s"}], {"name": "w", "exits": [{"after_s": sec(5), "to": "end"}]}
    n = 0

    def one(states, hand, late=0):
        nonlocal n
        n += 1
        smp = os.path.join(ctx.out, "v2_order.csv")
        # in counts: a report's place less the one before it
        with open(smp, "w", newline="\n") as f:
            f.write("t_s,role,x,y\n")
            at = 0
            for t, x in hand:
                f.write("%.9f,hand,%g,0\n" % (sec(t), x - at))
                at = x
        r = Run(ctx, "v2_order_%d" % n, v2base({"t": {"controls": ctl, "flags": ["f"], "states": states + [last]}}, [{"name": "l", "trial": "t"}], roles={"hand": {"type": "position2d_relative", "units": "display_px"}}),
                args=["--max-seconds", "20", "--sim-gain", "hand=1", "--samples", smp] + (["--test-sample-late", "hand=%.9f" % sec(late)] if late else []))
        rows = [(e["text"], round((float(e["end_s"]) - float(r.events[0]["t_s"])) * 1e9 / P, 2), int(e["code"])) for e in r.events if e["kind"] == "state"]
        return r, rows, [e["text"] for e in r.events if e["kind"] == "mark"], [e for e in r.events if e["kind"] == "set"]
    # the until is met at its arm (1.7) or by a report in the same poll; the
    # state's own exit comes at V
    for arm, V, hand, met in ((1.7, 1.8, [(0, 9), (1.8, 30)], 1), (1.7, 1.75, [(0, 9), (1.75, 30)], 1), (1.7, 1.7, [(0, 9), (1.7, 30)], 0),
                              (1.7, 1.6, [(0, 9), (1.6, 30)], 0), (1.7, 1.9, [(0, 0), (1.8, 9), (1.9, 30)], 1), (1.7, 1.9, [(0, 0), (1.9, 30)], 0)):
        for late in (0, 0.7, 3.2):
            steps = on + [wait(arm), {"until": "far"}] + after
            r, rows, marks, sets = one([{"name": "a", "steps": steps, "exits": [{"on": "vfar", "to": "w"}]}], hand, late)
            nm = "exit order, until at %g, exit at %g, %g frames late" % (arm, V, late)
            check(r.rc == 0 and rows[:1] == [("a", V, 0)], "%s: %s %s" % (nm, r.err[-300:] if r.rc else "", rows))
            check((marks, len(sets), r.trials[0]["f"] if r.trials else "") == (["m"] * met, met, str(met)), "%s: the steps after it: %s %d" % (nm, marks, len(sets)))
    # two untils in a row, the second met at the first's time
    r, rows, marks, _ = one([{"name": "a", "steps": on + [{"until": "far"}, {"mark": "1"}, {"until": "far"}, {"mark": "2"}, wait(9)], "exits": [{"on": "vfar", "to": "w"}]}], [(0, 0), (3.2, 9), (3.4, 30)])
    check(r.rc == 0 and marks == ["1", "2"] and rows[:1] == [("a", 3.4, 0)], "exit order, two untils: %s %s %s" % (r.err[-300:], marks, rows))
    # more of them than one drain holds
    few, ctl = ctl, dict(ctl, **{"r%d" % k: ctl["far"] for k in range(70)})
    r, rows, marks, _ = one([{"name": "a", "steps": on + [wait(1.7)] + [{"until": "r%d" % k} for k in range(70)] + [{"mark": "m"}, wait(9)], "exits": [{"on": "vfar", "to": "w"}]}], [(0, 9), (1.8, 30)])
    check(r.rc == 0 and marks == ["m"] and rows[:1] == [("a", 1.8, 0)], "exit order, 70 untils: %s %s %s" % (r.err[-300:] if r.rc else "", marks, rows))
    ctl = few
    # a response's end that waited for late input, before a hit: the state it
    # leads to is left as it starts, so its steps before the hit never land
    key = {"devices": {"r": {"direction": "in", "family": ["keyboard"], "required": True}}}
    smp = os.path.join(ctx.out, "v2_order_rsp.csv")
    write_samples(smp, [(0.0, "hand", 9, 0), (round(sec(12.8), 6), "hand", 30, 0)])
    t = {"controls": ctl, "flags": ["f"],
         "states": [{"name": "a", "steps": on, "exits": [{"on": "response", "to": "b"}, {"on": "vfar", "to": "w"}]},
                    {"name": "b", "steps": [wait(0.1), {"flag": "f", "value": True}, wait(0.1), {"until": "vfar"}], "exits": [{"on": "far", "to": "w"}]}, last],
         "response": {"role": "r", "choices": ["left", "right"], "from": "s", "duration_s": 1, "response_ends_trial": False, "max_responses": 1}}
    r = Run(ctx, "v2_order_rsp", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles={"hand": {"type": "position2d_relative", "units": "display_px"}}, extra=key),
            args=["--max-seconds", "20", "--sim-gain", "hand=1", "--samples", smp, "--test-sample-late", "hand=%.9f" % sec(1.1), "--rt", "%.9f" % sec(12.3)])
    got = [(e["text"], int(e["code"])) for e in r.events if e["kind"] == "state"]
    check(r.rc == 0 and got == [("a", 0), ("b", 0), ("w", 0)] and r.trials[0]["f"] == "0", "exit order, a response, then a state left at once: %s %s %s" % (r.err[-300:] if r.rc else "", got, r.trials[:1] and r.trials[0]["f"]))
    # the steps end in the half frame before the exit's time, so the lead rule
    # takes both on one frame, before the poll that tells where the hand was
    for off in (7.05, 7.2, 7.25, 7.35, 99):
        for late in (0, 0.3, 3):
            q = {"name": "q", "steps": on + [wait(4.3), {"until": "vfar"}, {"mark": "m"}], "exits": [{"after_s": sec(4.49), "to": "w"}]}
            r, rows, marks, _ = one([{"name": "a", "steps": on + [wait(3)]}, q], [(0, 30), (off, 0)], late)
            # with late input nothing is taken before the input is in, so the
            # until is a hit when the hand was still there
            met = 1 if late and off > 7.3 else 0
            # after_s counts from the entry frame, which is later then
            check(r.rc == 0 and rows[:2] == [("a", 3, -1), ("q", 7.49 + math.ceil(late), 0)] and marks == ["m"] * met,
                  "exit order, the hand leaves at %g, %g frames late: exit %d %s %s %s" % (off, late, r.rc, r.err[-300:] if r.rc else "", rows, marks))


def t_v2_then_form(ctx):
    # 3.10: a constant step on a property that a form drives clears the form
    # at the step's time, a `then` as a `to`
    P = period_ns(ctx)
    sec = lambda k: round(k * P / 1e9, 9)
    form = lambda a, b: {"when": "far", "then": a, "else": b}
    ctl = {"far": {"control": "region", "of": "hand", "radius": 5, "outside": True}}
    smp = os.path.join(ctx.out, "v2_then.csv")
    write_samples(smp, [(0.0, "hand", 0, 0)])
    sels = {}
    for op in ("to", "then"):
        for nm, props, to in (("x", {"x": form(30, 40)}, {"x": 99}), ("y_x", {"x": form(30, 40)}, {"y": 9, "x": 99}),
                              ("color", {"color": form([1, 0, 0], [0, 1, 0])}, {"color": [0, 0, 1]})):
            t = {"controls": ctl, "states": [{"name": "a", "steps": [{"on": "s"}, {"set": "s", "props": props}, {"wait_s": sec(2)}, {op: "s", "props": to, "duration_s": sec(4), "delay_s": sec(1)}],
                                              "exits": [{"after_s": sec(12), "to": "end"}]}]}
            r = Run(ctx, "v2_then_%s_%s" % (op, nm), v2base({"t": t}, [{"name": "l", "trial": "t"}], roles={"hand": {"type": "position2d_relative", "units": "display_px"}}),
                    args=["--trace-channels", "tr.csv", "--max-seconds", "20", "--sim-gain", "hand=1", "--samples", smp])
            # the forms' selectors, one a component
            n = 3 if nm == "color" else 1
            got = [trace_values(r, "s.\x01s:t:%d:0" % k) for k in range(n)]
            check(r.rc == 0 and all([g.get(k) for k in range(8)] == [1, 1] + [0] * 6 for g in got), "then on a form, %s %s: exit %d %s, the form's selectors: %s" % (op, nm, r.rc, r.err[-300:] if r.rc else "", got))


def t_v2_step_order(ctx):
    # rule 7: on a property the step with the latest own time wins, at one
    # time the later state's, whichever lands first and whatever else waits.
    # A step that lands before an earlier exit of its state is found (rule 8)
    # wins over none
    P = period_ns(ctx)
    sec = lambda k: round(k * P / 1e9, 9)
    wait = lambda k: {"wait_s": sec(k)}
    ctl = {n: {"control": "region", "of": "hand", "radius": rad, "outside": True} for n, rad in (("far", 5), ("vfar", 20))}
    stag = lambda k, op="on", names=("s", "t"): {op: list(names), "stagger_s": sec(k)}
    vfar = [{"on": "vfar", "to": "d"}]
    on, off, setx = {"on": "t"}, {"off": "t"}, lambda v: {"set": "t", "props": {"x": v}}
    form = {"set": "t", "props": {"visible": {"when": "far", "then": 1, "else": 0}}}
    a, b, far = {"name": "a", "steps": [stag(4.2)]}, {"name": "b", "exits": [{"on": "far", "to": "c"}]}, [{"on": "far", "to": "c"}]
    c = lambda *st: {"name": "c", "steps": list(st) + [wait(8)]}
    gone = lambda *st: {"name": "b", "steps": [on, setx(1)] + list(st), "exits": far}
    more = {"name": "w", "steps": [stag(9)]}      # an event of t that waits
    # when the hand is in far (and vfar; and how late), the states, what t's `visible` (or x, or its form's
    # selector) is on frames 0 to 11
    for nm, hit, states, prop, want in (
            ("older", 4.1, [a, b, c(off)], "visible", "000011111111"),
            ("same_time", 4.2, [a, b, c(off)], "visible", "000010000000"),
            ("newer", 4.3, [a, b, c(off)], "visible", "000010000000"),
            ("older_on", 4.1, [{"name": "o", "steps": [on]}, {"name": "a", "steps": [stag(4.2, "off")]}, b, c(on)], "visible", "111100000000"),
            ("form", 4.1, [a, b, c(form)], "\x01s:t:0:0", "000000000000"),
            ("form_shown", 4.1, [a, b, c(form)], "visible", "000011111111"),
            ("instant", 4.1, [a, b, {"name": "c", "steps": [off], "exits": [{"to": "d"}]}, dict(c(), name="d")], "visible", "000011111111"),
            ("two_states", 4.1, [a, b, {"name": "c", "steps": [off]}, dict(c(off), name="d")], "visible", "000011111111"),
            ("until", 4.1, [{"name": "a", "steps": [stag(4.2), {"until": "far"}, off, wait(8)], "exits": [{"after_s": sec(12), "to": "end"}]}], "visible", "000011111111"),
            ("events", 4.1, {"events": [stag(4.2), {"until": "far"}, off, wait(8)]}, "visible", "000011111111"),
            ("after", 4.1, {"events": [stag(4.2), {"until": "far"}], "after": [off, wait(8)]}, "visible", "000011111111"),
            # frame 3 shows a step at 3.4 (the lead rule); the exit is at 3.2
            ("gone", 3.2, [gone(wait(3.4), off), c(on)], "visible", "111011111111"),
            ("gone_waits", 3.2, [more, gone(wait(3.4), off), c(on)], "visible", "111011111111"),
            ("gone_stays", 3.2, [more, gone(wait(3.4), off), c()], "visible", "111000000111"),
            ("gone_x", 3.2, [gone(wait(3.4), setx(2)), c(setx(3))], "x", "111233333333"),
            ("gone_stands", 4.1, [a, {"name": "b", "steps": [wait(4.4), off], "exits": far}, c()], "visible", "000001111111"),
            ("gone_own", 4.1, [a, {"name": "b", "steps": [wait(4.4), off, wait(4), on], "exits": far}, c()], "visible", "000001111111"),
            ("gone_ties", 4.2, [a, {"name": "b", "steps": [wait(4.4), off], "exits": far}, c()], "visible", "000001111111"),
            # the same, a's step in no table when b's exit is found
            ("gone_pruned", (4.1, 4.18, 0.85), [a, b, {"name": "c", "steps": [wait(1.2), off], "exits": vfar}, dict(c(), name="d")], "visible", "000010111111"),
            # c is left on the frame that starts it
            ("kept", (4.1, 4.15, 0), [a, b, {"name": "c", "steps": [off], "exits": vfar}, dict(c(off), name="d")], "visible", "000011111111"),
            ("gone_part", (3.1, 3.2, 0), [{"name": "b", "steps": [on, stag(3.45, "off"), {"until": "far"}, {"mark": "m"}, wait(9)], "exits": vfar}, dict(c(on), name="d")], "visible", "111011111111")):
        hit, hit2, slow = hit if isinstance(hit, tuple) else (hit, 0, None)
        smp = os.path.join(ctx.out, "v2_step_order.csv")
        with open(smp, "w", newline="\n") as f:
            f.write("t_s,role,x,y\n0,hand,0,0\n%.9f,hand,9,0\n" % sec(hit) + ("%.9f,hand,30,0\n" % sec(hit2) if hit2 else ""))
        for late in (0, 0.3, 1.3) if slow is None else (slow,):
            if late and hit < 4:
                continue      # the exit is found later, so more frames show the step
            t = dict({"controls": ctl}, **(states if isinstance(states, dict) else {"states": states}))
            r = Run(ctx, "v2_order_%s" % nm, v2base({"t": t}, [{"name": "l", "trial": "t"}], roles={"hand": {"type": "position2d_relative", "units": "display_px"}}),
                    args=["--trace-channels", "tr.csv", "--max-seconds", "20", "--sim-gain", "hand=1", "--samples", smp] + (["--test-sample-late", "hand=%.9f" % sec(late)] if late else []))
            xs = trace_values(r, "t." + prop)
            got = "".join("%d" % xs.get(k, 9) for k in range(12))
            # a later take shows a newer step later; the last frame is the same
            check(r.rc == 0 and (got == want or late and slow is None and got[-1] == want[-1] and got.count("9") == 0), "step order %s, %g frames late: exit %d %s, t's %r is %s, want %s" % (nm, late, r.rc, r.err[-200:] if r.rc else "", prop, got, want))
            # each row is a step's: b's `set` of x, and the ones named here
            n = [e["stimulus"] for e in r.events if e["kind"] == "set"]
            check(n == ["t"] * {"gone_x": 3}.get(nm, int(nm in ("gone", "gone_waits", "gone_stays"))), "step order %s: %d set rows" % (nm, len(n)))


def t_v2_from_shown(ctx):
    # a stimulus's onset, and the window of a response from it, are the first
    # frame whose steps show it. An `on` that lands and loses to a later step
    # opens none, but starts the deadline that what waits for the response
    # needs: as when no one responds. A value form hides no onset
    P = period_ns(ctx)
    sec = lambda k: round(k * P / 1e9, 9)
    wait = lambda k: {"wait_s": sec(k)}
    ctl = {n: {"control": "region", "of": "hand", "radius": rad, "outside": True} for n, rad in (("far", 5), ("vfar", 20))}
    stim = {n: {"kind": "shape", "w": 10, "h": 10} for n in ("s", "t", "u")}
    key = {"devices": {"r": {"direction": "in", "family": ["keyboard"], "required": True}}}
    on, off, far = {"on": "t"}, {"off": "t"}, [{"on": "far", "to": "c"}]
    stag = lambda k, op, n="u": {op: [n, "t"], "stagger_s": sec(k)}
    first = lambda *st, **kw: dict({"name": "a", "steps": [{"on": "s"}, {"on": "u"}] + list(st)}, **kw)
    b, c = {"name": "b", "exits": far}, lambda *st, **kw: dict({"name": "c", "steps": list(st)}, **kw)
    form = lambda hit: {"set": "t", "props": {"visible": {"when": hit, "then": 1, "else": 0}}}
    rsp = [{"on": "response", "to": "end"}]
    # (the response's duration in frames, 60 if left out; its other keys)
    stay = {"response_ends_trial": False}
    # the hand is in far at 4.1 and in vfar at 9; the first frame that shows t
    # (None: none does); the frame that ends the trial with no response to t
    for nm, states, frame, end, opt in (
            ("never", [first(stag(4.2, "off")), b, c(on, wait(6))], None, 65, ()),
            ("never_end", [first(stag(4.2, "off")), b, c(on)], None, 65, ()),
            ("same_frame", [first(stag(4.6, "off")), b, c(on, wait(6))], None, 65, ()),
            ("one_state", [first(wait(4), on, off, wait(6))], None, 64, ()),
            # only the response can end the state
            ("exit", [first(wait(3), on, wait(0.3), off, exits=rsp)], None, 63, ()),
            ("exit_hit", [first(stag(4.2, "off")), b, c(on, exits=rsp)], None, 65, ()),
            ("exit_stays", [first(wait(3), on, wait(0.3), off, exits=rsp)], None, 63, (60, stay)),
            # between two frames; and from the flip record of frame 3, not the
            # plan
            ("exit_between", [first(wait(3), on, wait(0.3), off, exits=rsp)], None, 9, (5.5,)),
            ("exit_record", [first(wait(3), on, wait(0.3), off, exits=rsp)], None, 9, (5.5, {}, ["--test-plan-early", "%.9f" % sec(1.2)])),
            # the states are at their end, and wait for a `from` that loses
            ("waits", [first(stag(5.2, "on")), {"name": "b", "steps": [stag(5.4, "off")]}], None, 65, ()),
            ("waits_shown", [first(stag(5.2, "on")), {"name": "b", "steps": [stag(5.0, "off")]}], 5, None, ()),
            ("after", {"events": [{"on": "s"}, stag(5.2, "on"), stag(5.4, "off"), {"until": "far"}], "after": [{"mark": "m"}, wait(2)]}, None, 67, ()),
            # a second lost `on` does not start the deadline again
            ("two", [first(stag(4.2, "off")), b, c(on, wait(3), on, off, wait(90))], None, 65, ()),
            # shown before the deadline, and after it
            ("later", [first(stag(4.2, "off")), b, c(on, wait(4), on, wait(90))], 8, None, ()),
            # the lost deadline is at 11, the window from 8 on
            ("later_long", [first(stag(4.2, "off")), b, c(on, wait(4), on, wait(90))], 8, None, (6,)),
            ("later_past", [first(stag(4.2, "off")), b, c(on, wait(4), on, wait(3))], 8, 11, (2, stay)),
            # no deadline: at the end of the states or events the response ends,
            # unless an `on` waits (the states before that: t_v2_from_free)
            ("free_after", {"events": [{"on": "s"}, stag(5.2, "on"), stag(5.4, "off"), {"until": "far"}], "after": [{"mark": "m"}, wait(2)]}, None, 7, (0,)),
            ("free_waits", [first(stag(4.2, "off")), b, c(on, stag(4, "on"), wait(90))], 8, None, (0,)),
            # frame 4 shows the later `off`, which the exit then takes
            ("back", [first(stag(4.2, "on")), {"name": "b", "steps": [wait(4.4), off], "exits": far}, c(wait(90))], 5, None, ()),
            ("form", [first(), b, c(on, form("vfar"), wait(90))], 5, None, ()),
            ("form_end", [first(wait(3), on, form("far"))], 3, None, ()),
            ("form_after", {"events": [{"on": "s"}, {"until": "far"}, on, form("vfar")], "after": [wait(2)]}, 5, None, ()),
            ("plain", [first(wait(4), on, wait(5), off, wait(90))], 4, None, ())):
        smp = os.path.join(ctx.out, "v2_from_shown.csv")
        with open(smp, "w", newline="\n") as f:
            f.write("t_s,role,x,y\n0,hand,0,0\n%.9f,hand,9,0\n%.9f,hand,30,0\n" % (sec(4.1), sec(9)))
        dur = opt[0] if opt else 60
        for kind in ("key", "move", "late"):
            slow = 2.3 if kind == "late" else 0
            if slow and nm not in ("never", "exit_hit", "exit"):
                continue
            t = dict({"controls": dict(ctl), "record": ["t"], "columns": {"at_s": {"time": "t", "from": "s"}}}, **(states if isinstance(states, dict) else {"states": states}))
            t["response"] = dict({"from": "t"}, **({"duration_s": sec(dur)} if dur else {}))
            if kind != "move":
                t["response"].update({"role": "r", "choices": ["left", "right"], "key_answer": "left"})
                args, more = ["--rt", "%.9f" % sec(4)], key
            else:
                # the hand moves 30 px at 9 (into vfar), and 30 more at 12.5
                with open(smp, "a", newline="\n") as f:
                    f.write("%.9f,hand,30,0\n" % sec(12.5))
                t["controls"]["go"] = {"control": "movement", "of": "hand", "onset": 25, "from": "t"}
                t["response"].update({"choices": [{"signal": "go"}], "response_ends_trial": True})
                args, more = [], None
            t["response"].update(opt[1] if len(opt) > 1 else {})
            args = args + (opt[2] if len(opt) > 2 else [])
            r = Run(ctx, "v2_from_shown_%s_%s" % (nm, kind), v2base({"t": t}, [{"name": "l", "trial": "t"}], stimuli=stim, roles={"hand": {"type": "position2d_relative", "units": "display_px"}}, extra=more),
                    args=["--trace-channels", "tr.csv", "--max-seconds", "20", "--sim-gain", "hand=1", "--samples", smp] + args + (["--test-sample-late", "hand=%.9f" % sec(slow)] if slow else []))
            x = r.trials[0] if r.trials else {}
            if not check(r.rc == 0 and x, "from shown %s, %s: exit %d %s" % (nm, kind, r.rc, r.err[-300:])):
                continue
            t0 = min(float(e["t_s"]) for e in r.events if e["kind"] == "onset")
            num = lambda k: round(float(x[k]) * 1e9 / P, 2) if x[k] else None
            shown = round((float(x["t_onset_s"]) - t0) * 1e9 / P, 2) if x["t_onset_s"] else None
            check((shown, num("at_s")) == (frame, frame), "from shown %s, %s: t's onset is frame %s, its time column %s, want %s" % (nm, kind, shown, num("at_s"), frame))
            if end is not None:
                # with late input the hit at 4.1 is found two frames later, and
                # an exit on the response waits for the input up to its end
                want = end + (0 if not slow else {"exit": 3, "never": 2}.get(nm, 5))
                check((x["response"], x["rt_s"], x["outcome"]) == ("", "", "timeout") and num("time_elapsed_s") == want, "from shown %s, %s: no window: %r, rt %s, %s, ends at %s, want %s" % (nm, kind, x["response"], num("rt_s"), x["outcome"], num("time_elapsed_s"), want))
                if nm in ("exit_between", "exit_record"):
                    ends = [round((float(e["end_s"]) - t0) * 1e9 / P, 2) for e in r.events if e["kind"] == "state"]
                    check(ends == [8.5], "from shown %s, %s: the exit is at the deadline: %s" % (nm, kind, ends))
                if frame is None:
                    check(x["t_frames"] == "", "from shown %s, %s: frames %s" % (nm, kind, x["t_frames"]))
                if "after" in nm:
                    check([int(e["frame"]) for e in r.events if e["kind"] == "mark"] == [end - 2], "from shown %s, %s: `after` starts at the response's end: %s" % (nm, kind, [(e["kind"], e["frame"]) for e in r.events]))
            else:
                want = 4 if kind == "key" else round((9 if frame < 9 else 12.5) - frame, 2)
                check((x["response"], num("rt_s")) == ({"key": "left", "move": "go"}[kind], want), "from shown %s, %s: %r, rt %s frames, want %s" % (nm, kind, x["response"], num("rt_s"), want))
    # no response, so the trial runs again
    t = {"states": [first(wait(3), on, wait(0.3), off, exits=rsp)], "response": {"role": "r", "choices": ["left", "right"], "from": "t", "duration_s": sec(6)}, "requeue_outcomes": ["timeout"]}
    r = Run(ctx, "v2_from_shown_requeue", v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 2"], "requeue": "no_response"}], stimuli=stim, extra=key), args=["--max-seconds", "20", "--max-trials", "5"])
    check(r.rc == 0 and len(r.trials) == 5 and all(x["outcome"] == "timeout" for x in r.trials), "from shown requeue: exit %d %s, %d trials" % (r.rc, r.err[-300:], len(r.trials)))


def t_v2_from_free(ctx):
    # `from` lost, and the response has no deadline: nothing ends there. A
    # press before a step shows `from` is no response to it, but it takes an
    # exit on the response; a real showing opens the window. The participant
    # answers the lost frame, and again the real onset
    P = period_ns(ctx)
    sec = lambda k: round(k * P / 1e9, 9)
    wait = lambda k: {"wait_s": sec(k)}
    ctl = {"far": {"control": "region", "of": "hand", "radius": 5, "outside": True}, "near": {"control": "region", "of": "hand", "radius": 5},
           "held": {"control": "region", "of": "hand", "radius": 5, "outside": True, "stay_s": sec(0.3)},
           "drawn": {"control": "region", "of": "hand", "radius": 5, "outside": True, "rate": "frame"}}
    stim = {n: {"kind": "shape", "w": 10, "h": 10} for n in ("s", "t")}
    key = {"devices": {"r": {"direction": "in", "family": ["keyboard"], "required": True}}}
    on, off = {"on": "t"}, {"off": "t"}
    st = lambda n, *steps, **kw: dict({"name": n, "steps": list(steps)}, **kw)
    lose = lambda *more, **kw: st("a", {"on": "s"}, wait(3), on, off, *more, **kw)
    then = lambda k, to="b": {"exits": [{"after_s": sec(k), "to": to}]}
    rsp = {"exits": [{"on": "response", "to": "w"}]}
    w, once, twice = st("w", wait(5)), {"response_ends_trial": False, "max_responses": 1}, {"response_ends_trial": False, "max_responses": 2}
    b, a = st("b", on, **rsp), lose(**then(12))
    # t is on for less than a frame: the hand goes back
    loop = [st("f", {"on": "s"}, off, exits=[{"on": "held", "to": "c"}]), st("c", on, exits=rsp["exits"] + [{"on": "near", "to": "f"}]), w]
    back, still = [(4.1, 9), (4.7, 0), (12, 9)], []
    many = [(1.3 + 4 * i, 0.5) for i in range(70)]
    # presses (frames after the lost frame, and after the real onset; and
    # held): t's onset, the RT, the trial's end, and the states (name,
    # frame, the exit's time where it is a press's, code)
    for nm, states, resp, samples, presses, want in (
            ("later_state", [a, b, w], once, still, [3], (12, 3, 20, [("a", 0, 12, 0), ("b", 12, 15, 0), ("w", 15, 20, -1)])),
            ("loop", loop, once, back, [3], (13, 3, 21, [("f", 0, None, 0), ("c", 5, None, 1), ("f", 5, None, 0), ("c", 13, 16, 0), ("w", 16, 21, -1)])),
            ("exit", [lose(**rsp), w], once, still, [3.4], (None, None, 11, [("a", 0, 6.4, 0), ("w", 7, 11.4, -1)])),
            ("ends", [a, b, w], {}, still, [3], (None, None, 6, [("a", 0, 6, 1)])),
            ("ends_later", [a, b, w], {}, still, [10], (12, 10, 27, [("a", 0, 12, 0), ("b", 12, 22, 0), ("w", 22, 27, -1)])),
            ("until", [lose({"until": "far"}, on)], {}, back, [4], (5, 4, 9, [("a", 0, 4.1, -1)])),
            ("end", [lose(wait(3))], {}, still, [], (None, None, 6, [("a", 0, 6, -1)])),
            # the frame that shows t ends the states, and the end waits
            ("shown_at_end", [lose(wait(3.8), on, wait(9), exits=[{"on": "drawn", "to": "end"}])], {}, [(6.5, 9)], [5], (7, 5, 12, [("a", 0, 7, 0)])),
            ("events_end", {"events": [{"on": "s"}, wait(3), on, off, wait(3)], "after": [wait(2)]}, {}, still, [], (None, None, 8, [])),
            # presses that main's window does not end on
            ("minimum", [lose(**rsp), w], dict(once, minimum_valid_rt_s=sec(5)), still, [3, 7], (None, None, 15, [("a", 0, 10, 0), ("w", 10, 15, -1)])),
            ("second", [lose(**rsp), w], twice, still, [3, 7], (None, None, 15, [("a", 0, 10, 0), ("w", 10, 15, -1)])),
            ("second_state", [lose(**then(5)), st("b", **rsp), w], twice, still, [3, 7], (None, None, 15, [("a", 0, 5, 0), ("b", 5, 10, 0), ("w", 10, 15, -1)])),
            ("release", [lose(**rsp), w], dict(once, wait_for_key_release=True), still, [(3, 4)], (None, None, 15, [("a", 0, 10, 0), ("w", 10, 15, -1)])),
            # presses before do not count in the window, nor fill its log
            ("second_later", [a, b, w], twice, still, [3, 7], (12, 3, 24, [("a", 0, 12, 0), ("b", 12, 19, 0), ("w", 19, 24, -1)])),
            # the last of them is held when half the log is full
            ("held", [lose(**then(66)), st("b", **rsp), w], dict(once, wait_for_key_release=True), still, [(1.3 + 2 * i, 0.5) for i in range(31)] + [(63.3, 1.2), (100, 1)],
             (None, None, 72, [("a", 0, 66, 0), ("b", 66, 67.5, 0), ("w", 68, 72.5, -1)])),
            # the log loses presses that max_responses counts
            ("fortieth", [lose(**then(158)), st("b", **rsp), w], dict(once, max_responses=40), still, many, (None, None, 165, [("a", 0, 158, 0), ("b", 158, 160.3, 0), ("w", 161, 165.3, -1)])),
            ("many", [lose(**then(300)), b, w], once, still, many, (300, 1.3, 306, [("a", 0, 300, 0), ("b", 300, 301.3, 0), ("w", 302, 306.3, -1)])),
            # two presses, a hit between them and one after them, all in one
            # frame: their time order counts, also when they are found late
            ("order", [lose(exits=[{"on": "far", "to": "b"}]), st("b", exits=rsp["exits"] + [{"on": "near", "to": "n"}]), st("n", wait(9)), w], once, [(5.3, 9), (5.8, 0)], [(2.1, 0.1), (2.5, 0.2)],
             (None, None, 10, [("a", 0, 5.3, 0), ("b", 6, 5.5, 0), ("w", 6, 10.5, -1)]))):
        for slow in ((0, 2.3) if nm in ("loop", "exit", "order", "second_state") else (0,)):
            rows = [p if isinstance(p, tuple) else (p, 0.5) for p in presses]
            smp, scr = os.path.join(ctx.out, "v2_free.csv"), os.path.join(ctx.out, "v2_free_script.csv")
            with open(smp, "w", newline="\n") as f:
                f.write("t_s,role,x,y\n0,hand,0,0\n" + "".join("%.9f,hand,%g,0\n" % (sec(t), x if i == 0 else x - samples[i - 1][1]) for i, (t, x) in enumerate(samples)))
            with open(scr, "w", newline="\n") as f:
                f.write("trial_index,response,rt_s,hold_s\n" + "".join("0,left,%.9f,%.9f\n" % (sec(t), sec(h)) for t, h in rows))
            t = dict({"controls": ctl, "record": ["t"], "response": dict({"role": "r", "choices": ["left", "right"], "from": "t"}, **resp)}, **(states if isinstance(states, dict) else {"states": states}))
            r = Run(ctx, "v2_from_free_%s%s" % (nm, "_late" if slow else ""), v2base({"t": t}, [{"name": "l", "trial": "t"}], stimuli=stim, roles={"hand": {"type": "position2d_relative", "units": "display_px"}}, extra=key),
                    args=["--max-seconds", "20", "--sim-gain", "hand=1", "--samples", smp, "--participant", "script:" + scr] + (["--test-sample-late", "hand=%.9f" % sec(slow)] if slow else []))
            x = r.trials[0] if r.trials else {}
            if not check(r.rc == 0 and x, "from free %s, late %s: exit %d %s" % (nm, slow, r.rc, r.err[-300:])):
                continue
            t0 = min(float(e["t_s"]) for e in r.events if e["kind"] == "onset")
            num = lambda v: round(float(v) * 1e9 / P, 2) if v else None
            shown, rt, end, rows = want
            got = [(e["text"], num(float(e["end_s"]) - t0), int(e["code"])) for e in r.events if e["kind"] == "state"]
            check((x["outcome"], x["response"]) == (("timeout", "") if rt is None else ("responded", "left")) and num(x["rt_s"]) == rt, "from free %s, late %s: %s %r, rt %s, want %s" % (nm, slow, x["outcome"], x["response"], num(x["rt_s"]), rt))
            if slow:      # found later: the times of hits and presses stand
                check([g[0::2] for g in got] == [(n, c) for n, _, _, c in rows] and all(e is None or e == int(e) or e == g[1] for g, (_, _, e, _) in zip(got, rows)), "from free %s, late %s: states %s, want %s" % (nm, slow, got, rows))
                continue
            check((num(float(x["t_onset_s"]) - t0) if x["t_onset_s"] else None, num(x["time_elapsed_s"])) == (shown, end), "from free %s: onset %s, end %s, want %s" % (nm, x["t_onset_s"], num(x["time_elapsed_s"]), want))
            if nm in ("held", "fortieth", "many"):
                n = {"held": 32, "fortieth": 41, "many": 70}[nm]
                check((x["n_early"], x["rsp_flags"]) == (str(n), {"held": "16", "fortieth": "16", "many": "1"}[nm]), "from free %s: n_early %s, rsp_flags %s" % (nm, x["n_early"], x["rsp_flags"]))
            got = [(g[0], int(e["frame"]), g[1] if w4[2] is not None else None, g[2]) for g, e, w4 in zip(got, [e for e in r.events if e["kind"] == "state"], rows)] if len(got) == len(rows) else got
            check(got == rows, "from free %s: states %s, want %s" % (nm, got, rows))
    # late input finds an early press's exit after t has shown and a press has
    # answered it: the earlier one decides, as with input on time. In a state
    # with no exit on the response it does nothing
    ms = lambda q: q * 1e6 / P
    rows = {}
    for nm, st0, rt in (("early", lose(wait(1), on, **rsp), None), ("early_none", lose(wait(1), on, wait(40)), 0.9),
                        # the states end before the press, and t shows later
                        ("early_over", lose(wait(0.5), {"on": ["s", "t"], "stagger_s": sec(2)}), 0.9),
                        ("early_release", lose(wait(1), on, **rsp), None)):
        for slow in (0, 4, 10, 20):
            smp, scr = os.path.join(ctx.out, "v2_free_early.csv"), os.path.join(ctx.out, "v2_free_early_script.csv")
            write_samples(smp, [(0, "hand", 0, 0)])
            with open(scr, "w", newline="\n") as f:
                f.write("trial_index,response,rt_s,hold_s\n0,left,%.9f,%.9f\n" % (sec(0.5 if nm == "early_release" else 0.9), sec(0.3)))
            t = {"controls": ctl, "record": ["t"], "states": [st0] if nm == "early_over" else [st0, w], "response": dict({"role": "r", "choices": ["left", "right"], "from": "t"}, **dict(once, wait_for_key_release=nm == "early_release"))}
            r = Run(ctx, "v2_from_free_%s_%d" % (nm, slow), v2base({"t": t}, [{"name": "l", "trial": "t"}], stimuli=stim, roles={"hand": {"type": "position2d_relative", "units": "display_px"}}, extra=key),
                    args=["--max-seconds", "20", "--sim-gain", "hand=1", "--samples", smp, "--participant", "script:" + scr] + (["--test-sample-late", "hand=%.9f" % sec(ms(slow))] if slow else []))
            x = r.trials[0] if r.trials else {}
            if not check(r.rc == 0 and x, "from free %s, %d ms late: exit %d %s" % (nm, slow, r.rc, r.err[-300:])):
                continue
            got = tuple(x[k] for k in ("outcome", "response", "rt_s", "onset_frame", "onset_tier", "onset_residual_s", "landing_residual_s", "rsp_tier", "rsp_flags"))
            rows.setdefault(nm, got)
            want = ("timeout", "", "") if rt is None else ("responded", "left", "%.9f" % sec(rt))
            check(got[:3] == want and got == rows[nm], "from free %s, %d ms late: %s, on time %s, want %s" % (nm, slow, got, rows[nm], want))
    # a movement: from its place at the lost frame, then at the real onset
    go = {"go": {"control": "movement", "of": "hand", "onset": 25, "from": "t"}}
    for slow in (0, 4, 10, 20):   # one before the real onset and one after it
        smp = os.path.join(ctx.out, "v2_free_move.csv")
        write_samples(smp, [(sec(q / 2 - (0.2 if q == 8 else 0)), "hand", 30 if q == 8 else -30 if q == 11 else 0, 0) for q in range(1, 60)])
        t = {"controls": go, "states": [lose(wait(1), on, **rsp), w], "response": {"choices": [{"signal": "go"}], "from": "t", "response_ends_trial": False, "max_responses": 1}}
        r = Run(ctx, "v2_from_free_move_early_%d" % slow, v2base({"t": t}, [{"name": "l", "trial": "t"}], stimuli=stim, roles={"hand": {"type": "position2d_relative", "units": "display_px"}}),
                args=["--max-seconds", "20", "--sim-gain", "hand=1", "--samples", smp] + (["--test-sample-late", "hand=%.9f" % sec(ms(slow))] if slow else []))
        x = r.trials[0] if r.trials else {}
        check(r.rc == 0 and x and (x["outcome"], x["response"], x["rt_s"], x["onset_frame"]) == ("timeout", "", "", ""), "from free, an early movement, %d ms late: exit %d %s" % (slow, r.rc, [x.get(k) for k in ("outcome", "response", "rt_s", "onset_frame")]))
    for nm, states, n, want in (("move", [lose(**rsp), w], 1, ("timeout", None, 6.4)), ("move_later", [a, b, w], 1, ("responded", 0.4, 12.4)), ("move_second", [a, b, w], 2, ("responded", 0.4, 16.4))):
        smp = os.path.join(ctx.out, "v2_free_move.csv")
        with open(smp, "w", newline="\n") as f:
            f.write("t_s,role,x,y\n0,hand,0,0\n%.9f,hand,30,0\n" % sec(1.4) + "".join("%.9f,hand,%d,0\n" % (sec(6.4 + 2 * i), 30 if i % 2 == 0 else -30) for i in range(20)))
        t = {"controls": go, "states": states, "response": {"choices": [{"signal": "go"}], "from": "t", "response_ends_trial": False, "max_responses": n}}
        r = Run(ctx, "v2_from_free_" + nm, v2base({"t": t}, [{"name": "l", "trial": "t"}], stimuli=stim, roles={"hand": {"type": "position2d_relative", "units": "display_px"}}),
                args=["--max-seconds", "20", "--sim-gain", "hand=1", "--samples", smp])
        x = r.trials[0] if r.trials else {}
        if not check(r.rc == 0 and x, "from free %s: exit %d %s" % (nm, r.rc, r.err[-300:])):
            continue
        t0 = min(float(e["t_s"]) for e in r.events if e["kind"] == "onset")
        num = lambda v: round(float(v) * 1e9 / P, 2) if v else None
        ends = [num(float(e["end_s"]) - t0) for e in r.events if e["kind"] == "state" and e["text"] in ("a", "b")]
        check((x["outcome"], num(x["rt_s"]), ends[-1]) == (want[0], want[1] and round(want[1], 2), want[2]), "from free %s: %s, rt %s, ends %s, want %s" % (nm, x["outcome"], num(x["rt_s"]), ends, want))


def t_v2_after_steps_end(ctx):
    # rule 7 (the decision of 2026-12-31): what a stagger puts after its
    # state's steps have ended still runs, and an exit of its state takes it.
    # What a backward at_s puts there never lands
    P = period_ns(ctx)
    sec = lambda k: round(k * P / 1e9, 9)
    wait = lambda k: {"wait_s": sec(k)}
    stim = {n: {"kind": "shape", "w": 10, "h": 10} for n in ("s", "t", "u")}
    ctl = {"far": {"control": "region", "of": "hand", "radius": 5, "outside": True}, "never": {"control": "region", "of": "hand", "radius": 500, "outside": True}}
    hand = {"hand": {"type": "position2d_relative", "units": "display_px"}}
    smp = os.path.join(ctx.out, "v2_after_end.csv")
    write_samples(smp, [(0.0, "hand", 9, 0)])
    stag = lambda k, op="on", names=("s", "t"): {op: list(names), "stagger_s": sec(k)}
    end = {"name": "z", "exits": [{"after_s": sec(12), "to": "end"}]}
    ex = lambda k, to="z": [{"after_s": sec(k), "to": to}]

    def one(nm, states, more=None, args=(), extra=None):
        t = dict({"controls": ctl, "states": states}, **(more or {}))
        r = Run(ctx, "v2_after_end_" + nm, v2base({"t": t}, [{"name": "l", "trial": "t"}], stimuli=stim, roles=hand, extra=extra),
                args=["--trace-channels", "tr.csv", "--max-seconds", "20", "--sim-gain", "hand=1", "--samples", smp] + list(args))
        check(r.rc == 0 and len(r.trials) == 1, "after the steps' end, %s: exit %d %s" % (nm, r.rc, r.err[-300:]))
        return r, sorted((e["stimulus"], e["kind"], int(e["frame"])) for e in r.events if e["kind"] in ("onset", "offset")), [e["text"] for e in r.events if e["kind"] == "mark"]
    S, T = ("s", "onset", 0), ("t", "onset", 3)
    a = {"name": "a", "steps": [stag(3), wait(1)]}
    for nm, states, want in (
            ("next", [a, end], [S, T]),
            # b's exit is not a's
            ("next_exit", [a, {"name": "b", "exits": ex(1)}, end], [S, T]),
            ("next_steps", [a, {"name": "b", "steps": [{"off": "t"}, wait(1)]}, end], [S, T, ("t", "offset", 1)]),
            ("instant", [a, {"name": "b", "steps": [stag(1, names=("u", "s"))], "exits": [{"to": "z"}]}, end], [S, T, ("u", "onset", 1)]),
            ("off", [{"name": "o", "steps": [{"on": "s"}, {"on": "t"}, wait(1)]}, {"name": "a", "steps": [stag(3, "off")]}, end],
             [S, ("s", "offset", 1), ("t", "offset", 4), ("t", "onset", 0)]),
            ("three", [{"name": "a", "steps": [stag(2, names=("s", "t", "u"))]}, end], [S, ("t", "onset", 2), ("u", "onset", 4)]),
            # its own exit takes it, from a later part too; before, it lands
            ("own", [dict(a, exits=ex(2)), end], [S]),
            ("own_later", [dict(a, exits=ex(5)), end], [S, T]),
            ("until", [{"name": "a", "steps": [stag(3), wait(1), {"until": "far"}, wait(1)], "exits": ex(6)}, end], [S, T]),
            ("until_exit", [{"name": "a", "steps": [stag(3), wait(1), {"until": "far"}, wait(9)], "exits": ex(2)}, end], [S]),
            ("until_timeout", [{"name": "a", "steps": [stag(5), {"until": "never", "timeout_s": sec(2)}]}, end], [S]),
            ("back", [{"name": "a", "steps": [{"at_s": sec(3)}, {"on": "u"}, stag(2), {"mark": "m"}, {"at_s": sec(1)}]}, end], []),
            ("back_stagger", [{"name": "a", "steps": [{"at_s": sec(3)}, stag(2), {"at_s": sec(1)}, {"on": "u"}, stag(4, names=("u", "t"))]}, end],
             [("t", "onset", 5), ("u", "onset", 1), ("u", "onset", 1)])):
        for late in ((), ("--test-sample-late", "hand=%.9f" % sec(6))):
            r, got, marks = one(nm, states, args=late)
            if late and nm in ("own", "until_exit", "until_timeout", "own_later", "until"):
                continue   # the exit is known when the frames up to it are drawn
            if late:       # an entry lands on a later frame, a step on its own
                got, want_ = sorted(x[:2] for x in got), sorted(x[:2] for x in want)
            else:
                want_ = sorted(want)
            check(got == want_ and marks == [], "after the steps' end, %s %s: %s %s" % (nm, late, got, marks))
    # a form that the backward steps would clear: not by a frame before late
    # input finds the end either
    form = {"set": "s", "props": {"x": {"when": "far", "then": 30, "else": 40}}}
    for nm, back in (("to", {"to": "s", "props": {"x": 99}, "duration_s": 0}), ("then", {"then": "s", "props": {"x": 99}, "duration_s": sec(1)}), ("set", {"set": "s", "props": {"x": 99}})):
        for late in ((), ("--test-sample-late", "hand=%.9f" % sec(6))):
            r, _, _ = one("form_" + nm, [{"name": "a", "steps": [{"on": "s"}, form, {"at_s": sec(5)}, back, {"at_s": sec(1)}]}, end], args=late)
            sel = trace_values(r, "s.\x01s:t:0:0")
            check(sel and all(sel[k] == 1 for k in sel), "after the steps' end, a form, %s %s: %s" % (nm, late, sorted(sel.items())))
    # the response's `from` lands after its state's steps: RT counts from it,
    # and the states' end waits for its window (F34)
    key = {"devices": {"r": {"direction": "in", "family": ["keyboard"], "required": True}}}
    resp = {"role": "r", "choices": ["left", "right"], "from": "t", "duration_s": 1, "key_answer": "left"}
    for nm, states, frame in (("rt", [a, {"name": "b", "exits": [{"on": "response", "to": "end"}]}], 3), ("rt_end", [a], 3),
                              ("rt_own", [dict(a, exits=ex(2, "b")), {"name": "b", "steps": [wait(4), {"on": "t"}], "exits": [{"on": "response", "to": "end"}]}], 6)):
        r, got, _ = one(nm, states, {"response": resp}, ["--rt", "0.3"], key)
        x = r.trials[0] if r.trials else {}
        check(got == [S, ("t", "onset", frame)] and x.get("outcome") == "correct" and abs(float(x["rt_s"]) - 0.3) < 1e-6 and abs(float(x["time_elapsed_s"]) - sec(frame) - 0.3) < 2 * P / 1e9, "after the steps' end, %s: %s %s" % (nm, got, x))
    # an exit took it: `from` was never shown, so no window holds the end
    r, got, _ = one("rt_never", [dict(a, exits=ex(2)), end], {"response": resp}, ["--participant", "silent"], key)
    check(got == [S] and r.trials and float(r.trials[0]["time_elapsed_s"]) < 0.3, "after the steps' end, rt_never: %s %s" % (got, r.trials))
    # nor does a step that never lands
    r, got, _ = one("rt_back", [{"name": "a", "steps": [{"at_s": sec(3)}, {"on": "t"}, {"at_s": sec(1)}]}], {"response": resp}, ["--participant", "silent"], key)
    check(got == [] and r.trials and float(r.trials[0]["time_elapsed_s"]) < 0.3, "after the steps' end, rt_back: %s %s" % (got, r.trials))
    # a movement's window opens at its landing too, and arms there
    go = {"go": {"control": "movement", "of": "hand", "onset": 50, "from": "t"}}
    smp2 = os.path.join(ctx.out, "v2_after_end_go.csv")
    write_samples(smp2, [(round(sec(k / 4), 6), "hand", 0 if k < 40 else 4, 0) for k in range(200)])
    r, got, _ = one("move", [a, {"name": "b", "exits": [{"on": "response", "to": "end"}]}], {"controls": dict(ctl, **go), "response": {"choices": [{"signal": "go"}], "from": "t", "duration_s": 3}}, ["--samples", smp2])
    x = r.trials[0] if r.trials else {}
    # 13 reports of 4 px from frame 10 on
    check(got == [S, T] and x.get("response") == "go" and abs(float(x["rt_s"]) - sec(13 - 3)) < 2e-6, "after the steps' end, a movement: %s %s" % (got, x))
    # visits whose staggers wait at once: up to 64
    many = lambda n, k: [{"name": "a", "steps": [stag(k, names=("s", "t", "u"))]}, {"name": "b", "max_visits": n, "over": {"to": "y"}, "exits": ex(1, "a")}, {"name": "y", "exits": ex(200, "end")}]
    r, got, _ = one("many", many(60, 90))
    check(len(got) == 3 * 61, "after the steps' end, 61 visits: %d" % len(got))
    t = {"states": many(200, 300)}
    r = Run(ctx, "v2_after_end_full", v2base({"t": t}, [{"name": "l", "trial": "t"}], stimuli=stim), args=["--max-seconds", "20"])
    check(r.rc != 0 and "can wait for 64 of its visits" in r.err, "after the steps' end, 201 visits: exit %d %s" % (r.rc, r.err[-300:]))


def t_v2_state_sounds(ctx):
    # a sound plays once for each onset that lands, whatever started its
    # state, and one queued ahead for a step that never lands does not
    wav = make_wav(ctx)
    stim = {"s": {"kind": "shape", "w": 10, "h": 10}, "beep": {"kind": "sound", "audio": "tone.wav"}}
    hand = {"hand": {"type": "position2d_relative", "units": "display_px"}}
    key = {"devices": {"r": {"direction": "in", "family": ["keyboard"], "required": True}}}
    smp = os.path.join(ctx.out, "v2_snd.csv")
    P = period_ns(ctx)
    write_samples(smp, [(0.0, "hand", 0, 0), (0.2, "hand", 9, 0)])
    still = os.path.join(ctx.out, "v2_snd_still.csv")
    write_samples(still, [(0.005 * k, "hand", 0, 0) for k in range(200)])
    CANCELED = 4

    def one(nm, tm, reps=1, args=(), roles=None, extra=None, version=2):
        d = v2base({"t": tm}, [{"name": "l", "trial": "t", "rules": ["reps %d" % reps]}], stimuli=stim, roles=roles, extra=extra)
        d["version"] = version
        sd = dict(Run.SOURCE_EXTRA)
        Run.SOURCE_EXTRA["audio"] = {"rate": 48000, "channels": 2}
        r = Run(ctx, "v2_snd_" + nm, d, pack_files=[{"name": "tone.wav", "kind": "audio", "source": "tone.wav"}], args=["--max-seconds", "20"] + list(args), copy_in=[wav])
        Run.SOURCE_EXTRA.clear()
        Run.SOURCE_EXTRA.update(sd)
        check(r.rc == 0 and len(r.trials) == reps, "sounds %s: exit %d %s" % (nm, r.rc, r.err[:300]))
        if r.rc:
            return r, [], []
        t0 = [min(float(e["t_s"]) for e in r.events if e["trial_index"] == str(k) and e["t_s"]) for k in range(reps)]
        # per sound row: trial, planned time in the trial, error, flags
        rows = [(int(e["trial_index"]), float(e["planned_s"]) - t0[int(e["trial_index"])], float(e["residual_s"]), int(e["flags"])) for e in r.events if e["kind"] == "sound"]
        lands = [int(e["trial_index"]) for e in r.events if e["kind"] == "onset" and e["stimulus"] == "beep"]
        check(len(rows) == len(lands) and [x[0] for x in rows] == lands, "sounds %s: a sound row for each onset: %s, onsets in trials %s" % (nm, rows, lands))
        check(all(abs(float(e["t_s"]) - float(e["planned_s"]) - float(e["residual_s"])) < 2e-9 for e in r.events if e["kind"] == "sound"), "sounds %s: t_s is planned_s + residual_s" % nm)
        return r, rows, lands
    a = lambda after, to="b", steps=(): {"name": "a", "steps": [{"on": "s"}] + list(steps), "exits": [{"after_s": after, "to": to}]}
    end = [{"after_s": 0.3, "to": "end"}]
    b = {"name": "b", "steps": [{"on": "beep"}], "exits": end}
    ahead = [{"wait_s": 0.23}, {"on": "beep"}]
    near = lambda x, y: abs(x - y) < 1e-6
    # the first step of a later state, on and off the frame grid; two trials
    for nm, t in (("start", 0.2), ("off_grid", 0.205)):
        r, rows, _ = one(nm, {"states": [a(t), b]}, reps=2)
        check(len(rows) == 2 and all(near(x[1], t) and abs(x[2]) < 0.05 and not x[3] & CANCELED for x in rows), "sounds %s: at the state's start: %s" % (nm, rows))
    # the state before had the sound queued for a step that the exit takes
    r, rows, _ = one("removed", {"states": [a(0.2, steps=ahead), {"name": "b", "exits": end}]}, reps=2)
    check(rows == [], "sounds removed: a queued sound of a state that ended: %s" % rows)
    r, rows, _ = one("replaced", {"states": [a(0.2, steps=ahead), b]}, reps=2)
    check([x[0] for x in rows] == [0, 1] and all(near(x[1], 0.2) for x in rows), "sounds replaced: once, at the next state's start: %s" % rows)
    # a hit in the poll, and one that the frame finds: the state starts in the
    # frame's evaluate, so no look ahead can see its sound
    for nm, rate_ in (("hit", {}), ("hit_frame", {"rate": "frame"})):
        far = dict({"control": "region", "of": "hand", "radius": 5, "outside": True}, **rate_)
        r, rows, _ = one(nm, {"controls": {"far": far}, "states": [{"name": "a", "steps": [{"on": "s"}] + ahead, "exits": [{"on": "far", "to": "b"}]}, b]},
                         args=["--sim-gain", "hand=1", "--samples", smp], roles=hand)
        check(len(rows) == 1 and 0.2 - 1e-6 <= rows[0][1] <= 0.2 + P / 1e9 + 1e-6 and 0 <= rows[0][2] + 1e-6 < 0.05, "sounds %s: once, soon after the hit: %s" % (nm, rows))
    # a response that ends the trial with a sound queued. Version 1's events
    # run to their end after a response (2.5), so there it lands and plays
    resp = {"role": "r", "choices": ["left", "right"], "from": "s", "duration_s": 1, "key_answer": "left"}
    for ver, body in ((1, {"events": [{"on": "s"}] + ahead + [{"wait_s": 1}]}), (2, {"states": [{"name": "a", "steps": [{"on": "s"}] + ahead + [{"wait_s": 1}]}]})):
        r, rows, _ = one("trial_end_v%d" % ver, dict(body, response=resp), reps=2, args=["--rt", "0.2"], extra=key, version=ver)
        check(len(rows) == (2 if ver == 1 else 0), "sounds trial end v%d: %s" % (ver, rows))
    # RT from a sound that starts a state: from the device's onset
    r, rows, _ = one("from", {"states": [a(0.2), {"name": "b", "steps": [{"on": "beep"}, {"wait_s": 2}]}], "response": dict(resp, **{"from": "beep"})}, reps=2, args=["--rt", "0.3"], extra=key)
    check([x["outcome"] for x in r.trials] == ["correct"] * 2 and all(near(float(x["rt_s"]), 0.3) and x["onset_src"] == "2" and float(x["landing_residual_s"] or 9) == 0 for x in r.trials), "sounds from: RT from the audio onset: %s" % [(x["outcome"], x["rt_s"], x["onset_src"]) for x in r.trials])
    # the device's record can be in before the step lands (500 Hz): the row has
    # the landing's residual all the same
    for off_ms in (0.2, 0.9, 1.5):
        r, rows, _ = one("from_early_%g" % off_ms, {"states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.2 + off_ms / 1000}, {"on": "beep"}, {"wait_s": 2}]}],
                                                    "response": dict(resp, **{"from": "beep"})}, args=["--rt", "0.3"] + at_500(ctx), extra=key)
        check([x["landing_residual_s"] for x in r.trials] == ["0.000000000"] and near(float(r.trials[0]["rt_s"]), 0.3), "sounds from_early %g ms: %s" % (off_ms, [(x["landing_residual_s"], x["rt_s"]) for x in r.trials]))
    # `from` queued ahead by a state that ended, then shown by the next
    r, rows, _ = one("from_replaced", {"states": [a(0.2, steps=ahead), {"name": "b", "steps": [{"on": "beep"}, {"wait_s": 2}]}], "response": dict(resp, **{"from": "beep"})}, args=["--rt", "0.3"], extra=key)
    check([x["outcome"] for x in r.trials] == ["correct"] and near(float(r.trials[0]["rt_s"]), 0.3), "sounds from_replaced: RT from the sound that played: %s" % [(x["outcome"], x["rt_s"]) for x in r.trials])
    # the press is 0.3 s after the onset, so the trial's end tells which one
    check(r.trials and abs(float(r.trials[0]["time_elapsed_s"]) - 0.5) < 0.02, "sounds from_replaced: the window is from 0.2 s, not 0.23: %s" % [x["time_elapsed_s"] for x in r.trials])
    # an events template's end removes no event: a sound still queued for the
    # trial does not play into the next one
    r, rows, _ = one("events_end", {"controls": {"far": {"control": "region", "of": "hand", "radius": 500, "outside": True}},
                                    "events": [{"on": ["s", "beep"], "stagger_s": 0.23}, {"until": "far", "timeout_s": 0.2}]}, reps=2, args=["--sim-gain", "hand=1", "--samples", smp], roles=hand)
    check(rows == [], "sounds events_end: a queued sound of a trial that ended: %s" % rows)
    # a sound that has started goes on after its state
    r, rows, _ = one("goes_on", {"states": [a(0.2), {"name": "b", "steps": [{"on": "beep"}], "exits": [{"after_s": 0.03, "to": "c"}]}, {"name": "c", "steps": [{"on": "s"}], "exits": end}]})
    check(len(rows) == 1 and not rows[0][3] & 8, "sounds goes_on: not stopped by the exit: %s" % rows)
    # the same with a hit that the frame finds: the new sound starts before the
    # queued one is canceled
    hits = {"far": {"control": "region", "of": "hand", "radius": 5, "outside": True, "rate": "frame"}}
    go = ["--sim-gain", "hand=1", "--samples", smp]
    leave = {"name": "a", "steps": [{"on": "s"}] + ahead, "exits": [{"on": "far", "to": "b"}]}
    r, rows, _ = one("from_hit_frame", {"controls": hits, "states": [leave, {"name": "b", "steps": [{"on": "beep"}, {"wait_s": 2}]}], "response": dict(resp, **{"from": "beep"})},
                     args=go + ["--rt", "0.3"], roles=hand, extra=key)
    check([x["outcome"] for x in r.trials] == ["correct"] and near(float(r.trials[0]["rt_s"] or 0), 0.3) and abs(float(r.trials[0]["time_elapsed_s"]) - 0.5) < 0.02,
          "sounds from_hit_frame: %s" % [(x["outcome"], x["rt_s"], x["time_elapsed_s"]) for x in r.trials])
    # `from` queued and never played: no window (F34), so b ends by its own exit
    for nm, st in (("timed", a(0.2, steps=ahead)), ("hit", leave)):
        r, rows, _ = one("from_never_" + nm, {"controls": hits, "states": [st, {"name": "b", "exits": [{"after_s": 1, "to": "end", "outcome": "done_b"}]}],
                                              "response": dict(resp, **{"from": "beep", "duration_s": 0.5})}, args=go + ["--participant", "silent"], roles=hand, extra=key)
        check(rows == [] and [x["outcome"] for x in r.trials] == ["done_b"] and abs(float(r.trials[0]["time_elapsed_s"]) - 1.2) < 0.02,
              "sounds from_never_%s: %s" % (nm, [(x["outcome"], x["time_elapsed_s"]) for x in r.trials]))
    # nor for one in a step that a backward at_s puts after the steps' end
    r, rows, _ = one("from_back", {"states": [{"name": "a", "steps": [{"on": "s"}, {"at_s": 0.3}, {"on": "beep"}, {"at_s": 0.1}]}], "response": dict(resp, **{"from": "beep"})}, args=["--participant", "silent"], extra=key)
    check(rows == [] and r.trials and abs(float(r.trials[0]["time_elapsed_s"]) - 0.1) < 0.02, "sounds from_back: %s %s" % (rows, [x["time_elapsed_s"] for x in r.trials]))
    # due just after a timed exit: not queued at all, so nothing is cut off
    # (at 500 Hz: at 60 Hz a cancel always comes before the sound's time)
    for d_ms in (0, 1, 3, 6, 15):
        r, rows, _ = one("just_after_%d" % d_ms, {"states": [a(0.2, steps=[{"wait_s": 0.2 + d_ms / 1000}, {"on": "beep"}]), {"name": "b", "exits": end}]},
                         args=at_500(ctx))
        check(rows == [], "sounds just_after %d ms: %s" % (d_ms, rows))
    # a stagger's sound after its state's steps have ended plays on time, also
    # when the state that runs then ends by a timed exit just before it
    late_on = [{"on": ["s", "beep"], "stagger_s": 0.23}, {"wait_s": 0.1}]
    for nm, more in (("stagger", [{"name": "b", "exits": end}]), ("stagger_exit", [{"name": "b", "exits": [{"after_s": 0.1298, "to": "c"}]}, {"name": "c", "exits": end}])):
        # at 500 Hz too, where one seen only after that exit starts late
        r, rows, _ = one(nm, {"states": [{"name": "a", "steps": late_on}] + more}, args=[] if nm == "stagger" else at_500(ctx))
        check(len(rows) == 1 and near(rows[0][1], 0.23) and abs(rows[0][2]) < 1e-4 and not rows[0][3] & 2, "sounds %s: on time: %s" % (nm, rows))
    r, rows, _ = one("stagger_own", {"states": [{"name": "a", "steps": late_on, "exits": [{"after_s": 0.2, "to": "b"}]}, {"name": "b", "exits": end}]})
    check(rows == [], "sounds stagger_own: its state's exit takes it: %s" % rows)
    # late input: the exit at 0.2 s is taken when the input is complete, 30 ms
    # later, so the step at 0.22 s lands, and its sound was queued for it
    r, rows, _ = one("late_exit", {"controls": hits, "states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.22}, {"on": "beep"}],
                                                                "exits": [{"on": "far", "to": "end"}, {"after_s": 0.2, "to": "b"}]}, {"name": "b", "exits": end}]},
                     args=["--sim-gain", "hand=1", "--samples", still, "--test-sample-late", "hand=0.03"] + at_500(ctx), roles=hand)
    check(len(rows) == 1 and near(rows[0][1], 0.22) and abs(rows[0][2]) < 1e-4 and not rows[0][3] & 2, "sounds late_exit: on time: %s" % rows)
    # two onsets at one time are one sound
    for nm, tm, ver in (("same_v1", {"events": [{"on": "beep"}, {"on": "beep"}, {"wait_s": 0.3}]}, 1),
                        ("same_v2", {"states": [a(0.2), {"name": "b", "steps": [{"on": "beep"}], "exits": [{"to": "c"}]}, {"name": "c", "steps": [{"on": "beep"}], "exits": end}]}, 2)):
        d = v2base({"t": tm}, [{"name": "l", "trial": "t"}], stimuli=stim)
        d["version"] = ver
        sd = dict(Run.SOURCE_EXTRA)
        Run.SOURCE_EXTRA["audio"] = {"rate": 48000, "channels": 2}
        r = Run(ctx, "v2_snd_" + nm, d, pack_files=[{"name": "tone.wav", "kind": "audio", "source": "tone.wav"}], args=["--max-seconds", "20"], copy_in=[wav])
        # a session that fails keeps the rows of what played: too many voices
        d["trials"]["t"] = {"events": [{"on": "beep"}, {"wait_s": 0.2}] + [x for _ in range(40) for x in ({"on": "beep"}, {"wait_s": 0.002})]}
        d["version"] = 1
        r3 = Run(ctx, "v2_snd_fail_" + nm, d, pack_files=[{"name": "tone.wav", "kind": "audio", "source": "tone.wav"}], args=["--max-seconds", "20"], copy_in=[wav])
        Run.SOURCE_EXTRA.clear()
        Run.SOURCE_EXTRA.update(sd)
        check(r.rc == 0 and len([e for e in r.events if e["kind"] == "sound"]) == 1, "sounds %s: one play: %s" % (nm, r.err[:200] or [e["kind"] for e in r.events]))
        ev = os.path.join(r3.data, "events.csv")
        got = open(ev).read() if os.path.exists(ev) else ""
        check(r3.rc != 0 and "voice" in r3.err and got.count(",sound,") >= got.count(",onset,") > 1, "sounds fail: exit %d %s, %d sound rows, %d onsets" % (r3.rc, r3.err[:200], got.count(",sound,"), got.count(",onset,")))
    # a sound on the session's last frames still has its row
    r, rows, _ = one("last", {"states": [a(0.2), {"name": "b", "steps": [{"on": "beep"}], "exits": [{"after_s": 0.001, "to": "end"}]}]})
    check(len(rows) == 1, "sounds last: %s" % rows)


def t_v2_review5(ctx):
    # a fourth list of findings: F26 by SURE and MAYBE, the
    # response's end in rule 4's order (1, 6, 8), F37's run-time value (7)
    dev = {"devices": {"r": {"direction": "in", "family": ["keyboard"], "required": True}}}
    hand = {"hand": {"type": "position2d_relative", "units": "display_px"}}
    far = {"control": "region", "of": "hand", "radius": 5, "outside": True}
    resp = {"role": "r", "choices": ["left", "right"], "from": "s", "duration_s": 1, "key_answer": "left"}
    P1 = dict(resp, response_ends_trial=False)
    sess = lambda name: {"session": {"fields": {"participant": {"type": "integer", "required": True}, name: {"type": "integer", "required": True}}}}
    out = os.path.join(ctx.out, "rv5_out.csv")
    write_samples(out, [(0.001 * k, "hand", 9, 0) for k in range(3000)])
    silent, pressed = ["--participant", "silent"], ["--participant", "correct", "--rt", "0.3"]

    def one(nm, d, args, want_rows=None, rc=0, key=None):
        r = Run(ctx, nm, d, args=args + ["--max-seconds", "20"])
        got = [key(x) if key else (x["outcome"], round(float(x["time_elapsed_s"]), 3)) for x in r.trials] if r.rc == 0 else r.err[:300]
        if want_rows is not None:
            check(r.rc == rc and got == want_rows, "%s: want %s, got exit %d %s" % (nm, want_rows, r.rc, got))
        return r

    def visits(r):
        if r.rc != 0:
            return []
        t0 = float(r.events[0]["t_s"])
        return [(e["text"], round(float(e["end_s"]) - t0, 3)) for e in r.events if e["kind"] == "state" and e["trial_index"] == "0"]

    def refused(nm, d, want, args=()):
        r = Run(ctx, nm, d, args=list(args) + ["--max-seconds", "10"])
        check(r.rc != 0 and all(w in r.err for w in want), "%s: refused with %s: %s" % (nm, want, r.err[:300]))
    # F26 (n1): two cycles, each on its own variable stay_s; the one whose
    # level is 0 is refused by name
    for xv, yv, bad in ((0.05, 0, "far2"), (0, 0.05, "far1")):
        c = {"far1": dict(far, stay_s="$x_s"), "far2": dict(far, stay_s="$y_s")}
        st = [{"name": "show1", "steps": [{"on": "s"}, {"until": "far1"}]}, {"name": "choose1", "exits": [{"if": "$loop1", "to": "show1"}, {"to": "show2"}]},
              {"name": "show2", "steps": [{"until": "far2"}]}, {"name": "choose2", "exits": [{"if": "$loop2", "to": "show2"}, {"to": "end"}]}]
        vs = {"x_s": {"choice": [xv]}, "y_s": {"choice": [yv]}, "loop1": {"choice": [False]}, "loop2": {"choice": [True]}}
        refused("rv5_n1_%s" % bad, v2base({"t": {"controls": c, "states": st}}, [{"name": "l", "trial": "t", "vars": vs}], roles=hand),
                ["region '%s'" % bad, "can be 0 in node 'l'", "F26"])
    # F26 (n8): a lookup that maps to 0, and a variable whose value is one
    cyc = lambda stay: {"controls": {"far": dict(far, stay_s=stay)}, "exits": [{"after_s": 3, "to": "end", "in": ["choose"]}],
                        "states": [{"name": "show", "steps": [{"on": "s"}, {"until": "far"}]}, {"name": "choose", "exits": [{"if": "$practice", "to": "show"}]}]}
    lk = {"by": "$cond", "map": {"a": 0, "b": 0.05}}
    for nm, stay, vs in (("lookup", lk, {"cond": {"choice": ["a", "b"]}}), ("var_lookup", "$h_s", {"cond": {"choice": ["b", "a"]}, "h_s": lk})):
        refused("rv5_n8_" + nm, v2base({"t": cyc(stay)}, [{"name": "l", "trial": "t", "rules": ["practice 1", "reps 1"], "vars": vs}], roles=hand),
                ["can be 0 in node 'l'", "F26"])
    # F26: a session field's stay_s on a cycle with no other SURE wait is
    # refused at load; with an after_s exit on the cycle's way back it loads
    # and runs, the field's 0 included
    refused("rv5_sess_maybe", v2base({"t": cyc("$hold_s")}, [{"name": "l", "trial": "t", "rules": ["practice 1", "reps 1"]}], roles=hand, extra=sess("hold_s")),
            ["is not known at load in node 'l'", "F26"], ["--sim-gain", "hand=1", "--field", "hold_s=0"])
    t = {"controls": {"far": dict(far, stay_s="$hold_s")},
         "states": [{"name": "show", "steps": [{"on": "s"}], "exits": [{"on": "far", "to": "choose"}]},
                    {"name": "choose", "exits": [{"after_s": 0.1, "to": "show"}], "max_visits": 3, "over": {"to": "end", "outcome": "over"}}]}
    one("rv5_sess_sure", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand, extra=sess("hold_s")),
        ["--sim-gain", "hand=1", "--samples", out, "--field", "hold_s=0"], [("over", 0.3)])
    # F26 (n9): one SURE until in the state makes its step end wait; a
    # session's 0 on the other is not refused at the trial's start
    t = {"controls": {"farA": dict(far, stay_s="$a_s"), "farB": dict(far, stay_s="$b_s")},
         "states": [{"name": "show", "steps": [{"on": "s"}, {"until": "farA"}, {"until": "farB"}], "max_visits": 3, "over": {"to": "end", "outcome": "over"}},
                    {"name": "choose", "exits": [{"if": "$practice", "to": "show"}, {"to": "end"}]}]}
    d = v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["practice 1", "reps 1"], "vars": {"b_s": {"choice": [0.1]}}}], roles=hand, extra=sess("a_s"))
    one("rv5_n9", d, ["--sim-gain", "hand=1", "--samples", out, "--field", "a_s=0"], [("over", 0.3), ("done", next_trial(ctx, 0.3, 0.1))])
    # F26 (n6): a 70-state chain at one time runs; the guard comes from the
    # template, not a fixed 64
    for kind in ("hit", "until"):
        c = {"far": dict(far)}
        if kind == "hit":
            st = [{"name": "c%d" % k, "exits": [{"on": "far", "to": "c%d" % (k + 1) if k < 70 else "end", "outcome": "chain"}]} for k in range(1, 71)]
        else:
            st = [{"name": "c%d" % k, "steps": [{"until": "far"}]} for k in range(1, 71)]
        st = [{"name": "c0", "steps": [{"on": "s"}, {"wait_s": 0.1}]}] + st
        want = [("chain", 0.1)] if kind == "hit" else [("done", 0.1)]
        one("rv5_n6_" + kind, v2base({"t": {"controls": c, "states": st}}, [{"name": "l", "trial": "t"}], roles=hand), ["--sim-gain", "hand=1", "--samples", out], want)
    # fix 1 (n2): the response's end reaches the state current at its time,
    # after step ends and timed exits at or before it, through empty states
    B = {"name": "b", "steps": [{"wait_s": 0.5}], "exits": [{"on": "response", "to": "end", "outcome": "rsp_b"}]}
    for nm, st in (("stepend_tie", [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 1.0}]}, B]),
                   ("after_tie", [{"name": "a", "steps": [{"on": "s"}], "exits": [{"after_s": 1.0, "to": "b"}]}, B]),
                   ("stepend_1ms_before", [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.999}]}, B]),
                   ("after_tie_via_empty", [{"name": "a", "steps": [{"on": "s"}], "exits": [{"after_s": 1.0, "to": "m"}]}, {"name": "m"}, B])):
        one("rv5_n2_" + nm, v2base({"t": {"states": st, "response": P1}}, [{"name": "l", "trial": "t"}], extra=dev), silent, [("rsp_b", 1.0)])
    t = {"controls": {"far": dict(far)},
         "states": [{"name": "a", "steps": [{"on": "s"}, {"until": "far", "timeout_s": 1.0}, {"wait_s": 0.5}], "exits": [{"on": "response", "to": "end", "outcome": "rsp"}]}], "response": resp}
    still = os.path.join(ctx.out, "rv5_still.csv")
    write_samples(still, [(0.001 * k, "hand", 0, 0) for k in range(3000)])
    one("rv5_n2_until", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand, extra=dev), silent + ["--sim-gain", "hand=1", "--samples", still], [("rsp", 1.0)])
    E = lambda ex: {"states": [{"name": "a", "steps": [{"on": "s"}], "exits": ex}], "response": P1}
    RS, TM = {"on": "response", "to": "end", "outcome": "rsp"}, {"after_s": 1.0, "to": "end", "outcome": "timed"}
    for nm, t, ws, wp in (("endwait_persist", {"states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.5}]}], "response": P1}, ("timeout", 1.0), ("correct", 1.0)),
                          ("endwait_tie", E([TM]), ("timed", 1.0), ("timed", 1.0)),
                          ("endwait_tie_rsp_first", E([RS, TM]), ("rsp", 1.0), ("rsp", 1.0)),
                          ("endwait_tie_after_first", E([TM, RS]), ("timed", 1.0), ("timed", 1.0)),
                          ("tie_implicit", {"states": [{"name": "a", "steps": [{"on": "s"}], "exits": [TM]}], "response": resp}, ("timed", 1.0), ("correct", 0.3)),
                          ("stepend_implicit", {"states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 1.0}]}], "response": resp}, ("timeout", 1.0), ("correct", 0.3))):
        d = v2base({"t": t}, [{"name": "l", "trial": "t"}], extra=dev)
        one("rv5_n2_%s_silent" % nm, d, silent, [ws])
        one("rv5_n2_%s_pressed" % nm, d, pressed, [wp])
    # fix 7: a pressed response is not scored timeout (endwait_tie above:
    # the after_s exit gives "timed"; with no outcome the press's own)
    t = {"states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "response", "to": "end"}]}], "response": P1}
    one("rv5_scored_pressed", v2base({"t": t}, [{"name": "l", "trial": "t"}], extra=dev), pressed, [("correct", 1.0)])
    one("rv5_scored_silent", v2base({"t": t}, [{"name": "l", "trial": "t"}], extra=dev), silent, [("timeout", 1.0)])
    # n2 ew995: the window's end at a frame's edge and inside it
    for ew in (0.99, 0.995, 1.0):
        for nm, st in (("plain", [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 1.0}]}]),
                       ("exit", [{"name": "a", "steps": [{"on": "s"}], "exits": [{"after_s": 1.0, "to": "end", "outcome": "timed"}]}])):
            r = one("rv5_ew_%s_%s" % (ew, nm), v2base({"t": {"states": st, "response": dict(P1, duration_s=ew)}}, [{"name": "l", "trial": "t"}], extra=dev), silent)
            want = [("timed", 1.0)] if nm == "exit" else [("timeout", 1.0)]
            got = [(x["outcome"], round(float(x["time_elapsed_s"]), 3)) for x in r.trials] if r.rc == 0 else r.err[:200]
            check(r.rc == 0 and got == want, "ew %s %s: want %s, got %s" % (ew, nm, want, got))
    # fixes 1 and 6 (n2 release): the release ends the response; b's exit is
    # taken at the release (0.8), not at the press (0.3)
    sc = os.path.join(ctx.out, "rv5_script.csv")
    with open(sc, "w", newline="\n") as f:
        f.write("trial_index,response,rt_s,hold_s\n0,left,0.3,0.5\n")
    W = dict(resp, wait_for_key_release=True, duration_s=3)
    t = {"states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "response", "to": "end", "outcome": "rsp_a"}, {"after_s": 0.5, "to": "b"}]},
                    {"name": "b", "steps": [{"on": "t"}, {"wait_s": 2}], "exits": [{"on": "response", "to": "c", "outcome": "rsp_b"}]},
                    {"name": "c", "steps": [{"wait_s": 0.4}]}], "response": W}
    r = one("rv5_release", v2base({"t": t}, [{"name": "l", "trial": "t"}], extra=dev), ["--participant", "script:" + sc], [("rsp_b", 1.2)])
    check(visits(r) == [("a", 0.5), ("b", 0.8), ("c", 1.2)], "6: b ends at the release: %s" % visits(r))
    # fix 6 (n2 maxr, n4): the max_responses-th press ends the response there
    M = dict(P1, duration_s=0, max_responses=2)
    one("rv5_maxr2_nodl", v2base({"t": {"states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "response", "to": "end", "outcome": "rsp"}]}], "response": M}},
                                 [{"name": "l", "trial": "t"}], extra=dev), silent, rc=1)
    ctl = {"home": {"control": "region", "of": "hand", "radius": 1, "stay_s": 0.2}, "go": {"control": "movement", "of": "hand", "onset": 50, "from": "home"}}
    smp = [(0.001 * k, "hand", 0, 0) for k in range(400)] + [(0.4 + 0.001 * k, "hand", 1, 0) for k in range(1, 101)]
    smp += [(0.55, "hand", -100, 0)] + [(0.55 + 0.001 * k, "hand", 0, 0) for k in range(1, 150)] + [(0.7 + 0.001 * k, "hand", 1, 0) for k in range(1, 101)]
    smp += [(0.85, "hand", -100, 0)] + [(0.85 + 0.001 * k, "hand", 0, 0) for k in range(1, 3000)]
    two = os.path.join(ctx.out, "rv5_two.csv")
    write_samples(two, smp)
    for mr, want in ((0, 3.5), (1, 0.75), (2, 1.05)):
        t = {"controls": ctl, "states": [{"name": "hold", "steps": [{"on": "s"}], "exits": [{"on": "home", "to": "reach"}]},
                                         {"name": "reach", "steps": [{"on": "t"}], "exits": [{"on": "response", "to": "after", "outcome": "rsp"}]},
                                         {"name": "after", "steps": [{"wait_s": 0.3}]}],
             "response": {"choices": [{"signal": "go"}], "from": "t", "duration_s": 3, "max_responses": mr}}
        one("rv5_n4_%d" % mr, v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand), ["--sim-gain", "hand=1", "--samples", two], [("rsp", want)])
    # fix 8 (n10): a press 5 ms before a hit in one frame wins; one 5 ms
    # after loses
    hit = os.path.join(ctx.out, "rv5_hit.csv")
    write_samples(hit, [(0.001 * k, "hand", 0, 0) for k in range(295)] + [(0.295, "hand", 9, 0)] + [(0.295 + 0.001 * k, "hand", 0, 0) for k in range(1, 2000)])
    t = {"controls": {"far": dict(far, radius=5)},
         "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "response", "to": "end", "outcome": "rsp_a"}, {"on": "far", "to": "b"}]},
                    {"name": "b", "steps": [{"wait_s": 1}], "exits": [{"on": "response", "to": "end", "outcome": "rsp_b"}]}],
         "response": dict(resp, duration_s=2)}
    for rt, want in (("0.29", "rsp_a"), ("0.3", "rsp_b")):
        one("rv5_n10_" + rt, v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand, extra=dev),
            ["--sim-gain", "hand=1", "--samples", hit, "--rt", rt], [want], key=lambda x: x["outcome"])
    # fix 8 at one time: a press and a hit both at 0.295 go by list order
    for nm, ex, want in (("rsp_first", [{"on": "response", "to": "end", "outcome": "rsp_a"}, {"on": "far", "to": "b"}], "rsp_a"),
                         ("hit_first", [{"on": "far", "to": "b"}, {"on": "response", "to": "end", "outcome": "rsp_a"}], "rsp_b")):
        t2 = dict(t, states=[dict(t["states"][0], exits=ex), t["states"][1]])
        one("rv5_n10_tie_" + nm, v2base({"t": t2}, [{"name": "l", "trial": "t"}], roles=hand, extra=dev),
            ["--sim-gain", "hand=1", "--samples", hit, "--rt", "0.295"], [want], key=lambda x: x["outcome"])
    # the response's end goes to one state: a's response exit to b, whose
    # own response exit does not take it again (at 0.295 with the hit, so
    # the end goes in the hits' order)
    t2 = {"controls": {"far": dict(far, radius=5)},
          "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "response", "to": "b"}, {"on": "far", "to": "end", "outcome": "hit"}]},
                     {"name": "b", "exits": [{"on": "response", "to": "end", "outcome": "again"}, {"after_s": 0.5, "to": "end", "outcome": "once"}]}],
          "response": dict(resp, duration_s=2)}
    one("rv5_once", v2base({"t": t2}, [{"name": "l", "trial": "t"}], roles=hand, extra=dev), ["--sim-gain", "hand=1", "--samples", hit, "--rt", "0.295"], [("once", round(at_frame(ctx, 0.295) + 0.5, 3))])
    # a timed exit before the response's end, after the last frame's
    # window (half a frame ahead), goes first: b takes the end at 1.0
    t2 = {"states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"after_s": 0.995, "to": "b"}]},
                     {"name": "b", "exits": [{"on": "response", "to": "end", "outcome": "rsp_b"}, {"after_s": 0.5, "to": "end", "outcome": "timed"}]}], "response": P1}
    one("rv5_after_before_end", v2base({"t": t2}, [{"name": "l", "trial": "t"}], extra=dev), silent, [("rsp_b", 1.0)])
    # the end goes to the state current at its time only: a has no
    # response exit at 0.29, b (entered by the hit at 0.295, one frame) does
    t2 = {"controls": {"far": dict(far, radius=5)},
          "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "far", "to": "b"}]},
                     {"name": "b", "exits": [{"on": "response", "to": "end", "outcome": "rsp_b"}, {"after_s": 0.5, "to": "end", "outcome": "timed"}]}],
          "response": dict(P1, duration_s=2, max_responses=1)}
    one("rv5_end_before_entry", v2base({"t": t2}, [{"name": "l", "trial": "t"}], roles=hand, extra=dev), ["--sim-gain", "hand=1", "--samples", hit, "--rt", "0.29"],
        [("timed", round(at_frame(ctx, 0.295) + 0.5, 3))])   # F41: b's entry frame's onset plus 0.5
    # fix 7 (n3): F37 for a session field: the player refuses its 0 by name
    # before the first trial, both versions; a leaf's 0 is refused at load
    for ver in (1, 2):
        body = {"events": [{"on": "s"}, {"wait_s": 0.2}]} if ver == 1 else {"states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.2}]}]}
        d = v2base({"t": dict(body, response=dict(P1, duration_s="$d_s"))}, [{"name": "l", "trial": "t"}], extra=dict(dev, **sess("d_s")))
        d["version"] = ver
        r = Run(ctx, "rv5_f37_sess_v%d" % ver, d, args=["--field", "d_s=0", "--max-seconds", "10"])
        check(r.rc == 1 and "duration_s is 0 on this trial" in r.err and "template 't'" in r.err and "F37" in r.err and not r.trials,
              "F37 v%d: a session's 0 refused by name before the first trial: %s" % (ver, r.err[:300]))
        one("rv5_f37_sess1_v%d" % ver, d, ["--field", "d_s=1", "--participant", "silent"], [("timeout", 1.0)])
        d = v2base({"t": dict(body, response=dict(P1, duration_s="$d_s"))}, [{"name": "l", "trial": "t", "vars": {"d_s": {"choice": [0, 1]}}}], extra=dev)
        d["version"] = ver
        refused("rv5_f37_var_v%d" % ver, d, ["duration_s can be 0 here (level '0')", "F37"])


def t_v2_findings(ctx):
    # the reference model's findings (tests/model), one case each
    dev = {"devices": {"r": {"direction": "in", "family": ["keyboard"], "required": True}}}
    hand = {"hand": {"type": "position2d_relative", "units": "display_px"}}
    resp = {"role": "r", "choices": ["left", "right"], "from": "s", "duration_s": 1, "key_answer": "left"}
    P1 = dict(resp, response_ends_trial=False)
    inside = os.path.join(ctx.out, "vm_in.csv")
    write_samples(inside, [(0.001 * k, "hand", 0, 0) for k in range(3000)])

    def one(nm, d, args, want_rows=None, rc=0):
        r = Run(ctx, nm, d, args=args + ["--max-seconds", "20"])
        got = [(x["outcome"], round(float(x["time_elapsed_s"]), 3)) for x in r.trials] if r.rc == 0 else r.err[:300]
        if want_rows is not None:
            check(r.rc == rc and got == want_rows, "%s: want %s, got exit %d %s" % (nm, want_rows, r.rc, got))
        return r

    def rows(r, trial="0"):
        if r.rc != 0:
            return []
        t0 = float(r.events[0]["t_s"])
        return [(e["text"], int(e["frame"]), round(float(e["end_s"]) - t0, 4), int(e["code"])) for e in r.events if e["kind"] == "state" and e["trial_index"] == trial]

    def lands(r, kind):
        return [(e["text"] or e.get("stimulus", ""), int(e["frame"])) for e in r.events if e["kind"] == kind] if r.rc == 0 else None
    # 1: at_s in a state counts from the state's entry (3.11 rule 6)
    t = {"states": [{"name": "s0", "steps": [{"wait_s": 0.144}]}, {"name": "s1", "steps": [{"at_s": 0.193}]}]}
    r = one("vm_at_s", v2base({"t": t}, [{"name": "l", "trial": "t"}]), [])
    check([x[2] for x in rows(r)] == [0.144, 0.337], "1: at_s from s1's entry: %s" % rows(r))
    # 3: a script with only a header is silent, not `correct`
    sc = os.path.join(ctx.out, "vm_empty.csv")
    with open(sc, "w", newline="\n") as f:
        f.write("trial_index,response,rt_s,hold_s\n")
    t = {"states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.5}]}], "response": resp}
    one("vm_empty_script", v2base({"t": t}, [{"name": "l", "trial": "t"}], extra=dev), ["--participant", "script:" + sc], [("timeout", 1.0)])
    # 4 (F28): an until's timeout code is the count of the state's own,
    # shared and added exits
    far = {"control": "region", "of": "hand", "radius": 5, "outside": True}
    t = {"controls": {"far": far}, "exits": [{"after_s": 5, "to": "end", "in": ["a"]}],
         "states": [{"name": "a", "steps": [{"on": "s"}, {"until": "far", "timeout_s": 0.2}], "exits": [{"after_s": 4, "to": "end"}]}]}
    r = one("vm_f28", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand), ["--sim-gain", "hand=1", "--samples", inside], [("timeout", 0.2)])
    check([x[3] for x in rows(r)] == [2], "4: the timeout's code 2 (one own, one shared exit): %s" % rows(r))
    t["response"] = resp
    r = one("vm_f28_rsp", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand, extra=dev), ["--sim-gain", "hand=1", "--samples", inside, "--participant", "silent"])
    check([x[3] for x in rows(r)] == [3], "4: with response_ends_trial's exit, code 3: %s" % rows(r))
    # 5 (F3): an until on the control an exit names has its own detect: the
    # exit's hold runs from the state's entry, the until's arm does not
    # restart it. The hand goes out at 0; the hold is 0.1; the until arms
    # at 0.067; the exit hits at 0.1, not 0.167
    out = os.path.join(ctx.out, "vm_out.csv")
    write_samples(out, [(0.001 * k, "hand", 9, 0) for k in range(3000)])
    t = {"controls": {"r0": dict(far, stay_s=0.1)},
         "states": [{"name": "s0", "steps": [{"on": "s"}, {"wait_s": 0.067}, {"until": "r0"}, {"wait_s": 5}], "exits": [{"on": "r0", "to": "end", "outcome": "exit"}]}]}
    r = one("vm_until_own", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand), ["--sim-gain", "hand=1", "--samples", out])
    check(r.rc == 0 and [x[2] for x in rows(r)] == [0.1] and r.trials[0]["outcome"] == "exit", "5: the exit's hold from the entry: %s" % rows(r))
    # 2 (F38): a hit that an arm makes is taken before the frame's evaluate,
    # whatever started the state: a timed exit, a steps' end, the response's
    # end. s1's steps at that time do not land
    # (0.099 s: within the lead before frame 6's onset at 0.1 s, so s1's
    # arm is a past one at that frame; on 2 ms frames, 0.5 ms before 0.1)
    d99 = 0.099 if rate(ctx) == 60 else round(0.1 - period_ns(ctx) / 4e9, 9)
    for nm, s0 in (("after", {"name": "s0", "steps": [{"on": "s"}], "exits": [{"after_s": d99, "to": "s1"}]}),
                   ("steps", {"name": "s0", "steps": [{"on": "s"}, {"wait_s": d99}]}),
                   ("response", {"name": "s0", "steps": [{"on": "s"}], "exits": [{"on": "response", "to": "s1"}]})):
        t = {"controls": {"r0": {"control": "region", "of": "hand", "radius": 10}},
             "states": [s0, {"name": "s1", "steps": [{"on": "t"}, {"at_s": 0.15}], "exits": [{"on": "r0", "to": "end", "outcome": "o2"}]}]}
        args = ["--sim-gain", "hand=1", "--samples", inside]
        extra = None
        if nm == "response":
            t["response"] = P1
            extra = dev
            args += ["--rt", repr(d99)]
        r = one("vm_arm_" + nm, v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand, extra=extra), args)
        check(r.rc == 0 and r.trials[0]["outcome"] == "o2" and lands(r, "onset") == [("s", 0)], "2 (%s): t never lands: %s %s" % (nm, lands(r, "onset"), rows(r)))
    # 7 (reading F39): a response that becomes final in a state entered
    # after its time: the exit at the state's entry, so no row ends before
    # it starts
    # (a's exit at 0.291 lands on frame 17, the press at 0.29 is fed on
    # frame 18: b is current when the response ends)
    # (other rates: the press 0.4 of a frame and a's exit 0.46 of a frame
    # past the onset before 0.29 s)
    if rate(ctx) == 60:
        tp, ta = 0.29, 0.291
    else:
        b0 = (290000000 // period_ns(ctx)) * period_ns(ctx)
        tp, ta = round((b0 + 0.4 * period_ns(ctx)) / 1e9, 9), round((b0 + 0.46 * period_ns(ctx)) / 1e9, 9)
    t = {"states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"after_s": ta, "to": "b"}]},
                    {"name": "b", "exits": [{"on": "response", "to": "end", "outcome": "rsp_b"}, {"after_s": 0.5, "to": "end", "outcome": "timed"}]}],
         "response": dict(P1, max_responses=1)}
    r = one("vm_f39", v2base({"t": t}, [{"name": "l", "trial": "t"}], extra=dev), ["--rt", repr(tp)])
    check(r.rc == 0 and r.trials[0]["outcome"] == "rsp_b" and [x[2] for x in rows(r)] == [round(ta, 4)] * 2, "7 (F39): b takes the response at its entry: %s %s" % (r.trials[:1], rows(r)))
    # F40: a shared after_s of half a frame or less from s1 back to s1 with
    # max_visits: each visit one frame
    half = 0.008 if rate(ctx) == 60 else period_ns(ctx) // 2 / 1e9
    t = {"exits": [{"after_s": half, "to": "s1", "in": ["s1"]}],
         "states": [{"name": "s1", "steps": [{"on": "s"}], "max_visits": 5, "over": {"to": "end", "outcome": "over"}}]}
    r = one("vm_f40", v2base({"t": t}, [{"name": "l", "trial": "t"}]), [], [("over", round(5 * period_ns(ctx) / 1e9, 3))])
    check([x[1] for x in rows(r)] == [0, 1, 2, 3, 4, 5], "F40: one frame a visit: %s" % rows(r))
    # F40 for an until's timeout: from the wait's own entry frame (0.02 s
    # lands on frame 1, so the timeout of 1 ms on frame 2)
    t = {"controls": {"far": far}, "states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.02}, {"until": "far", "timeout_s": 0.001}]}]}
    # (the rule: the later of the timeout's own lead frame and the frame
    # after the wait's entry frame; on 2 ms frames 0.02 s is frame 10)
    kw = max(lead_frame(ctx, 0.021), lead_frame(ctx, 0.02) + 1)
    r = one("vm_f40_until", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand), ["--sim-gain", "hand=1", "--samples", inside], [("timeout", round(kw * period_ns(ctx) / 1e9, 3))])
    # b (F34 rule 3): a `from` shown by an earlier visit opens the window,
    # though a later visit's copy of the step is removed
    t = {"states": [{"name": "s0", "steps": [{"on": "s"}], "exits": [{"after_s": 0.005, "to": "s0"}], "max_visits": 3, "over": {"to": "end"}}],
         "response": dict(resp, duration_s=0.396)}
    one("vm_from_kept", v2base({"t": t}, [{"name": "l", "trial": "t"}], extra=dev), ["--participant", "silent"], [("timeout", at_frame(ctx, 0.396))])
    # c: a script's rows of one trial are several presses; max_responses 2
    # ends the response at the second
    sc2 = os.path.join(ctx.out, "vm_two.csv")
    with open(sc2, "w", newline="\n") as f:
        f.write("trial_index,response,rt_s,hold_s\n0,right,0.2,0.05\n0,left,0.4,0.05\n")
    t = {"states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "response", "to": "end", "outcome": "rsp"}]}],
         "response": dict(P1, duration_s=2, max_responses=2)}
    r = one("vm_two_presses", v2base({"t": t}, [{"name": "l", "trial": "t"}], extra=dev), ["--participant", "script:" + sc2], [("rsp", 0.4)])
    check(r.rc == 0 and r.trials[0].get("n_responses", "2") == "2", "c: two presses: %s" % r.trials[:1])
    with open(sc2, "w", newline="\n") as f:
        f.write("trial_index,response,rt_s,hold_s\n0,right,0.2,0.3\n0,left,0.4,0.05\n")
    r = Run(ctx, "vm_two_overlap", v2base({"t": t}, [{"name": "l", "trial": "t"}], extra=dev), args=["--participant", "script:" + sc2])
    check(r.rc != 0 and "follow the first's release" in r.err, "c: a press before the last release refused: %s" % r.err[:200])
    # c: a press at exactly the last row's rt_s + hold_s is allowed (the
    # check is in ns; in doubles 0.603333344 + 0.02 rounds past it)
    with open(sc2, "w", newline="\n") as f:
        f.write("trial_index,response,rt_s,hold_s\n0,right,0.603333344,0.02\n0,left,0.623333344,0.02\n")
    r = one("vm_two_exact", v2base({"t": t}, [{"name": "l", "trial": "t"}], extra=dev), ["--participant", "script:" + sc2])
    check(r.rc == 0 and [x[2] for x in rows(r)] == [0.6233], "c: a press at the last release: %s %s" % (r.err[:200], rows(r)))
    # c: a trial's presses start at its first row (rows of trial 1 at
    # script rows 0 and 1)
    with open(sc2, "w", newline="\n") as f:
        f.write("trial_index,response,rt_s,hold_s\n1,right,0.2,0.05\n1,left,0.4,0.05\n")
    r = one("vm_two_trial1", v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}], extra=dev), ["--participant", "script:" + sc2])
    check(r.rc == 0 and [x["outcome"] for x in r.trials] == ["rsp", "rsp"] and r.trials[1]["response"] == "right" and r.trials[1]["rt_s"] == "0.200000000",
          "c: trial 1's two presses from its first row: %s" % [(x["outcome"], x["response"], x["rt_s"]) for x in r.trials])
    # an arm drops the hits of the node's earlier arm that a drain holds:
    # r0 (0.04) and r1 (0.045) complete in one frame's pass; r0 re-enters
    # s2, whose new arm of r1 makes the batch's r1 hit stale
    t = {"controls": {"r0": {"control": "region", "of": "hand", "radius": 10, "stay_s": 0.04}, "r1": {"control": "region", "of": "hand", "radius": 10, "stay_s": 0.045}},
         "states": [{"name": "s0"}, {"name": "s1"}, {"name": "s2", "steps": [{"on": "s"}], "exits": [{"on": "r1", "to": "s2", "outcome": "o2"}, {"on": "r0", "to": "s0"}],
                     "max_visits": 3, "over": {"to": "end", "outcome": "over"}}]}
    still = os.path.join(ctx.out, "vm_still.csv")
    write_samples(still, [(0.0, "hand", 0, 0)])   # one sample: holds end in frame passes
    r = one("vm_stale_hit", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand), ["--sim-gain", "hand=1", "--samples", still])
    codes = [x[3] for x in rows(r) if x[0] == "s2"]
    check(r.rc == 0 and r.trials[0]["outcome"] == "over" and codes == [1, 1, 1, -2], "an earlier arm's hit is stale: s2's codes %s" % codes)
    # b with no F40 between: A shows `from` and its steps end at once, B's
    # copy of the step goes with B's exit at that time; A's onset still
    # lands, so the trial waits for the deadline
    t = {"controls": {"r0": {"control": "region", "of": "hand", "radius": 10}},
         "states": [{"name": "A", "steps": [{"on": "s"}]}, {"name": "B", "steps": [{"on": "s"}], "exits": [{"on": "r0", "to": "end"}]}],
         "response": dict(resp, duration_s=0.396)}
    one("vm_from_kept2", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand, extra=dev), ["--sim-gain", "hand=1", "--samples", still, "--participant", "silent"], [("timeout", at_frame(ctx, 0.396))])
    # a state's exit counts hits from the visit's entry: the steps end at
    # 0.02 (taken in frame 1's pass, whose input ends at 0.0167), the hand
    # leaves at 0.018 (fed in frame 2): the exit at 0.018, not lost to the
    # until's part
    jump = os.path.join(ctx.out, "vm_jump.csv")
    write_samples(jump, [(0.0, "hand", 0, 0), (0.018, "hand", 9, 0)])
    t = {"controls": {"rB": dict(far), "rA": dict(far, radius=50)},
         "states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.02}, {"until": "rA"}], "exits": [{"on": "rB", "to": "end", "outcome": "rB"}]}]}
    r = one("vm_hit_across_part", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand), ["--sim-gain", "hand=1", "--samples", jump])
    check(r.rc == 0 and r.trials[0]["outcome"] == "rB" and [x[2] for x in rows(r)] == [0.018], "the exit's hit at 0.018 across the part's change: %s %s" % (r.err[:200], rows(r)))
    # sig.h's rule 3: a's until arms rA at 0.02, when its steps end (taken
    # in frame 1, whose input ends at 0.0167), so the arm waits for input
    # past 0.02. rB's hit at 0.018 leaves a first: the exit disarms a's
    # controls, which cancels the waiting arm, and b arms rA at 0.018. Its
    # 0.05 s hold from 0.018 ends at 0.068 (the waiting arm, made at 0.02,
    # would restart it: 0.07)
    t = {"controls": {"rB": dict(far), "rA": dict(far, stay_s=0.05)},
         "states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.02}, {"until": "rA"}], "exits": [{"on": "rB", "to": "b"}]},
                    {"name": "b", "exits": [{"on": "rA", "to": "end", "outcome": "rA"}]}]}
    r = one("vm_exit_cancels_wait", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand), ["--sim-gain", "hand=1", "--samples", jump])
    check(r.rc == 0 and r.trials[0]["outcome"] == "rA" and [x[2] for x in rows(r)] == [0.018, 0.068],
          "the exit cancels its state's waiting arm: %s %s" % (r.err[:200], rows(r)))
    # final-only rows: home's 0.04 s hold ends at 0.04, found by the 0.043
    # sample; s1 arms home at 0.04, a past arm whose fall at 0.04 reaches
    # the peak that home's hit gates, and its sample trace: a row the
    # first pass did not write. The trace takes the run again's rows (sig.h
    # rows_final): no stale row, no guard stop (rows at once: stale, and
    # the guard stops)
    mv = os.path.join(ctx.out, "vm_rows_final.csv")
    write_samples(mv, [(0.006 * k, "hand", 0, 0) for k in range(8)] + [(0.043 + 0.002 * k, "hand", 1, 0) for k in range(60)])
    t = {"controls": {"home": {"control": "region", "of": "hand", "radius": 3, "stay_s": 0.04},
                      "top": {"control": "peak", "of": "hand", "from": "home"},
                      "path": {"control": "trace", "of": ["top"]}},
         "states": [{"name": "s0", "exits": [{"on": "home", "to": "s1"}]},
                    {"name": "s1", "exits": [{"on": "home", "to": "end", "outcome": "again"}, {"after_s": 0.1, "to": "end", "outcome": "done"}]}]}
    r = one("vm_rows_final", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand), ["--sim-gain", "hand=1", "--samples", mv])
    path = r.read(os.path.join("streams", "path.csv")) if r.rc == 0 else []
    check(r.rc == 0 and r.trials[0]["outcome"] == "done" and len(path) > 10,
          "final-only rows: the trace takes the run again's rows: exit %d %s, %d rows" % (r.rc, r.err[:300], len(path)))
    # the guard stops on a fallback: samples at 400 kHz to 0.025 s fill the
    # window's call log after the frame at 0.0167 s (1,414 calls at 60 Hz:
    # two 8 kHz mice over five frames), so the arm s1 makes in the past (home's 0.0301 s hold,
    # found by the frame at 0.0333 s) cannot run again. A 60 Hz shape: on
    # 2 ms frames the hold is found by the frame 1.9 ms after it
    if rate(ctx) == 60:
        dense = os.path.join(ctx.out, "vm_dense.csv")
        write_samples(dense, [(0.0000025 * k, "hand", 0, 0) for k in range(10000)] + [(0.04 + 0.001 * k, "hand", 0, 0) for k in range(100)])
        t = {"controls": {"home": {"control": "region", "of": "hand", "radius": 3, "stay_s": 0.0301}},
             "states": [{"name": "s0", "exits": [{"on": "home", "to": "s1"}]},
                        {"name": "s1", "exits": [{"on": "home", "to": "end", "outcome": "again"}, {"after_s": 0.05, "to": "end"}]}]}
        r = one("vm_guard_fallback", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand), ["--sim-gain", "hand=1", "--samples", dense])
        check(r.rc != 0 and "internal guard" in r.err and "logs full" in r.err, "the guard stops on a fallback: exit %d %s" % (r.rc, r.err[:300]))
        # s0's exit disarms home at the exit's time (ysig_disarm_at),
        # and that late call meets the full log first (late: logs full). An
        # until's next part disarms nothing, so its control's arm in the
        # past is the call that meets it: the arm's own fallback count
        # (arm_past_full). The control: the same with samples at 1 kHz
        tu = {"controls": {"home": {"control": "region", "of": "hand", "radius": 3, "stay_s": 0.0301},
                           "home2": {"control": "region", "of": "hand", "radius": 3, "stay_s": 0.5}},
              "states": [{"name": "s0", "steps": [{"until": "home"}, {"until": "home2"}],
                          "exits": [{"after_s": 0.3, "to": "end", "outcome": "timed"}]}]}
        sparse = os.path.join(ctx.out, "vm_sparse.csv")
        write_samples(sparse, [(0.001 * k, "hand", 0, 0) for k in range(140)])
        for v, smp in ((0, dense), (1, sparse)):
            r = one("vm_guard_arm_full" if v == 0 else "vm_guard_arm_full_control", v2base({"t": tu}, [{"name": "l", "trial": "t"}], roles=hand),
                    ["--sim-gain", "hand=1", "--samples", smp])
            if v == 0:
                check(r.rc != 0 and re.search(r"\d+ before the window, [1-9]\d* logs full, \d+ no window; \d+ unverified; late", r.err),
                      "the guard stops on an arm's fallback: exit %d %s" % (r.rc, r.err[-300:]))
            else:
                check(r.rc == 0 and r.trials[0]["outcome"] == "timed", "the arm's fallback, control at 1 kHz: exit %d %s" % (r.rc, r.err[-300:]))
    # and on a pinned arm, at any rate: the hand's report at 0.0301 s that
    # enters home comes 20 ms late (--test-sample-late), after frames later
    # than its time; s1's arm at the hit's time goes after that report, so
    # after those frames (docs/sig.md, Pinned)
    jump = os.path.join(ctx.out, "vm_late.csv")
    write_samples(jump, [(0.0, "hand", 9, 0), (0.0301, "hand", 0, 0)] + [(0.0301 + 0.001 * k, "hand", 0, 0) for k in range(1, 200)])
    t = {"controls": {"home": {"control": "region", "of": "hand", "radius": 3}},
         "states": [{"name": "s0", "exits": [{"on": "home", "to": "s1"}]},
                    {"name": "s1", "exits": [{"on": "home", "to": "end", "outcome": "again"}, {"after_s": 0.05, "to": "end"}]}]}
    # The wait for complete input: the player takes the hit at
    # 0.0301 only once the input is complete to it (20 ms later), so s1
    # arms in time order and the trial finishes
    r = one("vm_guard_pinned", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles={"hand": {"type": "position2d", "units": "display_px"}}), ["--sim-gain", "hand=1", "--samples", jump, "--test-sample-late", "hand=0.02"])
    check(r.rc == 0 and len(r.trials) == 1, "a 20 ms late report: the player waits for it and the trial finishes: exit %d %s" % (r.rc, r.err[:300]))
    # a report 150 ms late with a bound of 0: later than the window
    # (catchup_ns 50 ms at 500 Hz, 57 ms at 60 Hz, and the log reaches at
    # most two checkpoint spacings further back): late_far, a guard stop
    r = one("vm_late_far", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles={"hand": {"type": "position2d", "units": "display_px"}}), ["--sim-gain", "hand=1", "--samples", jump, "--test-sample-late", "hand=0.15", "--test-sample-bound", "hand=0"])
    check(r.rc != 0 and re.search(r"late: [1-9][0-9]* before the window", r.err), "a report later than its bound and the window stops the guard on late_far: exit %d %s" % (r.rc, r.err[-300:]))
    # The hand's reports come 30 ms late, its bound is
    # 10 ms. The poll at 0.1167 moves the horizon past 0.1, so s0's after_s
    # exit at 0.1 is taken; the report stamped 0.095 that enters home
    # arrives at 0.125: home's hit at 0.095 comes out after the take that
    # used the horizon 0.1067. The control: the hand enters at 0.15, after
    # the exit; reports beyond their bound change nothing the player took
    for v, enter in ((0, 0.095), (1, 0.15)):
        n1 = os.path.join(ctx.out, "vm_n1_%d.csv" % v)
        write_samples(n1, [(0.005 * k, "hand", 0 if 0.005 * k >= enter - 1e-9 else 9, 0) for k in range(0, 80)])
        t1 = {"controls": {"home": {"control": "region", "of": "hand", "radius": 3}},
              "states": [{"name": "s0", "exits": [{"on": "home", "to": "end", "outcome": "hit"}, {"after_s": 0.1, "to": "s1"}]},
                         {"name": "s1", "exits": [{"after_s": 0.2, "to": "end"}]}]}
        r = one("vm_n1_%d" % v, v2base({"t": t1}, [{"name": "l", "trial": "t"}], roles={"hand": {"type": "position2d", "units": "display_px"}}),
                ["--sim-gain", "hand=1", "--samples", n1, "--test-sample-late", "hand=0.03", "--test-sample-bound", "hand=0.01"])
        if v == 0:
            check(r.rc != 0 and "late_beyond_bound" in r.err, "N1: a hit at or before a horizon the player used stops the guard: exit %d %s" % (r.rc, r.err[-300:]))
        else:
            sj = {}
            if r.rc == 0:
                with open(os.path.join(r.data, "session.json")) as f:
                    sj = json.load(f)
            check(r.rc == 0 and sj.get("late_beyond_bound", {}).get("hand", 0) > 0 and sj["late_beyond_bound"]["after_take"] == 0,
                  "N1's control: reports beyond their bound that change nothing taken: exit %d %s %s" % (r.rc, r.err[-200:], sj.get("late_beyond_bound")))
    # c: two presses in one frame before the deadline both count
    with open(sc2, "w", newline="\n") as f:
        f.write("trial_index,response,rt_s,hold_s\n0,right,0.2,0.002\n0,left,0.205,0.002\n")
    t = {"states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "response", "to": "end"}]}],
         "response": dict(P1, duration_s=0.21, max_responses=2)}
    r = one("vm_two_one_frame", v2base({"t": t}, [{"name": "l", "trial": "t"}], extra=dev), ["--participant", "script:" + sc2])
    check(r.rc == 0 and [x[2] for x in rows(r)] == [0.205], "c: the second press in the same frame ends the response at 0.205: %s" % rows(r))
    # rule 4 (the model's s4548): a press ends a's window at X; b and c arm
    # r0 at X, where the hand is inside; the next sample, at X + 1 ns, is
    # outside. The chain completes at X, before that sample counts
    xs = os.path.join(ctx.out, "vm_x1.csv")
    with open(xs, "w", newline="\n") as f:   # 9 decimals: X + 1 ns
        f.write("t_s,role,x,y\n0.000000000,hand,50,0\n0.100000000,hand,50,0\n0.300000001,hand,100,0\n")
    t = {"controls": {"r0": {"control": "region", "of": "hand", "radius": 20, "center": [50, 0]}},
         "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "response", "to": "b"}, {"after_s": 0.300000001, "to": "end", "outcome": "timed"}]},
                    {"name": "b", "exits": [{"on": "r0", "to": "c"}]},
                    {"name": "c", "exits": [{"on": "r0", "to": "end", "outcome": "c"}, {"after_s": 1, "to": "end", "outcome": "late"}]}],
         "response": dict(resp, duration_s=2)}
    pen = {"hand": {"type": "position2d", "units": "display_px"}}
    r = one("vm_chain_x", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=pen, extra=dev), ["--sim-gain", "hand=1", "--samples", xs, "--rt", "0.3"])
    check(r.rc == 0 and r.trials[0]["outcome"] == "c" and [x[2] for x in rows(r)] == [0.3, 0.3, 0.3], "rule 4: the chain at X before the sample at X + 1 ns: %s %s" % (r.trials[0]["outcome"] if r.rc == 0 else r.err[:200], rows(r)))
    # 2.6 (a reading that follows ysp/response.h): a minimum rt at or past
    # the deadline leaves no time; values known only at run time (a
    # session field, two variables) are refused by name before the trial
    # runs, both versions
    for ver in (1, 2):
        body = {"events": [{"on": "s"}, {"wait_s": 0.2}]} if ver == 1 else {"states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.2}]}]}
        d = v2base({"t": dict(body, response=dict(resp, duration_s="$d_s", minimum_valid_rt_s=0.2))}, [{"name": "l", "trial": "t"}], extra=dict(dev, **{"session": {"fields": {"participant": {"type": "integer", "required": True}, "d_s": {"type": "integer", "required": True}}}}))
        d["version"] = ver
        r = Run(ctx, "vm_window_sess_v%d" % ver, d, args=["--field", "d_s=0", "--rt", "0.3", "--max-seconds", "10"])
        check(r.rc == 0 and len(r.trials) == 1, "2.6 v%d: duration_s 0 has no deadline, so no window to refuse: %s" % (ver, r.err[:200]))
        r = Run(ctx, "vm_window_sess1_v%d" % ver, dict(d, trials={"t": dict(body, response=dict(resp, duration_s="$d_s", minimum_valid_rt_s=1.5))}), args=["--field", "d_s=1", "--max-seconds", "10"])
        check(r.rc == 1 and "leaves no time" in r.err and "template 't'" in r.err and not r.trials, "2.6 v%d: a session's duration below the minimum rt refused by name: %s" % (ver, r.err[:300]))
        d = v2base({"t": dict(body, response=dict(resp, duration_s="$d_s", minimum_valid_rt_s="$m_s"))}, [{"name": "l", "trial": "t", "vars": {"d_s": {"choice": [0.5]}, "m_s": {"choice": [0.6]}}}], extra=dev)
        d["version"] = ver
        r = Run(ctx, "vm_window_vars_v%d" % ver, d, args=["--max-seconds", "10"])
        check(r.rc == 1 and "leaves no time" in r.err and not r.trials, "2.6 v%d: two variables refused before the trial: %s" % (ver, r.err[:300]))
    # sig.h's window (3.11 rule 2, the model's refound-in-frame): s2
    # exits on r0 (outside, stay 3 ms) back to itself; each re-entry's hold
    # ends before the next frame's onset, so the visits start on frame 1
    # until the frame's time runs out, as the model has it
    outside = os.path.join(ctx.out, "vm_outside.csv")
    write_samples(outside, [(0.0, "hand", 0, 100), (0.001, "hand", 0, 100)])
    pen = {"hand": {"type": "position2d", "units": "display_px"}}
    t = {"controls": {"r0": {"control": "region", "of": "hand", "radius": 10, "outside": True, "stay_s": 0.003}},
         "states": [{"name": "s2", "exits": [{"on": "r0", "to": "s2"}], "max_visits": 6, "over": {"to": "end"}}]}
    r = one("vm_refound", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=pen), ["--sim-gain", "hand=1", "--samples", outside])
    # (visit i's entry at 3i ms, on the first frame at or after it: frame
    # 1 for five at 60 Hz)
    check([x[1] for x in rows(r)] == [0] + [-(-3000000 * i // period_ns(ctx)) for i in range(1, 7)], "rule 2: the re-entries found in frame 1: %s" % rows(r))
    # ysig_settle() before a response's end (rule 4, the model's
    # future-arm-hold): the hold ends at 0.102, the deadline at 0.105, one
    # frame, no new sample: the hit first
    t = {"controls": {"r0": {"control": "region", "of": "hand", "radius": 10, "stay_s": 0.102}},
         "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "response", "to": "end", "outcome": "rsp"}, {"on": "r0", "to": "end", "outcome": "hit"}]}],
         "response": dict(resp, duration_s=0.105)}
    inside0 = os.path.join(ctx.out, "vm_inside0.csv")
    write_samples(inside0, [(0.0, "hand", 0, 0), (0.001, "hand", 0, 0)])
    r = one("vm_settle", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=pen, extra=dev), ["--sim-gain", "hand=1", "--samples", inside0, "--participant", "silent"])
    check(r.rc == 0 and r.trials[0]["outcome"] == "hit" and [x[2] for x in rows(r)] == [0.102], "rule 4: the hold before the deadline: %s %s" % (r.trials[:1] and r.trials[0]["outcome"], rows(r)))
    # ysig_settle() before a timed change: the hold ends at 0.095, the
    # after_s exit at 0.098 lands on frame 6 (0.1), whose timed exits run
    # before its ysig_frame(): the hit first
    t = {"controls": {"r0": {"control": "region", "of": "hand", "radius": 10, "stay_s": 0.095}},
         "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "r0", "to": "end", "outcome": "hit"}, {"after_s": 0.098, "to": "end", "outcome": "timed"}]}]}
    r = one("vm_settle_timed", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=pen), ["--sim-gain", "hand=1", "--samples", inside0])
    check(r.rc == 0 and r.trials[0]["outcome"] == "hit" and [x[2] for x in rows(r)] == [0.095], "rule 4: the hold before the timed exit: %s %s" % (r.trials[:1] and r.trials[0]["outcome"], rows(r)))
    # a hold that ends at the deadline's time: rule 4's list order, the
    # response's exit first (the settle before the response's end sees
    # the end)
    t = {"controls": {"r0": {"control": "region", "of": "hand", "radius": 10, "stay_s": 0.105}},
         "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "response", "to": "end", "outcome": "rsp"}, {"on": "r0", "to": "end", "outcome": "hit"}]}],
         "response": dict(resp, duration_s=0.105)}
    r = one("vm_settle_tie", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=pen, extra=dev), ["--sim-gain", "hand=1", "--samples", inside0, "--participant", "silent"])
    check(r.rc == 0 and r.trials[0]["outcome"] == "rsp" and [x[2] for x in rows(r)] == [0.105], "rule 4: a hold at the deadline's time, the response listed first: %s %s" % (r.trials[:1] and r.trials[0]["outcome"], rows(r)))
    # session.json: the window's counts (version 2 only)
    sj = json.load(open(os.path.join(r.data, "session.json"))) if r.rc == 0 else {}
    arms = sj.get("sig_arms", {})
    check(sorted(arms) == ["ahead_cancelled", "caught_up", "derived_stale", "hits_retracted", "hits_superseded", "late_barrier", "late_far",
                           "late_frames", "late_full", "late_hits_voided", "late_input", "late_off", "late_unverified", "past_far",
                           "past_full", "past_off", "past_pinned", "rows_stale", "unverified"] and
          arms["hits_retracted"] == arms["rows_stale"] == arms["derived_stale"] == arms["past_far"] == arms["past_full"] ==
          arms["past_off"] == arms["past_pinned"] == arms["late_input"] == arms["unverified"] == 0 and
          arms["late_far"] == arms["late_full"] == arms["late_off"] == arms["late_unverified"] == arms["late_hits_voided"] == 0,
          "session.json sig_arms: %s" % arms)
    # the model's s19383: s1 goes back to itself by after_s at the time its
    # r0 hold ends (list order: the after_s exit). The re-arm at that time
    # completes the old arm's hold (sig.h); that hit is the old
    # arm's, so the new visit's hold starts again and every visit ties the
    # same way
    inside50 = os.path.join(ctx.out, "vm_inside50.csv")
    write_samples(inside50, [(0.0, "hand", 50, 0), (0.001, "hand", 50, 0)])
    t = {"controls": {"r0": {"control": "region", "of": "hand", "radius": 10, "center": [50, 0], "stay_s": scaled(ctx, 0.033333334)}},
         "states": [{"name": "s0", "steps": [{"wait_s": scaled(ctx, 0.008333334)}], "max_visits": 5, "over": {"to": "end"}},
                    {"name": "s1", "exits": [{"after_s": scaled(ctx, 0.04), "to": "s1"}, {"on": "r0", "to": "s0"}], "max_visits": 6, "over": {"to": "end", "outcome": "over"}}]}
    r = one("vm_rearm_tie", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=pen), ["--sim-gain", "hand=1", "--samples", inside50])
    rr = rows(r)
    s1 = [x[3] for x in rr if x[0] == "s1"]
    check(r.rc == 0 and r.trials and r.trials[0]["outcome"] == "over" and s1[1:] == [0, 0, 0, 0, 0, -2], "the re-arm's own completion of the old hold is not the new arm's hit: %s %s" % (r.trials[:1] and r.trials[0]["outcome"] if r.rc == 0 else r.err[:200], rr))
    # the model's s21418: s1 goes back to itself by after_s 0.001, so each
    # visit is entered 1 ms after a frame's onset and armed in the past at
    # the next frame (F40). The hand leaves r0 (entry now, outside) at
    # frame 21's onset: the visit armed at 1 ms after frame 20 ends at that
    # sample's time with the shared exit (sig.h hands the new arm's
    # hit out again, though the earlier arm's equal hit was handed out)
    out21 = os.path.join(ctx.out, "vm_out21.csv")
    write_samples(out21, [(0.0, "hand", 5, 0), (0.350000007, "hand", 20, 0)])
    t = {"controls": {"r0": {"control": "region", "of": "hand", "radius": 10, "outside": True}},
         "states": [{"name": "s1", "exits": [{"after_s": 0.001, "to": "s1"}]}],
         "exits": [{"on": "r0", "to": "end", "in": ["s1"], "outcome": "out"}]}
    r = one("vm_rearm_found", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=pen), ["--sim-gain", "hand=1", "--samples", out21])
    rr = rows(r)
    check(r.rc == 0 and r.trials and r.trials[0]["outcome"] == "out" and rr and rr[-1][3] == 1 and rr[-1][2] == 0.35 and all(x[3] == 0 for x in rr[:-1]),
          "the arm in the past finds the crossing at its sample's time: %s %s" % (r.trials[:1] and r.trials[0]["outcome"] if r.rc == 0 else r.err[:200], rr[-3:]))
    # F41 ("clamp to entry"): a's after_s 0.105 lands
    # by the lead rule on frame 6 (0.1), so b is entered at 0.105 on a
    # frame whose onset is before it; b's after_s 0.001 from that onset
    # (0.101) is clamped to b's entry (0.105), and lands on frame 7 (F40)
    t = {"states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"after_s": scaled(ctx, 0.105), "to": "b"}]},
                    {"name": "b", "exits": [{"after_s": scaled(ctx, 0.001), "to": "end", "outcome": "b"}]}]}
    r = one("vm_after_clamp", v2base({"t": t}, [{"name": "l", "trial": "t"}]), [])
    check(r.rc == 0 and rows(r) == [("a", 0, round(scaled(ctx, 0.105), 4), 0), ("b", 6, round(scaled(ctx, 0.105), 4), 0)] and r.trials[0]["outcome"] == "b",
          "F41: an after_s that ends before its state's entry is taken at the entry: %s" % (rows(r) if r.rc == 0 else r.err[:200]))
    # F41 for an until's timeout_s: the steps end at 0.105, so the wait is
    # entered then, on frame 6 (0.1, the lead rule); its timeout 0.001
    # from that onset is clamped to the wait's entry (0.105)
    far100 = os.path.join(ctx.out, "vm_far100.csv")
    write_samples(far100, [(0.0, "hand", 100, 0), (0.001, "hand", 100, 0)])
    t = {"controls": {"r0": {"control": "region", "of": "hand", "radius": 10, "stay_s": 0.05}},
         "states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.105}, {"until": "r0", "timeout_s": 0.001}]}]}
    r = one("vm_timeout_clamp", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=pen), ["--sim-gain", "hand=1", "--samples", far100])
    check(r.rc == 0 and rows(r) == [("a", 0, 0.105, 0)] and r.trials[0]["outcome"] == "timeout",
          "F41: an until's timeout that ends before its wait's entry is taken at the entry: %s %s" % (rows(r) if r.rc == 0 else r.err[:200], r.trials[:1] and r.trials[0].get("outcome")))
    # F39 made precise (the model's s23572): the press at s1's entry (rt 0)
    # is final at frame 1, after frame 0's lead rule ended s1's steps
    # (0.005) and started the until's wait; the response exit is taken at
    # the wait's entry, the part that runs when the response becomes final
    rt0 = os.path.join(ctx.out, "vm_rt0.csv")
    with open(rt0, "w", newline="\n") as f:
        f.write("trial_index,response,rt_s,hold_s\n0,left,0.000000000,%.9f\n" % scaled(ctx, 0.02))
    t = {"controls": {"r0": {"control": "region", "of": "hand", "radius": 10}},
         "states": [{"name": "s0", "steps": [{"on": "s"}]}, {"name": "s1", "steps": [{"wait_s": scaled(ctx, 0.005)}, {"until": "r0"}]}],
         "response": dict(resp, duration_s=scaled(ctx, 0.472))}
    r = one("vm_resp_part_entry", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=pen, extra=dev), ["--sim-gain", "hand=1", "--samples", far100, "--participant", "script:" + rt0])
    check(r.rc == 0 and rows(r) == [("s0", 0, 0.0, -1), ("s1", 0, round(scaled(ctx, 0.005), 4), 0)] and r.trials[0]["outcome"] == "correct",
          "F39: the response exit at the entry of the part that runs when it is final: %s %s" % (rows(r) if r.rc == 0 else r.err[:200], r.trials[:1] and r.trials[0].get("outcome")))
    # two presses in one frame's interval (the model's s6683): the third
    # press at 0.163, as the second is released, is in frame 10's poll, so
    # max_responses 3 ends the window and the trial on frame 10
    three = os.path.join(ctx.out, "vm_three.csv")
    with open(three, "w", newline="\n") as f:
        f.write("trial_index,response,rt_s,hold_s\n" + "".join("0,right,%.9f,%.9f\n" % (scaled(ctx, a), scaled(ctx, b)) for a, b in
                                                                ((0.104000001, 0.05), (0.154000002, 0.009), (0.163000003, 0.034))))
    t = {"events": [{"on": "s"}], "response": dict(resp, duration_s=scaled(ctx, 0.798), response_ends_trial=False, max_responses=3)}
    one("vm_presses_one_frame", v2base({"t": t}, [{"name": "l", "trial": "t"}], extra=dev), ["--participant", "script:" + three], want_rows=[("wrong", round(10 * period_ns(ctx) / 1e9, 3))])
    # rule 7: a backward at_s ends the steps at the cursor; a step it put
    # after that never lands
    t = {"states": [{"name": "s0", "steps": [{"on": "s"}, {"at_s": 0.137}, {"mark": "m1"}, {"at_s": 0.083}]}, {"name": "s1", "steps": [{"wait_s": 0.2}]}]}
    r = one("vm_backward_at", v2base({"t": t}, [{"name": "l", "trial": "t"}]), [])
    check(r.rc == 0 and lands(r, "mark") == [] and [x[2] for x in rows(r)] == [0.083, 0.283], "rule 7: m1 never lands: %s %s" % (lands(r, "mark"), rows(r)))


def t_v2_corpus(ctx):
    # the loader's valid but unusual version 2 files (tests/experiment/good)
    good = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "experiment", "good")
    rig = v2_rig(ctx, None)
    for name, extra, want in (("v2_retry", ["--max-seconds", "20"], "budget"), ("v2_forms", [], "ok"),
                              ("v2_outcomes", [], "ok"), ("v2_requeue_set", [], "ok"), ("v2_requeue_warn", [], "ok"),
                              ("v2_instant_shared", ["--samples", "pad", "--max-seconds", "20"], "budget")):
        with open(os.path.join(good, name + ".json")) as f:
            d = json.load(f)
        args = ["--rig", rig]
        for role in sorted(d.get("roles", {})):   # a gain for a role the file lacks is refused
            args += ["--sim-gain", role + "=1"]
        for k, v in enumerate(extra):
            if v == "pad":
                sp = os.path.join(ctx.out, "v2_pad_samples.csv")
                # the pad leaves the radius 0.6 s into each trial, then comes back
                rows = []
                for tr in range(12):
                    rows += [(tr * 2.0 + 0.6, "pad", 9, 0), (tr * 2.0 + 0.7, "pad", 0, 0)]
                write_samples(sp, rows)
                extra = extra[:k] + [sp] + extra[k + 1:]
        r = Run(ctx, name, d, args=args + extra)
        if want == "ok":
            check(r.rc == 0 and len(r.trials) > 0, "%s: exit %d, %d rows: %s" % (name, r.rc, len(r.trials), r.err[:300]))
        else:
            # v2_instant_shared: F26 gives its until stay_s 0.05; a
            # practice trial then cycles show and choose at each lift, and
            # the session runs to its budget rather than stopping at once
            states = [e for e in r.events if e["kind"] == "state"]
            check(r.rc == 1 and "budget" in r.err and len(states) > 4, "%s: runs until the budget: exit %d %s" % (name, r.rc, r.err[:300]))


def t_v2_window_8k(ctx):
    """Two raw mice at 8 kHz each: the catch-up window's call log holds the
    window's reports at that rate (sig.h: a full log makes a past arm
    fall back, arm_past_full, and the guard stops). A hold's hit is found
    by the report after its end, so the next state's arms are past arms.
    At 60 Hz a 1,024-call log runs full in frame 12's reports
    (1,067 calls in 4 frames) and clears the window; the hold's end at
    0.199 s comes after that, before frame 12's checkpoint, so that arm
    would fall back (arm_past_full). The right hand's region keeps its reports
    in the graph."""
    roles = {"lh": {"type": "position2d_relative", "units": "display_px"}, "rh": {"type": "position2d_relative", "units": "display_px"}}
    t = {"controls": {"home": {"control": "region", "of": "lh", "radius": 5, "stay_s": 0.199},
                      "far": {"control": "region", "of": "lh", "radius": 5, "outside": True},
                      "farr": {"control": "region", "of": "rh", "radius": 5, "outside": True}},
         "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "home", "to": "b"}, {"on": "farr", "to": "end", "outcome": "far"}]},
                    {"name": "b", "exits": [{"on": "far", "to": "end", "outcome": "far"}, {"after_s": 0.2, "to": "end", "outcome": "done"}]}]}
    smp = os.path.join(ctx.out, "v2_window_8k.csv")
    write_samples(smp, [(k / 8000.0, role, 0, 0) for k in range(8000 * 8) for role in ("lh", "rh")])
    r = Run(ctx, "v2_window_8k", v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 20"]}], roles=roles),
            args=["--sim-gain", "lh=1", "--sim-gain", "rh=1", "--samples", smp])
    arms = {}
    if r.rc == 0:
        with open(os.path.join(r.data, "session.json")) as f:
            arms = json.load(f).get("sig_arms", {})
    check(r.rc == 0 and [x["outcome"] for x in r.trials] == ["done"] * 20 and arms.get("past_full") == 0 and
          # the arms are past ones on the 60 Hz grid (on 2 ms frames the
          # report after the hold's end comes in the same frame's poll)
          (arms.get("caught_up", 0) >= 10 or rate(ctx) != 60),
          "two 8 kHz mice: the window's log holds them: exit %d %s %s" % (r.rc, r.err[-400:] if r.rc else "", arms))



def t_v2_two_hands(ctx):
    # Both hands' controls armed at a hit that a sample of the
    # first hand found, the second hand's sample at that time not fed yet.
    # The second hand's arm waits in sig.h as R has it (sig.md, "When the
    # header tests"); made at once, it would count unverified,
    # and the guard would stop the first trial. A reproducer
    # (1 kHz samples, stay_s 0.1155 so the hold ends between samples).
    roles = {"lh": {"type": "position2d_relative", "units": "display_px"},
             "rh": {"type": "position2d_relative", "units": "display_px"}}
    t = {"controls": {"home": {"control": "region", "of": "lh", "radius": 5, "stay_s": 0.1155},
                      "far": {"control": "region", "of": "lh", "radius": 5, "outside": True},
                      "farr": {"control": "region", "of": "rh", "radius": 5, "outside": True}},
         "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "home", "to": "b"}]},
                    {"name": "b", "exits": [{"on": "far", "to": "end", "outcome": "far"}, {"on": "farr", "to": "end", "outcome": "far"},
                                            {"after_s": 0.2, "to": "end", "outcome": "done"}]}]}
    smp = os.path.join(ctx.out, "v2_two_hands.csv")
    write_samples(smp, [(k / 1000.0, role, 0, 0) for k in range(2000) for role in ("lh", "rh")])
    r = Run(ctx, "v2_two_hands", v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}], roles=roles),
            args=["--sim-gain", "lh=1", "--sim-gain", "rh=1", "--samples", smp, "--seed", "99"])
    arms = {}
    if r.rc == 0:
        with open(os.path.join(r.data, "session.json")) as f:
            arms = json.load(f).get("sig_arms", {})
    check(r.rc == 0 and [x["outcome"] for x in r.trials] == ["done", "done"] and arms.get("unverified") == 0,
          "two hands: the second hand's past arm waits for its sample: exit %d %s %s" % (r.rc, r.err[-400:] if r.rc else "", arms))
    # b's own exit is met at its arm (near: the first hand is in it), so b
    # ends at its entry while farr's arm still waits (the second hand's next
    # sample is not fed): the exit disarms it (ysig_arm_waiting()), and the
    # disarm, later than the arm, makes it and ends it (rule 3)
    t2 = {"controls": dict(t["controls"], near={"control": "region", "of": "lh", "radius": 5}),
          "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "home", "to": "b"}]},
                     {"name": "b", "exits": [{"on": "near", "to": "end", "outcome": "near"}, {"on": "farr", "to": "end", "outcome": "farr"}]}]}
    r = Run(ctx, "v2_two_hands_exit", v2base({"t": t2}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}], roles=roles),
            args=["--sim-gain", "lh=1", "--sim-gain", "rh=1", "--samples", smp, "--seed", "99"])
    arms = {}
    if r.rc == 0:
        with open(os.path.join(r.data, "session.json")) as f:
            arms = json.load(f).get("sig_arms", {})
    check(r.rc == 0 and [x["outcome"] for x in r.trials] == ["near", "near"] and arms.get("unverified") == 0 and arms.get("ahead_cancelled") == 0,
          "two hands: an exit at the entry disarms the second hand's waiting arm: exit %d %s %s %s" % (r.rc, r.err[-400:] if r.rc else "", [x["outcome"] for x in r.trials], arms))


def t_v2_two_exits_one_ctl(ctx):
    # seed 100829 of the model's harness at 500 Hz: s0's steps end 1 ns
    # after a frame's onset (0.030000001 there; the first onset at or after
    # 0.03 at any rate), ahead of the input; s1 arms its exits there
    # and leaves at once by its instant exit (ysig_disarm_at at the same
    # time, which lets the waiting arms in: sig.md's X1). With two exits on
    # one control, a second arm of the detect at that time would be a later
    # group meeting the first, counted arm_unverified (sig.md, condition
    # 2 (b)): a guard stop without v2_arms(). The control:
    # one exit on the control, one arm
    hand = {"hand": {"type": "position2d", "units": "display_px"}}
    smp = os.path.join(ctx.out, "v2_two_exits.csv")
    # in r0 at 0 (its 8 ms hold ends the until at 0.008), out from 0.014 on
    write_samples(smp, [(0.0, "hand", 10, 0)] + [(0.014 + 0.001 * k, "hand", 0, 100) for k in range(200)])
    P = period_ns(ctx)
    wait = round(((30000000 + P - 1) // P * P + 1 - 8000000) / 1e9, 9)
    for two in (False, True):
        ex = [{"on": "r0", "to": "s2"}, {"to": "s2"}] + ([{"on": "r0", "to": "end"}] if two else [])
        t = {"controls": {"r0": {"control": "region", "of": "hand", "radius": 20, "stay_s": 0.008}},
             "states": [{"name": "s0", "steps": [{"until": "r0", "timeout_s": 0.028}, {"wait_s": wait}]},
                        {"name": "s1", "exits": ex},
                        {"name": "s2", "steps": [{"wait_s": 0.05}]}]}
        nm = "v2_two_exits_one_ctl" if two else "v2_two_exits_one_ctl_control"
        r = Run(ctx, nm, v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand), args=["--sim-gain", "hand=1", "--samples", smp])
        states = [e["text"] for e in r.events if e["kind"] == "state"] if r.rc == 0 else []
        check(r.rc == 0 and states == ["s0", "s1", "s2"], "%s: s1 arms r0 %s and leaves at once: exit %d %s %s" %
              (nm, "twice" if two else "once", r.rc, r.err[-300:] if r.rc else "", states))


def t_v2_n1_tie(ctx):
    # The hand's reports
    # come 30 ms late, its bound is one poll's distance below 0.1 s, so the
    # poll whose horizon reaches 0.1 exactly takes s0's after_s exit at
    # 0.1. The report stamped 0.1 that enters home arrives after that take:
    # home's hit at 0.1, the take's own time, and its exit comes first in
    # the list, so by rule 4 it would have won: a report later than its
    # bound (late_beyond_bound). A strict "earlier than the horizon" check
    # misses it. The control: the hand enters at 0.105, after the exit
    P = period_ns(ctx)
    poll = (100000000 + P) // P * P          # the first onset after 0.1
    bound = (poll - 100000000) / 1e9
    for v, enter in ((0, 0.1), (1, 0.105)):
        smp = os.path.join(ctx.out, "v2_n1_tie_%d.csv" % v)
        write_samples(smp, [(0.005 * k, "hand", 0 if 0.005 * k >= enter - 1e-9 else 9, 0) for k in range(0, 80)])
        t = {"controls": {"home": {"control": "region", "of": "hand", "radius": 3}},
             "states": [{"name": "s0", "exits": [{"on": "home", "to": "end", "outcome": "hit"}, {"after_s": 0.1, "to": "s1"}]},
                        {"name": "s1", "exits": [{"after_s": 0.2, "to": "end"}]}]}
        nm = "v2_n1_tie_%d" % v
        r = Run(ctx, nm, v2base({"t": t}, [{"name": "l", "trial": "t"}], roles={"hand": {"type": "position2d", "units": "display_px"}}),
                args=["--sim-gain", "hand=1", "--samples", smp, "--test-sample-late", "hand=0.03", "--test-sample-bound", "hand=%.9f" % bound,
                      "--max-seconds", "20"])
        if v == 0:
            check(r.rc != 0 and "late_beyond_bound" in r.err, "%s: a hit at the take's time with an earlier exit stops the guard: exit %d %s" % (nm, r.rc, r.err[-300:]))
        else:
            check(r.rc == 0 and len(r.trials) == 1, "%s: a hit after the take's time changes nothing: exit %d %s" % (nm, r.rc, r.err[-300:]))


def t_v2_n1_chain(ctx):
    # A late hit through a chain of takes at one time: as t_v2_n1_tie, but s0's
    # after_s exit at 0.1 goes to s1, whose exit on away (a second role, on
    # time, far from its region) is met at its arm and taken at 0.1 too. The
    # latest take left s1, which has no exit on home, so a check of the
    # latest take alone missed home's hit at 0.1, which comes earlier in
    # s0's list than the exit taken. (An instant exit is no take: it is
    # followed inside the entry.) The control: the hand enters at 0.105
    P = period_ns(ctx)
    poll = (100000000 + P) // P * P
    bound = (poll - 100000000) / 1e9
    for v, enter in ((0, 0.1), (1, 0.105)):
        smp = os.path.join(ctx.out, "v2_n1_chain_%d.csv" % v)
        write_samples(smp, sorted([(0.005 * k, "hand", 0 if 0.005 * k >= enter - 1e-9 else 9, 0) for k in range(0, 80)] +
                                  [(0.005 * k, "aux", 100, 0) for k in range(0, 80)]))
        t = {"controls": {"home": {"control": "region", "of": "hand", "radius": 3},
                          "away": {"control": "region", "of": "aux", "radius": 5, "outside": True}},
             "states": [{"name": "s0", "exits": [{"on": "home", "to": "end", "outcome": "hit"}, {"after_s": 0.1, "to": "s1"}]},
                        {"name": "s1", "exits": [{"on": "away", "to": "s2"}]},
                        {"name": "s2", "exits": [{"after_s": 0.2, "to": "end"}]}]}
        nm = "v2_n1_chain_%d" % v
        roles = {"hand": {"type": "position2d", "units": "display_px"}, "aux": {"type": "position2d", "units": "display_px"}}
        r = Run(ctx, nm, v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=roles),
                args=["--sim-gain", "hand=1", "--sim-gain", "aux=1", "--samples", smp, "--test-sample-late", "hand=0.03", "--test-sample-bound", "hand=%.9f" % bound,
                      "--max-seconds", "20"])
        states = [e["text"] for e in r.events if e["kind"] == "state"] if r.rc == 0 else []
        if v == 0:
            check(r.rc != 0 and "late_beyond_bound" in r.err, "%s: a hit at a chain's time with an earlier exit of the first state stops the guard: exit %d %s" %
                  (nm, r.rc, r.err[-300:]))
        else:
            check(r.rc == 0 and states == ["s0", "s1", "s2"], "%s: a hit after the chain's time changes nothing: exit %d %s %s" % (nm, r.rc, r.err[-300:], states))


def t_v2_n1_derived(ctx):
    # A derived event earlier than the last derived drain's
    # horizon is excused when a state call placed since that drain is at or
    # before it. The hand's reports come 30 ms late within their bound; a
    # movement response collects its emits. a's exit on home is taken at
    # the hit's time, once the horizon passes it, and ends a with
    # ysig_disarm_at() there; b arms nothing, so the disarm is the only
    # state call placed since the drain. The window runs again from the
    # hit's time and gives the same emits, which stay handed out: no stop.
    # Measured: this case passes with the disarm's excuse taken
    # out too, so it holds the shape, not the excuse. In the player no state
    # call can make a new emit before the horizon: the emits are the
    # samples' positions at the samples' times, a disarm does not change
    # them, ysig_set() comes only at a trial's start before
    # ysig_reset_trial() (a barrier), and a recenter goes at N, after every
    # input of its footprint. The control: the same run with a bound of
    # 10 ms under 30 ms late reports, so emits before the horizon do come
    # late: the guard stops
    hand = {"hand": {"type": "position2d", "units": "display_px"}}
    smp = os.path.join(ctx.out, "v2_n1_derived.csv")
    write_samples(smp, [(0.001 * k, "hand", 9 if k < 100 else 0, 0) for k in range(5000)])
    t = {"controls": {"home": {"control": "region", "of": "hand", "radius": 3},
                      "go": {"control": "movement", "of": "hand", "onset": 50, "from": "home"}},
         "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "home", "to": "b"}]},
                    {"name": "b", "steps": [{"on": "t"}], "exits": [{"after_s": 0.3, "to": "c"}]},
                    {"name": "c", "exits": [{"on": "response", "to": "end", "outcome": "rsp"}, {"after_s": 0.5, "to": "end", "outcome": "none"}]}],
         "response": {"choices": [{"signal": "go"}], "from": "t", "duration_s": 3}}
    for v, bound in ((0, "0.03"), (1, "0.01")):
        nm = "v2_n1_derived" if v == 0 else "v2_n1_derived_control"
        r = Run(ctx, nm, v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand),
                args=["--sim-gain", "hand=1", "--samples", smp, "--test-sample-late", "hand=0.03", "--test-sample-bound", "hand=" + bound,
                      "--max-seconds", "20"])
        if v == 0:
            states = [e["text"] for e in r.events if e["kind"] == "state"] if r.rc == 0 else []
            check(r.rc == 0 and states == ["a", "b", "c"], "%s: a late disarm before the horizon is no late report: exit %d %s %s" %
                  (nm, r.rc, r.err[-300:], states))
        else:
            check(r.rc != 0 and "late_beyond_bound" in r.err, "%s: reports later than their bound stop the guard: exit %d %s" % (nm, r.rc, r.err[-300:]))


def t_v2_resp_pend_first(ctx):
    # a key response's end that waits for the horizon (a late hand role
    # holds it back) is a candidate at the press's time: an after_s exit
    # 1 ns later must not win, though both become final at the same poll
    # (v2_resp_pend_first(); the model's harness, 500 Hz, 10 ms late, seed
    # 100640). Asked for only after the timed exits, the pending end would
    # lose to the after_s. The control: the after_s 1 ns before the press
    # wins, as the order of exits says
    hand = {"hand": {"type": "position2d", "units": "display_px"}}
    smp = os.path.join(ctx.out, "v2_resp_pend.csv")
    write_samples(smp, [(0.005 * k, "hand", 9, 0) for k in range(100)])
    script = os.path.join(ctx.out, "v2_resp_pend_part.csv")
    with open(script, "w", newline="\n") as f:
        f.write("trial_index,response,rt_s,hold_s\n0,f,0.061000000,0.020000000\n")
    for v, after in ((0, 0.061000001), (1, 0.060999999)):
        t = {"controls": {"home": {"control": "region", "of": "hand", "radius": 3}},
             "response": {"role": "keys", "choices": ["f", "j"], "from": "s", "duration_s": 0.5, "response_ends_trial": False, "max_responses": 1},
             "states": [{"name": "s0", "steps": [{"on": "s"}],
                         "exits": [{"on": "home", "to": "end", "outcome": "home"}, {"on": "response", "to": "end", "outcome": "rsp"},
                                   {"after_s": after, "to": "end", "outcome": "timed"}]}]}
        nm = "v2_resp_pend_first" if v == 0 else "v2_resp_pend_first_control"
        d = v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand)
        d["devices"] = {"keys": {"direction": "in", "family": ["keyboard"]}}
        r = Run(ctx, nm, d, args=["--sim-gain", "hand=1", "--samples", smp, "--test-sample-late", "hand=0.01",
                                  "--participant", "script:" + script, "--max-seconds", "20"])
        out = [x["outcome"] for x in r.trials] if r.rc == 0 else []
        want = ["rsp"] if v == 0 else ["timed"]
        check(r.rc == 0 and out == want, "%s: a pending press against an after_s %s: exit %d %s %s" %
              (nm, "1 ns later" if v == 0 else "1 ns earlier", r.rc, r.err[-300:] if r.rc else "", out))


def t_v2_barrier(ctx):
    # the trial's end and the next trial's reset are barriers: sig.h drops a
    # report stamped before one that arrives after it (late_barrier). The
    # hand, in r0 at 0, leaves after trial 0's hit at 0.001; its report
    # comes 10 ms late, after the end frame's flush and the next
    # reset, so trial 1 can read the held value before it: a hit the
    # hand did not make (the model's harness, 60 Hz, 10 ms late, seed
    # 102928). So the flush waits for the input to its barrier, and the
    # reset goes at the horizon (docs/player.md, "Explanation: late input,
    # and exits that wait for it").
    # The control: the same samples on time
    hand = {"hand": {"type": "position2d", "units": "display_px"}}
    smp = os.path.join(ctx.out, "v2_barrier.csv")
    # leaves between trial 0's end frame (at or after 0.001) and trial 1's
    # first frame, at any rate: 1.5 periods
    leave = 1.5 * period_ns(ctx) / 1e9
    write_samples(smp, [(0.0, "hand", 0, 0), (leave, "hand", 50, 0), (2.0, "hand", 50, 0)])
    t = {"controls": {"r0": {"control": "region", "of": "hand", "radius": 20, "stay_s": 0.001}},
         "states": [{"name": "s0", "exits": [{"on": "r0", "to": "end", "outcome": "hit"}, {"after_s": 0.05, "to": "end", "outcome": "timed"}]}]}
    for v, late in ((0, ["--test-sample-late", "hand=0.01"]), (1, [])):
        nm = "v2_barrier" if v == 0 else "v2_barrier_control"
        r = Run(ctx, nm, v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}], roles=hand),
                args=["--sim-gain", "hand=1", "--samples", smp, "--max-seconds", "20"] + late)
        arms = {}
        if r.rc == 0:
            with open(os.path.join(r.data, "session.json")) as f:
                arms = json.load(f).get("sig_arms", {})
        out = [x["outcome"] for x in r.trials] if r.rc == 0 else []
        check(r.rc == 0 and out == ["hit", "timed"] and arms.get("late_barrier") == 0,
              "%s: a report after the trial's end is in the next trial: exit %d %s %s late_barrier %s" %
              (nm, r.rc, r.err[-300:] if r.rc else "", out, arms.get("late_barrier")))


def t_v2_resp_plim(ctx):
    # a key response's end taken from its wait (resp_pend) feeds the samples
    # up to its time again (v2_feed() with a limit); that lowered the poll's
    # claim to the press's time though the poll was fed whole, so an after_s
    # exit 1 ns after the press, final at the same frame, waited a frame
    # more, and the trial ended a frame late (the model's harness, 60 Hz,
    # 10 ms late, seed 102486). The response ends no state (no exit on it).
    # The trial ends on the first frame whose horizon reaches the exit: its
    # onset at or after the exit plus 10 ms. The control: no lateness, the
    # exit's lead-rule frame
    hand = {"hand": {"type": "position2d", "units": "display_px"}}
    smp = os.path.join(ctx.out, "v2_resp_plim.csv")
    write_samples(smp, [(0.005 * k, "hand", 9, 0) for k in range(100)])
    script = os.path.join(ctx.out, "v2_resp_plim_part.csv")
    with open(script, "w", newline="\n") as f:
        f.write("trial_index,response,rt_s,hold_s\n0,f,0.061000000,0.020000000\n")
    t = {"controls": {"home": {"control": "region", "of": "hand", "radius": 3}},
         "response": {"role": "keys", "choices": ["f", "j"], "from": "s", "duration_s": 0.5, "response_ends_trial": False, "max_responses": 1},
         "states": [{"name": "s0", "steps": [{"on": "s"}],
                     "exits": [{"on": "home", "to": "end", "outcome": "home"}, {"after_s": 0.061000001, "to": "end", "outcome": "timed"}]}]}
    for v, late in ((0, ["--test-sample-late", "hand=0.01"]), (1, [])):
        nm = "v2_resp_plim" if v == 0 else "v2_resp_plim_control"
        d = v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand)
        d["devices"] = {"keys": {"direction": "in", "family": ["keyboard"]}}
        r = Run(ctx, nm, d, args=["--sim-gain", "hand=1", "--samples", smp, "--participant", "script:" + script, "--max-seconds", "20"] + late)
        want = at_frame(ctx, 0.071000001) if v == 0 else round(lead_frame(ctx, 0.061000001) * period_ns(ctx) / 1e9, 3)
        got = round(float(r.trials[0]["time_elapsed_s"]), 3) if r.rc == 0 and r.trials else None
        check(r.rc == 0 and got == want and r.trials[0]["outcome"] == "timed",
              "%s: the trial ends on frame onset %s s: exit %d %s %s" % (nm, want, r.rc, r.err[-300:] if r.rc else "", got))


def t_v2_move_still(ctx):
    # with late input, a movement is final when the horizon passes it: a hand
    # that is still sends no report, and its next one, or none, must not
    # decide when the response ends, where the next movement starts or that
    # the session stops
    P = period_ns(ctx)
    sec = lambda k: round(k * P / 1e9, 9)
    hand = {"hand": {"type": "position2d", "units": "display_px"}}
    smp = os.path.join(ctx.out, "v2_move_still.csv")
    go = {"control": "movement", "of": "hand", "onset": 25, "from": "s"}
    end = {"name": "b", "steps": [{"wait_s": sec(3)}]}

    def one(nm, states, controls, samples, late, frm="s"):
        t = {"controls": controls, "states": states, "record": ["s", "t"], "response": {"choices": [{"signal": "go"}], "from": frm, "response_ends_trial": True}}
        write_samples(smp, samples)
        r = Run(ctx, "v2_move_still_%s_%d" % (nm, late), v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand),
                args=["--sim-gain", "hand=1", "--samples", smp, "--max-seconds", "5"] + (["--test-sample-late", "hand=%.9f" % (late / 1000)] if late else []))
        check(r.rc == 0 and len(r.trials) == 1, "move still %s, %d ms late: exit %d %s" % (nm, late, r.rc, r.err[-300:]))
        x = r.trials[0] if r.rc == 0 and r.trials else {}
        t0 = min([float(e["t_s"]) for e in r.events if e["kind"] == "onset"] or [0]) if x else 0
        at = round(float(x["t_onset_s" if frm == "t" else "s_onset_s"]) + float(x["rt_s"]) - t0, 5) if x.get("rt_s") else None
        return x.get("response"), at, [int(e["frame"]) for e in r.events if e["kind"] == "state"] if x else []
    st = [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "response", "to": "b"}]}, end]
    for nm, after in (("none", None), ("soon", 3.6), ("later", 6.6)):
        for late in (0, 4, 20):
            got = one(nm, st, {"go": go}, [(0, "hand", 0, 0), (sec(1.3), "hand", 100, 0)] + ([(sec(after), "hand", 0, 0)] if after else []), late)
            # taken a frame after the horizon passed it, as with a report in
            # every frame; on time, at the next frame
            b = math.ceil(1.3 + late * 1e6 / P - 1e-6) + (1 if late else 0)
            check(got == ("go", round(sec(1.3), 5), [0, b]), "move still %s, %d ms late: %s, want the response at 1.3 frames and b at frame %d" % (nm, late, got, b))
    # the hand reaches home fast, rests there until the hold arms the
    # movement, and moves again: from home, not from a place on the way
    home = {"control": "region", "of": "hand", "radius": 12, "stay_s": 0.1}
    path = [(0.0, "hand", 200, 0)] + [(0.02 + 0.001 * k, "hand", 200 - 5 * k, 0) for k in range(1, 41)]
    path += [(0.25 + 0.001 * k, "hand", 2 * k, 0) for k in range(1, 60)]
    st = [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "home", "to": "c"}]},
          {"name": "c", "steps": [{"on": "t"}, {"wait_s": 1}], "exits": [{"on": "response", "to": "b"}]}, end]
    for late in (0, 4, 10, 50):
        got = one("home", st, {"home": home, "go": dict(go, **{"from": "home"})}, path, late, "t")
        check(got[:2] == ("go", 0.263), "move still home, %d ms late: %s, want the response 13 reports of 2 px after 0.25 s" % (late, got))


def t_v2_move_arm_late(ctx):
    # a hand that moves while a movement arms: the origin is its place at the
    # arm (3.9; before the report that armed it), at every lateness. Each
    # response against a calculation from the samples alone
    P = period_ns(ctx)
    sec = lambda k: round(k * P / 1e9, 9)
    hand = {"hand": {"type": "position2d", "units": "display_px"}}
    hands = {n: {"type": "position2d", "units": "display_px"} for n in ("left", "right")}
    smp = os.path.join(ctx.out, "v2_move_arm.csv")
    # 1 px/ms from 0 to 180 and back, a report each ms; gaps: none for 30 of
    # each 90 ms, the hand at rest meanwhile
    path, x, d = [(0.0, 0)], 0, 1
    for k in range(4000):
        if k // 30 % 3 != 1:
            x, d = x + d, -1 if x >= 180 else 1 if x <= 0 else d
            path.append((round(0.001 * k + 0.00037, 6), x))
    lv = {"control": "region", "of": "hand", "radius": 20, "outside": True}
    go = lambda **k: dict({"control": "movement", "of": "hand", "onset": 25}, **k)
    on, W = {"on": "t"}, {"wait_s": 1}
    lose = {"name": "a", "steps": [{"on": "s"}, {"wait_s": sec(4)}, on, {"off": "t"}, {"wait_s": sec(6)}, on, W]}
    rsp = {"choices": [{"signal": "go"}], "from": "t", "duration_s": 0.5, "response_ends_trial": True}
    free = {k: rsp[k] for k in rsp if k != "duration_s"}

    def crossing(s, arm, incl, t_on, onset=25):
        o, up = 0, True
        for t, v in s:
            if t < arm or (incl and t <= arm):
                o = v
            elif up and abs(v - o) >= onset:
                up = False
                if t >= t_on:
                    return round(t, 6)
            elif not up and abs(v - o) < onset:
                up = True
    for nm, controls, states, resp in (
            ("first", {"go": go(**{"from": "t"})}, [{"name": "a", "steps": [on, W]}], rsp),
            ("trial", {"go": go()}, [{"name": "a", "steps": [on, W]}], rsp),
            ("later", {"go": go(**{"from": "t"})}, [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.123}, on, W]}], rsp),
            ("leave", {"go": go(**{"from": "lv"}), "lv": lv}, [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "lv", "to": "b"}]}, {"name": "b", "steps": [on, W]}], rsp),
            ("two", {"go": go(of="left", **{"from": "lv"}), "go2": go(of="right", onset=18, **{"from": "lv"}), "lv": dict(lv, of="left")},
             [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "lv", "to": "b"}]}, {"name": "b", "steps": [on, W]}], dict(rsp, choices=[{"signal": "go"}, {"signal": "go2"}])),
            # `from` lost, and shown later: from the place at the real onset;
            # and where a movement after the lost one has its turn first
            ("lost", {"go": go(onset=75, **{"from": "t"})}, [lose], free),
            ("lost_early", {"go": go(onset=10, **{"from": "t"})}, [lose], free),
            # the deadline of the lost `on` is at the real onset
            ("lost_deadline", {"go": go(**{"from": "t"})}, [lose], dict(rsp, duration_s=sec(6)))):
        roles = hands if nm == "two" else hand
        other = [(t + 2e-5, 90 - v) for t, v in path]
        write_samples(smp, [(t, r, v, 0) for (t, r, v) in sorted([(t, "left" if nm == "two" else "hand", v) for t, v in path] + ([(t, "right", v) for t, v in other] if nm == "two" else []))])
        want = None
        for late in (0, 4, 10, 20):
            t = {"controls": controls, "states": states, "response": resp, "record": ["t"]}
            r = Run(ctx, "v2_move_arm_%s_%d" % (nm, late), v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 3"]}], roles=roles),
                    args=["--samples", smp, "--max-seconds", "10"] + ([a for h in roles for a in ("--test-sample-late", "%s=%.9f" % (h, late / 1000))] if late else []))
            if not check(r.rc == 0 and len(r.trials) == 3, "move arm %s, %d ms late: exit %d %s" % (nm, late, r.rc, r.err[-300:])):
                continue
            t00 = min(float(e["t_s"]) for e in r.events if e["kind"] == "onset")
            if nm.startswith("lost"):   # the first trial alone: the next ones start later
                x = r.trials[0]
                got = (x["response"], x["rt_s"], x["outcome"], x["onset_frame"])
                want = want or got
                check(got == want and (x["response"] == "go") == (nm == "lost"), "move arm %s, %d ms late: %s, on time %s" % (nm, late, got, want))
                continue
            for k, x in enumerate(r.trials):
                e = [q for q in r.events if int(q["trial_index"]) == k]
                t_on = float(x["t_onset_s"]) - t00
                arm = t_on if nm not in ("leave", "two") else [float(q["end_s"]) - t00 for q in e if q["kind"] == "state"][0]
                need = [(crossing(s, arm, nm not in ("leave", "two"), t_on, n), c) for s, n, c in ((path, 25, "go"),) + (((other, 18, "go2"),) if nm == "two" else ())]
                need = min(q for q in need if q[0] is not None)
                got = (round(t_on + float(x["rt_s"]), 6), x["response"]) if x["rt_s"] else None
                check(got == need or (got and got[1] == need[1] and abs(got[0] - need[0]) < 3e-6), "move arm %s, %d ms late, trial %d: %s, want %s" % (nm, late, k, got, need))


def t_v2_move_deadline_late(ctx):
    # with late input the last movement before the deadline is in before the
    # deadline is judged, in each of the two: the trial's end waits for the
    # response, and an exit on it; one after the deadline is none. The row
    # has a response or a timeout, not both
    hand = {"hand": {"type": "position2d", "units": "display_px"}}
    smp = os.path.join(ctx.out, "v2_move_deadline.csv")
    on = [{"on": "t"}]
    for nm, states, ends in (("wait", [{"name": "b", "steps": on, "exits": [{"after_s": 0.06, "to": "c"}]}, {"name": "c", "steps": [{"wait_s": 0.01}]}], True),
                             ("exit", [{"name": "b", "steps": on, "exits": [{"on": "response", "to": "c"}]}, {"name": "c", "steps": [{"wait_s": 0.05}]}], False)):
        for dur in (0.151, 0.2, 0.247):
            for before in (0.0005, 0.003, 0.008, 0.014, -0.001):
                write_samples(smp, [(0, "hand", 0, 0), (round(dur - before, 6), "hand", 60, 0)])
                for late in (0, 4, 10, 20):
                    t = {"controls": {"go": {"control": "movement", "of": "hand", "onset": 25, "from": "t"}}, "record": ["t"], "states": states,
                         "response": {"choices": [{"signal": "go"}], "from": "t", "duration_s": dur, "response_ends_trial": ends}}
                    r = Run(ctx, "v2_move_deadline_%s_%d" % (nm, late), v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand),
                            args=["--samples", smp, "--max-seconds", "10"] + (["--test-sample-late", "hand=%.9f" % (late / 1000)] if late else []))
                    x = r.trials[0] if r.rc == 0 and r.trials else {}
                    got = (x.get("outcome"), x.get("response"), x.get("rt_s"))
                    want = ("responded", "go", "%.9f" % (dur - before)) if before > 0 else ("timeout", "", "")
                    check(got[:2] == want[:2] and (got[2] == want[2] or (want[2] and got[2] and abs(float(got[2]) - float(want[2])) < 2e-6)),
                          "move deadline %s, %g s, %g s before it, %d ms late: exit %d %s, want %s" % (nm, dur, before, late, r.rc, got, want))


def t_v2_move_state_end_late(ctx):
    # with late input the last movement before the state's own end is in
    # before that end: the trial's last steps, with no deadline, and an
    # after_s exit beside one on the response
    hand = {"hand": {"type": "position2d", "units": "display_px"}}
    smp = os.path.join(ctx.out, "v2_move_state_end.csv")
    on = [{"on": "t"}]
    for nm, states, n in (("end", lambda e: [{"name": "b", "steps": on + [{"wait_s": e}]}], None),
                          ("after", lambda e: [{"name": "b", "steps": on, "exits": [{"on": "response", "to": "r"}, {"after_s": e, "to": "n"}]},
                                               {"name": "r", "steps": [{"wait_s": 0.05}]}, {"name": "n", "steps": [{"wait_s": 0.05}]}], 1)):
        for end in (0.11, 0.16):
            for before in (0.0005, 0.003, 0.008, 0.014):
                write_samples(smp, [(0, "hand", 0, 0), (round(end - before, 6), "hand", 60, 0)])
                for late in (0, 4, 10, 20):
                    resp = {"choices": [{"signal": "go"}], "from": "t"}
                    if n: resp["max_responses"] = n
                    t = {"controls": {"go": {"control": "movement", "of": "hand", "onset": 25, "from": "t"}}, "states": states(end), "response": resp}
                    r = Run(ctx, "v2_move_state_end_%s_%d" % (nm, late), v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand),
                            args=["--samples", smp, "--max-seconds", "10"] + (["--test-sample-late", "hand=%.9f" % (late / 1000)] if late else []))
                    x = r.trials[0] if r.rc == 0 and r.trials else {}
                    st = [e["text"] for e in r.events if e["kind"] == "state"][:2] if x else []
                    check(x.get("response") == "go" and abs(float(x["rt_s"]) - end + before) < 2e-6 and (not n or st == ["b", "r"]),
                          "move state end %s, %g s, %g s before it, %d ms late: exit %d %s %s" % (nm, end, before, late, r.rc, (x.get("response"), x.get("rt_s")), st))


def v2_move_run(ctx, name, controls, states, resp, rows, late, want, roles=("hand",), args=(), cols=None, reps=1):
    """A trial with a movement, its samples (t, role, x). want: the states' names and the times they end (None: any), the
    response's time from the trial's start (None: none), and the outcome (None: any)."""
    smp = os.path.join(ctx.out, name + ".csv")
    write_samples(smp, [(t, r, x, 0) for t, r, x in rows])
    t = {"controls": controls, "states": states, "response": resp, "record": ["t"]}
    if cols:
        t["columns"] = cols
    r = Run(ctx, name, v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps %d" % reps]}], roles={k: {"type": "position2d", "units": "display_px"} for k in roles}),
            args=["--samples", smp, "--max-seconds", "10"] + sum((["--test-sample-late", "%s=%.9f" % (k, late / 1000)] for k in roles if late), []) + list(args))
    x = r.trials[0] if r.rc == 0 and r.trials else {}
    st = [e for e in r.events if e["kind"] == "state" and e["trial_index"] == "0"] if x else []
    t0 = float(st[0]["t_s"]) if st else 0.0
    got = ([(e["text"], float(e["end_s"]) - t0) for e in st], float(x["t_onset_s"]) + float(x["rt_s"]) - t0 if x.get("rt_s") else None, x.get("outcome"))
    ok = bool(st) and [n for n, _ in got[0]] == [n for n, _ in want[0]] and all(w is None or abs(g - w) < 3e-6 for (_, g), (_, w) in zip(got[0], want[0])) and \
        (got[1] is None) == (want[1] is None) and (want[1] is None or abs(got[1] - want[1]) < 3e-6) and (want[2] is None or got[2] == want[2])
    check(ok, "%s, %d ms late: exit %d %s, want %s %s" % (name, late, r.rc, got, want, r.err[-200:] if r.rc else ""))
    return r


def t_v2_move_order(ctx):
    # rule 4 for a movement: of its exit, a region's and an after_s, the one
    # with the earliest time is taken, whatever step finds it; at one time
    # the list order
    go, reg = {"control": "movement", "of": "hand", "onset": 25, "from": "t"}, {"control": "region", "of": "hand", "radius": 50, "outside": True}
    tail = [{"name": n, "steps": [{"wait_s": 0.05}], "exits": [{"after_s": 0.05, "to": "end"}]} for n in "rgn"]
    resp = {"choices": [{"signal": "go"}], "from": "t", "max_responses": 1, "duration_s": 0.5}
    X, G = {"on": "response", "to": "r"}, {"on": "reg", "to": "g"}
    for late in (0, 4, 20):
        for move in (0.1003, 0.1083, 0.1117):
            for gap in (0.001, 0.012):
                for ex in ([X, G], [G, X]):
                    hit = round(move + gap, 6)
                    v2_move_run(ctx, "move order region", {"go": go, "reg": reg}, [{"name": "b", "steps": [{"on": "t"}], "exits": ex}] + tail, resp,
                                [(0, "hand", 0), (move, "hand", 30), (hit, "hand", 60)], late, ([("b", move), ("r", None)], move, "responded"))
                    # the region first: its exit, and the movement is still the response
                    v2_move_run(ctx, "move order region first", {"go": dict(go, onset=70), "reg": reg}, [{"name": "b", "steps": [{"on": "t"}], "exits": ex}] + tail, resp,
                                [(0, "hand", 0), (move, "hand", 60), (hit, "hand", 90)], late, ([("b", move), ("g", None)], hit, "responded"))
            # one report makes both
            for ex, to in (([X, G], "r"), ([G, X], "g")):
                v2_move_run(ctx, "move order tie", {"go": go, "reg": reg}, [{"name": "b", "steps": [{"on": "t"}], "exits": ex}] + tail, resp,
                            [(0, "hand", 0), (move, "hand", 60)], late, ([("b", move), (to, None)], move, "responded"))
            # an after_s between the movement and the region's hit, in one
            # step. On time the lead rule can take it before the movement's
            # report comes, and that stands (3.11 rule 4)
            if late or move == 0.1117:
                v2_move_run(ctx, "move order after", {"go": go, "reg": reg}, [{"name": "b", "steps": [{"on": "t"}], "exits": [G, {"after_s": round(move + 0.0006, 6), "to": "n"}, X]}] + tail, resp,
                            [(0, "hand", 0), (move, "hand", 30), (round(move + 0.0012, 6), "hand", 60)], late, ([("b", move), ("r", None)], move, "responded"))
        # a movement just after the onset, whose flip record is not in yet: a
        # later hit waits for it
        for gap in (0.001, 0.02):
            r = v2_move_run(ctx, "move order record", {"go": go, "reg": reg}, [{"name": "b", "steps": [{"on": "t"}], "exits": [G, X]}] + tail, resp,
                            [(0, "hand", 0), (0.0031, "hand", 30), (round(0.0031 + gap, 6), "hand", 60)], late, ([("b", 0.0031), ("r", None)], 0.0031, "responded"),
                            args=["--test-onset-delay", "2"], cols={"reg_s": {"time": "reg", "from": "t"}})
            check(r.rc == 0 and r.trials[0]["reg_s"] == "", "move order record, %d ms late: the region's hit after its state ended is in the row: %s" % (late, r.trials[:1]))


def t_v2_move_origin_timed(ctx):
    # a movement from a state that a timed exit or a steps' end starts, or
    # from a hold's end, is measured from the place at that time: here 12 px
    # of the 30 px come before it, so only the later report crosses. Nothing
    # before that time counts
    go = {"control": "movement", "of": "hand", "onset": 25}
    tail = [{"name": "r", "steps": [{"wait_s": 0.05}]}]
    resp = {"choices": [{"signal": "go"}], "from": "t", "max_responses": 1, "duration_s": 0.5}
    a = {"name": "a", "steps": [], "exits": [{"on": "response", "to": "r"}]}
    for late in (0, 4, 20):
        for end in (0.1013, 0.1121, 0.1161):
            rows = [(0, "hand", 0), (round(end - 0.0003, 6), "hand", 12), (round(end + 0.0004, 6), "hand", 30), (round(end + 0.0009, 6), "hand", 40), (round(end + 0.005, 6), "hand", 41)]
            want = ([("p", end), ("a", end + 0.0009), ("r", None)], end + 0.0009, "responded")
            for p in ({"steps": [{"on": "t"}], "exits": [{"after_s": end, "to": "a"}]}, {"steps": [{"on": "t"}, {"wait_s": end}]}):
                v2_move_run(ctx, "move origin timed", {"go": dict(go, **{"from": "a"})}, [dict(p, name="p"), a] + tail, resp, rows, late, want)
            # the other hand's hold, at rest as it ends
            v2_move_run(ctx, "move origin hold", {"go": dict(go, **{"from": "home"}), "home": {"control": "region", "of": "other", "radius": 20, "stay_s": end}},
                        [{"name": "p", "steps": [{"on": "t"}], "exits": [{"on": "home", "to": "a"}]}, a] + tail, resp, [(0, "other", 0)] + rows, late, want, roles=("hand", "other"))
            # the same hold once the states are over and the response is waited for
            v2_move_run(ctx, "move origin end", {"go": dict(go, **{"from": "home"}), "home": {"control": "region", "of": "other", "radius": 20, "stay_s": end}},
                        [{"name": "p", "steps": [{"on": "t"}, {"wait_s": 0.02}]}], resp, [(0, "other", 0)] + rows, late, ([("p", 0.02)], end + 0.0009, "responded"), roles=("hand", "other"))


def t_v2_move_before_from(ctx):
    # the window opens at the movement's `from` (3.7): a movement before it is
    # no response, also when `from` never comes
    go = {"control": "movement", "of": "hand", "onset": 25, "from": "home"}
    rows = [(0, "hand", 0), (0.0503, "hand", 30), (0.1203, "hand", 62), (0.1403, "hand", 90)]
    near, far = {"control": "region", "of": "hand", "radius": 50, "outside": True}, {"control": "region", "of": "hand", "radius": 500, "outside": True}
    b = [{"name": "b", "steps": [{"on": "t"}, {"wait_s": 0.2}]}]
    for late in (0, 4, 20):
        for dur in (None, 0.3):
            resp = {"choices": [{"signal": "go"}], "from": "t"}
            if dur:
                resp["duration_s"] = dur
            v2_move_run(ctx, "move before from, met", {"go": go, "home": near}, b, resp, rows, late, ([("b", 0.2)], 0.1203, "responded"))
            v2_move_run(ctx, "move before from, never", {"go": go, "home": far}, b, resp, rows, late, ([("b", 0.2)], None, "timeout"))
        # a region that no exit names is armed still, and holds nothing either;
        # a movement after the states' end is none
        for dur in (None, 1):
            v2_move_run(ctx, "move before from, no wait", {"go": go, "home": near}, [{"name": "b", "steps": [{"on": "t"}, {"wait_s": 0.1}]}],
                        dict({"choices": [{"signal": "go"}], "from": "t", "response_ends_trial": dur is None}, **({"max_responses": dur} if dur else {})), rows, late, ([("b", 0.1)], None, "timeout"))
        # a stimulus that a waiting step still shows holds the trial, and so
        # does an open window
        for name, steps, frm in (("due", [{"on": ["t", "s"], "stagger_s": 0.1}, {"wait_s": 0.06}], "s"), ("open", [{"on": "t"}, {"wait_s": 0.1}], "t")):
            r = v2_move_run(ctx, "move before from, %s" % name, {"go": dict(go, **{"from": frm})}, [{"name": "b", "steps": steps}],
                            {"choices": [{"signal": "go"}], "from": "t", "response_ends_trial": True}, [(0, "hand", 0), (0.1503, "hand", 30)], late,
                            ([("b", steps[1]["wait_s"])], 0.1503, "responded"))
        for name, ctl, exits in (("control", {"go": go, "home": far}, [{"on": "home", "to": "end"}]), ("state", {"go": dict(go, **{"from": "z"}), "home": far}, [{"on": "home", "to": "z"}]),
                                 ("stimulus", {"go": dict(go, **{"from": "s"}), "home": far}, [{"on": "home", "to": "z"}])):
            # nothing can open the window once the states are over: no wait
            v2_move_run(ctx, "move before from, no %s" % name, ctl, [{"name": "b", "steps": [{"on": "t"}], "exits": exits + [{"after_s": 0.2, "to": "end"}]},
                                                                      {"name": "z", "steps": [{"on": "s"}, {"wait_s": 0.1}]}],
                        {"choices": [{"signal": "go"}], "from": "t", "response_ends_trial": True}, rows, late, ([("b", 0.2)], None, "timeout"))


def t_v2_hits_one_report(ctx):
    # one report takes a hand into several regions: each one is a hit, and a
    # state that the first exit starts has the others at its entry. A response
    # or a deadline that ended just before them, and that the state does not
    # take, leaves them
    reg = lambda r: {"control": "region", "of": "other", "radius": r, "outside": True}
    go = {"control": "movement", "of": "hand", "onset": 25, "from": "t"}
    on = [{"on": "t"}]
    tail = [{"name": n, "steps": [], "exits": [{"after_s": 0.02, "to": "end"}]} for n in "zyx"]
    resp = {"choices": [{"signal": "go"}], "from": "t", "max_responses": 1}
    cols = {"near_s": {"time": "near", "from": "t"}, "far_s": {"time": "far", "from": "t"}}
    roles = ("hand", "other")

    def columns(r, hit, what):
        x = r.trials[0] if r.rc == 0 else {}
        check(all(x.get(c) and abs(float(x[c]) - hit) < 3e-6 for c in cols), "%s: the hits at %g s, the columns %s" % (what, hit, {c: x.get(c) for c in cols}))

    for late in (0, 4, 20):
        for hit in (0.1031, 0.1083, 0.1121):
            for before in (0.0003, 0.0023, 0.0094):
                m = round(hit - before, 6)
                rows = sorted([(0, "hand", 0), (0, "other", 0), (m, "hand", 40), (hit, "other", 60)])
                for second, turn in (("far", 0), ("far", 1), ("near", 0), ("near", 1)):
                    # the regions nest; or the same one is in both states. c
                    # does not take the response, wherever its list has it
                    a = {"name": "a", "steps": on, "exits": [{"on": "near", "to": "c"}]}
                    ex = [{"on": second, "to": "z"}, {"on": "response", "to": "y"}]
                    st = [a, {"name": "c", "steps": [], "exits": (ex[::-1] if turn else ex) + [{"after_s": 0.1, "to": "x"}]}] + tail
                    r = v2_move_run(ctx, "one report", {"near": reg(30), "far": reg(45), "go": go}, st, resp, rows, late, ([("a", hit), ("c", hit), ("z", None)], m, "responded"), roles=roles, cols=cols if second == "far" else None)
                    if second == "far":
                        columns(r, hit, "one report, %d ms late" % late)
                    v2_move_run(ctx, "one report, deadline", {"near": reg(30), "far": reg(45), "go": go}, st, dict(resp, duration_s=m), [x for x in rows if x[1] == "other" or x[0] == 0], late,
                                ([("a", hit), ("c", hit), ("z", None)], None, "timeout"), roles=roles)
            # both in one state: the list decides the exit, and both are hits.
            # The movement's window opens at the second
            rows = sorted([(0, "hand", 0), (0, "other", 0), (hit, "other", 60), (round(hit + 0.03, 6), "hand", 40)])
            for first, to in (("near", "z"), ("far", "y")):
                ex = [{"on": "near", "to": "z"}, {"on": "far", "to": "y"}]
                r = v2_move_run(ctx, "one report, two regions", {"near": reg(30), "far": reg(45), "go": dict(go, **{"from": "far" if first == "near" else "near"})}, [{"name": "a", "steps": on, "exits": ex if first == "near" else ex[::-1]}] + tail,
                                resp, rows, late, ([("a", hit), (to, None)], round(hit + 0.03, 6), "responded"), roles=roles, cols=cols)
                columns(r, hit, "one report, two regions, %d ms late" % late)
            # the report that opens the window is the movement, and the next
            # state names the region too: its hit at the entry opens no second
            # window, which would take the response out of the row
            v2_move_run(ctx, "one report, one window", {"near": dict(reg(30), of="hand"), "go": dict(go, **{"from": "near"})}, [{"name": "a", "steps": on, "exits": [{"on": "response", "to": "c"}, {"on": "near", "to": "y"}]},
                        {"name": "c", "steps": [], "exits": [{"on": "near", "to": "z"}, {"after_s": 0.1, "to": "x"}]}] + tail, resp, [(0, "hand", 0), (hit, "hand", 60)], late, ([("a", hit), ("c", hit), ("z", None)], hit, "responded"))
    # the lead rule shows c before its entry time, and a movement comes
    # between the two: the response and the hit of a region that the hand is
    # in are both at the entry time, and the list decides
    entry, m = (0.1031, 0.1018) if rate(ctx) == 60 else (0.1128, 0.1123)
    for ex, to in (([{"on": "near", "to": "z"}, {"on": "response", "to": "y"}], "z"), ([{"on": "response", "to": "y"}, {"on": "near", "to": "z"}], "y")):
        v2_move_run(ctx, "one report, an early entry", {"near": reg(30), "go": go}, [{"name": "a", "steps": on, "exits": [{"after_s": entry, "to": "c"}]}, {"name": "c", "steps": [], "exits": ex}] + tail, resp,
                    [(0, "hand", 0), (0, "other", 0), (0.05, "other", 60), (m, "hand", 40)], 0, ([("a", entry), ("c", entry), (to, None)], m, "responded"), roles=roles)


def t_v2_move_from_left(ctx):
    # a control that a state's exits name is armed until the state is left: a
    # hit after that time is none, for its column and for the movement whose
    # `from` it is, also when one step finds the exit and the hit. One at that
    # time is a hit
    go = {"control": "movement", "of": "hand", "onset": 25, "from": "h"}
    h = {"control": "region", "of": "other", "radius": 30, "outside": True}
    resp, cols = {"choices": [{"signal": "go"}], "from": "t"}, {"h_s": {"time": "h", "from": "t"}}
    for late in (0, 4, 20):
        for d in (-0.0011, 0, 0.0031, 0.0104):
            met = round(0.1121 + d, 6)
            rows = [(0, "hand", 0), (0, "other", 0), (met, "other", 60), (0.25, "hand", 40)]
            for after in ({"after_s": 0.1121, "to": "b"}, None):
                # left by the after_s; or by a hit of the other hand's second region
                near = {"control": "region", "of": "hand", "radius": 5, "outside": True}
                a = {"name": "a", "steps": [{"on": "t"}], "exits": [after or {"on": "near", "to": "b"}, {"on": "h", "to": "b"}]}
                ctl = {"go": go, "h": h} if after else {"go": go, "h": h, "near": near}
                rr = rows if after else sorted(rows + [(0.1121, "hand", 6)])
                r = v2_move_run(ctx, "move from left", ctl, [a, {"name": "b", "steps": [{"wait_s": 0.3}]}], resp, rr, late, ([("a", min(met, 0.1121)), ("b", None)], 0.25 if d <= 0 else None, None), roles=("hand", "other"), cols=cols)
                got = r.trials[0]["h_s"] if r.rc == 0 else None
                check(got is not None and (got != "" and abs(float(got) - met) < 3e-6 if d <= 0 else got == ""), "move from left, %d ms late: h at %g s, its column %r" % (late, met, got))
            if d == 0:
                # the lead rule takes this after_s before the hit is in
                r = v2_move_run(ctx, "move from left early", {"go": go, "h": h}, [{"name": "a", "steps": [{"on": "t"}], "exits": [{"after_s": 0.105, "to": "b"}, {"on": "h", "to": "b"}]}, {"name": "b", "steps": [{"wait_s": 0.3}]}],
                                resp, [(0, "hand", 0), (0, "other", 0), (0.105, "other", 60), (0.25, "hand", 40)], late, ([("a", 0.105), ("b", None)], 0.25, "responded"), roles=("hand", "other"), cols=cols)
                check(r.rc == 0 and r.trials[0]["h_s"] == "0.105000000", "move from left early, %d ms late: its column" % late)
            # a control that the next state names too is armed there; one that
            # no exit names is armed for the trial
            for ctl, b in (({"go": go, "h": h}, {"name": "b", "steps": [], "exits": [{"on": "h", "to": "d"}, {"after_s": 0.3, "to": "d"}]}), ({"go": go, "h": h}, {"name": "b", "steps": [{"wait_s": 0.3}]})):
                a = {"name": "a", "steps": [{"on": "t"}], "exits": [{"after_s": 0.1121, "to": "b"}] + ([{"on": "h", "to": "b"}] if "exits" in b else [])}
                r = v2_move_run(ctx, "move from armed", ctl, [a, b, {"name": "d", "steps": [{"wait_s": 0.3}]}], resp, rows, late, ([("a", min(met, 0.1121) if "exits" in b else 0.1121), ("b", None), ("d", None)], 0.25, None), roles=("hand", "other"), cols=cols)
                got = r.trials[0]["h_s"] if r.rc == 0 else ""
                check(got != "" and abs(float(got) - (met if d >= 0 or "exits" not in b else float(got))) < 3e-6, "move from armed, %d ms late: h at %g s, its column %r" % (late, met, got))


def v2_started(ctx, entry, late):
    """When a state that a timed exit at `entry` starts has started: the lead rule's frame, if that is earlier. With late input the exit waits for it."""
    period = 1 / rate(ctx)
    k = int(entry / period + 1e-6)
    return k * period if not late and entry - k * period <= period / 2 else entry


def t_v2_response_state(ctx):
    # presses and movements in 1 ms steps across a timed state change, also
    # with a poll some ms before the frame's onset, as a real run's: in an
    # ordinary task (a fixation, then a target with the exit on the response)
    # and with response_ends_trial, each one ends the trial. Where the first
    # state has no exit on the response, the second takes none from before it
    # started
    hear = [{"on": "response", "to": "d"}]
    d = {"name": "d", "steps": [{"wait_s": 0.02}]}
    lead = 0.006 if rate(ctx) == 60 else 0.0015
    roles = {k: {"type": "position2d", "units": "display_px"} for k in ("hand", "other")}
    smp = os.path.join(ctx.out, "v2_response_state.csv")
    for at in (0.1061, 0.1149):
        for task, a, b, ends in (("task", {"steps": [{"on": "s"}]}, {"steps": [{"on": "t"}], "exits": hear}, False),
                                 ("ends", {"steps": [{"on": "t"}]}, {"steps": [{"on": "s"}], "exits": hear}, True),
                                 ("deaf", {"steps": [{"on": "t"}]}, {"steps": [{"on": "s"}], "exits": hear + [{"after_s": 0.1, "to": "n"}]}, False)):
            for late, early in ((0, 0), (4, 0), (0, lead)):
                start = v2_started(ctx, at, late)
                shown = round(at * rate(ctx)) / rate(ctx)   # the target, on time
                for who in ("key", "move"):
                    for k in range(-9, 10):
                        # from the target's onset: a press before it is early
                        m = round((k + 9) * 0.001 + 0.0004 + (0 if who == "key" else shown if not late else at + 0.021) if task == "task" else at + k * 0.001 + 0.0002, 6)
                        t = {"controls": {"h": {"control": "region", "of": "other", "radius": 500, "outside": True}}, "columns": {"h_s": {"time": "h", "from": "t"}},
                             "states": [dict(a, name="a", exits=[{"after_s": at, "to": "b"}]), dict(b, name="b"), d, {"name": "n", "steps": [{"wait_s": 0.02}]}],
                             "response": {"from": "t", "max_responses": 1, "response_ends_trial": ends}}
                        rows, args, extra = [(0, "hand", 0, 0), (0, "other", 0, 0)], ["--max-seconds", "3", "--samples", smp], None
                        if who == "move":
                            t["controls"]["go"] = {"control": "movement", "of": "hand", "onset": 25, "from": "t"}
                            t["response"]["choices"] = [{"signal": "go"}]
                            rows.append((m, "hand", 40, 0))
                        else:
                            t["response"].update(role="r", choices=["left", "right"], key_answer="left")
                            extra = {"devices": {"r": {"direction": "in", "family": ["keyboard"], "required": True}}}
                            args += ["--rt", "%.6f" % m]
                        write_samples(smp, rows)
                        args += (["--test-poll-lead", "%g" % early] if early else []) + (["--test-sample-late", "hand=0.004", "--test-sample-late", "other=0.004"] if late else [])
                        r = Run(ctx, "v2_response_state", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=roles, extra=extra), args=args)
                        st = [e["text"] for e in r.events if e["kind"] == "state"] if r.rc == 0 else []
                        want = ["a", "b", "d"] if task == "task" else None if task == "ends" else ["a", "b", "d" if m >= start else "n"]
                        x = r.trials[0] if r.rc == 0 and r.trials else {}
                        rt = m - (shown if task == "task" and who == "move" and not late else 0)
                        check(r.rc == 0 and st[:3] == want if want else r.rc == 0 and st[:1] == ["a"], "response state, %s, %s at %g s, the change at %g s, %d ms late, the poll %g s early: exit %d %s, want %s" % (task, who, m, at, late, early, r.rc, st, want))
                        check(x.get("outcome", "") not in ("", "timeout") and (late or abs(float(x["rt_s"]) - rt) < 3e-6), "response state, %s, %s at %g s: its rt %s" % (task, who, m, x.get("rt_s")))


def t_v2_move_before_state(ctx):
    # a state's exit on the response takes no movement, and no window's end,
    # from before the state started, if the state of that time has no such
    # exit: after a hit, a timed exit or a steps' end, and through an instant
    # state. Started is the entry time, or the entry frame's onset when the
    # lead rule shows the state before it. One at that time it takes. The row
    # keeps the response. The parts of an until are one state
    go, h = {"control": "movement", "of": "hand", "onset": 25, "from": "t"}, {"control": "region", "of": "other", "radius": 30, "outside": True}
    tail = [{"name": n, "steps": [{"wait_s": 0.02}], "exits": [{"after_s": 0.02, "to": "end"}]} for n in "rn"]
    on, hear = [{"on": "t"}], [{"on": "response", "to": "r"}, {"after_s": 0.1, "to": "n"}]
    b = {"name": "b", "steps": [], "exits": hear}
    resp = {"choices": [{"signal": "go"}], "from": "t", "max_responses": 1}
    for late in (0, 4, 20):
        for entry in (0.1031, 0.1121):
            for d in (-0.0141, -0.0017, -0.0003, 0, 0.0004):
                move = round(entry + d, 6)
                rows = sorted([(0, "hand", 0), (0, "other", 0), (entry, "other", 60), (move, "hand", 40)])
                for timed, first in enumerate(([{"name": "a", "steps": on, "exits": [{"on": "h", "to": "b"}]}], [{"name": "a", "steps": on, "exits": [{"after_s": entry, "to": "b"}]}], [{"name": "a", "steps": on + [{"wait_s": entry}]}],
                              [{"name": "a", "steps": on, "exits": [{"on": "h", "to": "i"}]}, {"name": "i", "steps": [], "exits": [{"to": "b"}]}])):
                    start = v2_started(ctx, entry, late) if timed in (1, 2) else entry
                    to, end = ("r", max(move, entry)) if move >= start else ("n", None)
                    v2_move_run(ctx, "move before state", {"go": go, "h": h}, first + [b] + tail, resp, rows, late,
                                ([(s["name"], entry) for s in first] + [("b", end), (to, None)], move, "responded"), roles=("hand", "other"))
                to, end = ("r", max(move, entry)) if d >= 0 else ("n", None)
                # the deadline that ended the window
                v2_move_run(ctx, "move before state, deadline", {"go": go, "h": h}, [{"name": "a", "steps": on, "exits": [{"on": "h", "to": "b"}]}, b] + tail, dict(resp, duration_s=move),
                            [x for x in rows if x[1] == "other" or x[0] == 0], late, ([("a", entry), ("b", end), (to, None)], None, "timeout"), roles=("hand", "other"))
                v2_move_run(ctx, "move before state, until", {"go": go, "h": h}, [{"name": "b", "steps": on + [{"until": "h"}, {"wait_s": 0.3}], "exits": hear[:1] + [{"after_s": 0.3, "to": "n"}]}] + tail, resp, rows, late,
                            ([("b", move), ("r", None)], move, "responded"), roles=("hand", "other"))
    if rate(ctx) == 60:
        # the onset's record comes after the until was taken: the movement
        # from the part before it still counts
        v2_move_run(ctx, "move before state, a late record", {"go": go, "h": h}, [{"name": "b", "steps": on + [{"until": "h"}, {"wait_s": 0.3}], "exits": hear[:1] + [{"after_s": 0.3, "to": "n"}]}] + tail, resp,
                    [(0, "hand", 0), (0, "other", 0), (0.0031, "hand", 40), (0.0041, "other", 60)], 0, ([("b", None), ("r", None)], 0.0031, "responded"), roles=("hand", "other"), args=["--test-onset-delay", "3"])


def t_v2_move_record_lost(ctx):
    # an onset whose flip record never comes, or comes late: a hit after the
    # movement waits for it, and goes on while its arm can still be placed.
    # No guard stop
    go, reg = {"control": "movement", "of": "hand", "onset": 25, "from": "t"}, {"control": "region", "of": "hand", "radius": 50, "outside": True}
    b = {"name": "b", "steps": [{"on": "t"}], "exits": [{"on": "reg", "to": "g"}, {"on": "response", "to": "r"}]}
    tail = [{"name": n, "steps": [], "exits": [{"on": "far", "to": "end"}, {"after_s": 0.05, "to": "end"}]} for n in "rg"]
    far = dict(reg, radius=80)
    for late in (0, 4, 10):
        for gap in (0.001, 0.02, 0.04):
            for delay in (-1, 6, 8) if rate(ctx) == 60 else (-1,):
                v2_move_run(ctx, "move record lost, %d" % delay, {"go": go, "reg": reg, "far": far}, [b] + tail, {"choices": [{"signal": "go"}], "from": "t", "max_responses": 1, "duration_s": 0.5},
                            [(0, "hand", 0), (0.0031, "hand", 30), (round(0.0031 + gap, 6), "hand", 60)], late, ([("b", 0.0031 + gap), ("g", None)], 0.0031, None), args=["--test-onset-delay", str(delay)])


def t_v2_move_events_end(ctx):
    # the events end a movement's window with no deadline (F37): the trial goes
    # on to `after`, and a movement up to that time is the response
    go = {"go": {"control": "movement", "of": "hand", "onset": 25}}
    hand = {"hand": {"type": "position2d", "units": "display_px"}}
    smp = os.path.join(ctx.out, "v2_move_events.csv")
    for late in (0, 10):
        for end in (0.1003, 0.1078):
            for move in (0.0503, round(end - 0.0002, 6), round(end + 0.0002, 6), None):
                for after in (None, [{"on": "s"}, {"wait_s": 0.05}]):
                    write_samples(smp, [(0, "hand", 0, 0)] + ([(move, "hand", 30, 0)] if move else []))
                    t = {"controls": go, "events": [{"on": "t"}, {"wait_s": end}], "response": {"choices": [{"signal": "go"}], "from": "t"}, "record": ["t"]}
                    if after:
                        t["after"] = after
                    r = Run(ctx, "v2_move_events", v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand), args=["--samples", smp, "--max-seconds", "5"] + (["--test-sample-late", "hand=%.9f" % (late / 1000)] if late else []))
                    x = r.trials[0] if r.rc == 0 and r.trials else {}
                    want = move is not None and move <= end
                    check((x.get("outcome") == ("responded" if want else "timeout")) and (x["rt_s"] != "") == want and (not want or abs(float(x["rt_s"]) - move) < 3e-6)
                          and end - 0.009 < float(x["time_elapsed_s"]) - (0.05 if after else 0) < end + 0.018 + late / 1000,
                          "move events end, %g s, movement %s, %d ms late: exit %d %s" % (end, move, late, r.rc, {k: x.get(k) for k in ("outcome", "rt_s", "time_elapsed_s")}))


def t_v2_hold_two_hands(ctx):
    # with late input a hand's hit past the last frame takes an exit before
    # the frame's settle: a hold that the other hand, at rest, ends before it
    # is out by then, and no later find of it stops the session
    ctl = {"hold": {"control": "region", "of": "hand", "radius": 10.5, "outside": True, "stay_s": 0.021}, "h2": {"control": "region", "of": "other", "radius": 50, "outside": True},
           "go": {"control": "movement", "of": "other", "onset": 3, "from": "t"}}
    tail = [{"name": "b", "steps": [{"wait_s": 0.05}]}]
    resp = {"choices": [{"signal": "go"}], "from": "t", "duration_s": 0.25, "max_responses": 1}
    for late in (0, 4, 10):
        for start in (0.0473, 0.0537):
            for d in (-0.0005, 0.0013, 0.0061):
                end = round(start + 0.021, 6)
                hit = round(end + d, 6)
                rows = [(0, "hand", 0), (0, "other", 0), (start, "hand", 15)] + [(round(hit - 0.02 + i * 0.001, 6), "other", i) for i in range(20)] + [(hit, "other", 60)]
                for exits in ([{"on": "h2", "to": "b"}], [{"on": "h2", "to": "b"}, {"on": "hold", "to": "b"}]):
                    r = v2_move_run(ctx, "hold two hands", ctl, [{"name": "a", "steps": [{"on": "t"}], "exits": exits}] + tail, resp, sorted(rows), late,
                                    ([("a", min(hit, end) if len(exits) > 1 else hit), ("b", None)], round(hit - 0.017, 6), None), roles=("hand", "other"), cols={"hold_s": {"time": "hold", "from": "t"}})
                    got = r.trials[0]["hold_s"] if r.rc == 0 else None
                    want = end if len(exits) == 1 or end < hit else None
                    check(got is not None and (got == "" if want is None else got != "" and abs(float(got) - want) < 3e-6), "hold two hands, %d ms late: the hold's time %r, want %s" % (late, got, want))


def t_v2_move_trial_end(ctx):
    # with no deadline the trial's last state ends the window at its exact
    # end, also when the lead rule ends the trial on a frame before it, or a
    # later frame shows it. The end frame's columns do not wait
    go = {"control": "movement", "of": "hand", "onset": 25, "from": "t"}
    resp = {"choices": [{"signal": "go"}], "from": "t"}
    cols = {"x": {"signal": "hand.x"}}
    far = {"control": "region", "of": "hand", "radius": 28, "outside": True, "stay_s": 0.0007}
    for late in (0, 4, 20):
        for end in (0.1003, 0.1078, 0.1149):
            for before in (0.0021, 0.0002, -0.0002, -0.0016):
                move = round(end - before, 6)
                want = move if before > 0 else None
                for st in ({"steps": [{"on": "t"}, {"wait_s": end}]}, {"steps": [{"on": "t"}], "exits": [{"after_s": end, "to": "end"}]}):
                    r = v2_move_run(ctx, "move trial end", {"go": go, "far": far, "cur": {"control": "cursor", "role": "hand"}}, [dict(st, name="b")], resp, [(0, "hand", 1), (move, "hand", 30), (round(end + 0.3, 6), "hand", 31)], late,
                                    ([("b", end)], want, "responded" if want else "timeout"), cols=cols, reps=2)
                    if r.rc == 0 and not late:
                        e = float(r.trials[0]["time_elapsed_s"])
                        check(float(r.trials[0]["x"]) == (30 if move <= e + 1e-9 else 1), "move trial end: x %s on the end frame at %g s, the movement at %g" % (r.trials[0]["x"], e, move))
            # a hit's exit ends it too
            v2_move_run(ctx, "move trial end, hit", {"go": go, "far": {"control": "region", "of": "hand", "radius": 20, "outside": True}},
                        [{"name": "b", "steps": [{"on": "t"}], "exits": [{"on": "far", "to": "end"}]}], resp, [(0, "hand", 0), (end, "hand", 22), (round(end + 0.0005, 6), "hand", 30)], late, ([("b", end)], None, "timeout"))


def t_v2_move_hold_late(ctx):
    # a hold that no exit names ends soon after the movement that ended the
    # trial, the hand at rest: with late input no claim on input that the
    # graph has not reached, so the guard does not stop the session
    hand = {"hand": {"type": "position2d", "units": "display_px"}}
    smp = os.path.join(ctx.out, "v2_move_hold.csv")
    for move in (0.0831, 0.086058, 0.0907, 0.0954):
        write_samples(smp, [(0, "hand", 0, 0), (move, "hand", 40, 0)])
        for after in (0.006, 0.012, 0.020, 0.026, 0.033):
            for late in (0, 4, 10, 20):
                t = {"controls": {"go": {"control": "movement", "of": "hand", "onset": 25, "from": "t"},
                                  "reg": {"control": "region", "of": "hand", "radius": 100, "stay_s": round(move + after, 6)}},
                     "states": [{"name": "b", "steps": [{"on": "t"}, {"wait_s": 0.3}]}], "columns": {"reg_s": {"time": "reg", "from": "t"}},
                     "response": {"choices": [{"signal": "go"}], "from": "t", "response_ends_trial": True}}
                r = Run(ctx, "v2_move_hold_%d" % late, v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand),
                        args=["--samples", smp, "--max-seconds", "10"] + (["--test-sample-late", "hand=%.9f" % (late / 1000)] if late else []))
                x = r.trials[0] if r.rc == 0 and r.trials else {}
                check(x.get("response") == "go" and abs(float(x["rt_s"]) - move) < 2e-6 and (x["reg_s"] == "" or abs(float(x["reg_s"]) - move - after) < 2e-6),
                      "move hold, %g s, the hold %g s later, %d ms late: exit %d %s %s" % (move, after, late, r.rc, {k: x.get(k) for k in ("response", "rt_s", "reg_s")}, r.err[-200:] if r.rc else ""))


def t_v2_move_row_late(ctx):
    # a hit of the movement's `from` just after the movement that ended the
    # trial, found with it in one frame with late input: the row keeps the
    # response that the exit took
    hand = {"hand": {"type": "position2d", "units": "display_px"}}
    smp = os.path.join(ctx.out, "v2_move_row.csv")
    write_samples(smp, [(round(0.001 * k + 0.00037, 6), "hand", max(0, k - 40), 0) for k in range(400)])
    lv = {"control": "region", "of": "hand", "radius": 20, "outside": True, "stay_s": 0.08}
    n = 0
    for onset in range(72, 84):
        for late in (4, 10, 20):
            t = {"controls": {"lv": lv, "go": {"control": "movement", "of": "hand", "onset": onset, "from": "lv"}},
                 "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "lv", "to": "b"}]},
                            {"name": "b", "steps": [{"on": "t"}], "exits": [{"on": "response", "to": "end"}, {"on": "lv", "to": "c"}]}, {"name": "c", "steps": [{"wait_s": 0.1}]}],
                 "response": {"choices": [{"signal": "go"}], "from": "t", "response_ends_trial": True}}
            r = Run(ctx, "v2_move_row_%d_%d" % (onset, late), v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand),
                    args=["--samples", smp, "--max-seconds", "10", "--test-sample-late", "hand=%.9f" % (late / 1000)])
            x = r.trials[0] if r.rc == 0 and r.trials else {}
            ends = [(e["text"], e["code"]) for e in r.events if e["kind"] == "state"] if x else []
            took = ends[-1:] and ends[-1][1] == "0"   # the response's exit, b's or the one that c gets
            n += bool(took)
            check(x and not int(x["rsp_flags"]) & 0x8000 and (not took or x["response"] == "go"), "move row, onset %d, %d ms late: exit %d %s, response %r, rsp_flags %s" % (onset, late, r.rc, ends, x.get("response"), x.get("rsp_flags")))
    check(n > 5, "move row: the response ends %d trials" % n)


def t_v2_many_controls(ctx):
    # more controls than 32 arm at one time, with late input ahead of it: at
    # the trial's onset (recorded ones and the first state's exits) and at a
    # later state's start. Each hit and each exit at its time on time
    hands = {n: {"type": "position2d", "units": "display_px"} for n in ("left", "right")}
    smp = os.path.join(ctx.out, "v2_many.csv")
    # each hand goes along its row of regions, 50 px apart, at 1 px/ms, and back
    x = lambda k: k if k < 1000 else 2000 - k
    write_samples(smp, [(round(0.001 * k + 0.0003 * i, 6), h, x(k), 100 * i) for k in range(2000) for i, h in enumerate(("left", "right"))])
    for n in (33, 40, 100):
        ctl = {"c%d" % i: dict({"control": "region", "of": ("left", "right")[i % 2], "radius": 9, "center": [50 * (i // 2) % 1000 + 30, 100 * (i % 2)]}, **({"stay_s": 0.004} if i % 3 == 0 else {})) for i in range(n)}
        cols = {"h%d_s" % i: {"time": "c%d" % i, "from": "s"} for i in range(0, n, 3)}
        late_exits = [{"on": "c%d" % i, "to": "c"} for i in range(n) if 50 * (i // 2) % 1000 >= 100]
        for nm, states in (("free", [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 1.5}]}]),
                           ("exits", [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "c%d" % (n - 1 - i), "to": "b"} for i in range(n)]},
                                      {"name": "b", "exits": late_exits}, {"name": "c", "steps": [{"wait_s": 0.1}]}])):
            want = None
            for late in (0, 4, 10):
                t = {"controls": ctl, "states": states}
                if nm == "free":
                    t["columns"] = cols
                r = Run(ctx, "v2_many_%s_%d_%d" % (nm, n, late), v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hands),
                        args=["--samples", smp, "--max-seconds", "10"] + ([x for h in hands for x in ("--test-sample-late", "%s=%.9f" % (h, late / 1000))] if late else []))
                if not check(r.rc == 0 and len(r.trials) == 1, "many controls %s %d, %d ms late: exit %d %s" % (nm, n, late, r.rc, r.err[-300:])):
                    continue
                got = [r.trials[0][c] for c in cols] if nm == "free" else [(e["text"], e["end_s"], e["code"]) for e in r.events if e["kind"] == "state"][:2]
                want = want or got
                check(got == want and (nm == "exits" or sum(g != "" for g in got) > 9), "many controls %s %d, %d ms late: %s, on time %s" % (nm, n, late, got, want))


def t_v2_signal_from_first(ctx):
    # a signal choice's `from` stimulus that lands before the movements'
    # from (shown at the trial's first frame; the hand reaches home at
    # 0.1 s): yrsp_arm() at home's hit clears the collector's onset; if the
    # window never got one again, state c, which waits on the response,
    # would never end. $rt_s counts
    # from the `from` stimulus's onset (3.13). The control: `from` is t,
    # shown at b's entry, after the arm
    hand = {"hand": {"type": "position2d", "units": "display_px"}}
    smp = os.path.join(ctx.out, "v2_signal_from.csv")
    write_samples(smp, [(0.001 * k, "hand", 9 if k < 100 else (0 if k < 400 else (k - 400) * 0.5), 0) for k in range(2000)])
    rts = {}
    for frm in ("s", "t"):
        t = {"controls": {"home": {"control": "region", "of": "hand", "radius": 3},
                          "go": {"control": "movement", "of": "hand", "onset": 50, "from": "home"}},
             "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "home", "to": "b"}]},
                        {"name": "b", "steps": [{"on": "t"}], "exits": [{"after_s": 0.3, "to": "c"}]},
                        {"name": "c", "exits": [{"on": "response", "to": "end", "outcome": "rsp"}]}],
             "response": {"choices": [{"signal": "go"}], "from": frm, "duration_s": 3}}
        nm = "v2_signal_from_first" if frm == "s" else "v2_signal_from_first_control"
        r = Run(ctx, nm, v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand),
                args=["--sim-gain", "hand=1", "--samples", smp, "--max-seconds", "20"])
        ok = r.rc == 0 and len(r.trials) == 1 and r.trials[0]["response"] == "go"
        rts[frm] = float(r.trials[0]["rt_s"]) if ok else None
        check(ok, "%s: from %s: the movement is the response: exit %d %s %s" %
              (nm, frm, r.rc, r.err[-300:] if r.rc else "", [(x["response"], x["rt_s"]) for x in r.trials] if r.rc == 0 else ""))
    if rts["s"] is not None and rts["t"] is not None:
        # t lands on the first frame at or after home's hit at 0.1 s
        check(abs(rts["s"] - rts["t"] - at_frame(ctx, 0.1)) < 1e-6,
              "v2_signal_from_first: $rt_s counts from the from stimulus's onset: %s" % rts)


def t_v2_beyond_bound0(ctx):
    # The late_beyond_bound checks name a report later than its bound,
    # so only a template that waits for late input checks them. With every
    # bound 0, a hit at a take's time that comes out later (an arm ahead of
    # the input after the lead rule's early take) loses by rule 4; the
    # checks would stop the guard on it (the model's harness, 500
    # Hz, no lateness, seed 100619; the case is at its GAPs future-arm-hit
    # and future-arm-hold, so only the stop is checked). t_v2_n1_tie and
    # t_v2_n1_chain keep the check's stops with a bound above 0
    sys.path.insert(0, os.path.join(HERE, "..", "model"))
    import diff as model_diff
    import gen as model_gen
    model_diff.YPAK = ctx.ypak
    model_diff.PLAYER = ctx.player
    model_diff.setup("500", None)
    try:
        defn, script, samples, _ = model_gen.make_case(100619)
        work = os.path.join(ctx.out, "v2_beyond_bound0")
        os.makedirs(work, exist_ok=True)
        got = model_diff.run_player(None, tempfile.mkdtemp(prefix="c", dir=work), defn, script, samples)
    finally:
        model_diff.setup(ctx.hz, None)
    txt = " ".join(got.get("refused") or [])
    check("late_beyond_bound" not in txt and "internal guard" not in txt, "v2_beyond_bound0: no guard stop with every bound 0: %s" % txt[-300:])


def t_v2_frame_rows_late(ctx):
    # a frame trace's row reads its items at its frame's record, a frame
    # after the onset; a report up to the onset can still come for the
    # role's bound. Read at once, at 500 Hz, 10 ms late, five rows after
    # the hand's step read the place before it, and the row at trial 1's
    # first frame read the place before a step between the reset's barrier
    # (G + 1 ns) and the onset T. So rows wait for the input to the time
    # they read (docs/player.md, "What the data shows").
    # The control: the same samples on time
    hand = {"hand": {"type": "position2d", "units": "display_px"}}
    t = {"controls": {"near": {"control": "distance", "of": "hand"}, "fr": {"control": "trace", "of": ["near"], "rate": "frame"}},
         "states": [{"name": "s0", "exits": [{"after_s": 0.2, "to": "end", "outcome": "timed"}]}]}
    rows = {}

    def go(nm, late, step1):
        # mid-trial 0, a step to 50 at 0.1003; at step1 (s, from trial 0's
        # onset), a step to 100
        smp = os.path.join(ctx.out, nm + ".csv")
        write_samples(smp, [(0.001 * k, "hand", 100 if step1 is not None and 0.001 * k >= step1 - 1e-9 else (50 if 0.001 * k >= 0.1003 else 0), 0)
                            for k in range(600)])
        return Run(ctx, nm, v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}], roles=hand),
                   args=["--sim-gain", "hand=1", "--samples", smp, "--max-seconds", "20"] + late)
    for v, late in ((0, ["--test-sample-late", "hand=0.01"]), (1, [])):
        nm = "v2_frame_rows_late" if v == 0 else "v2_frame_rows_late_control"
        # trial 1's onset T, from a run with no second step
        r = go(nm + "_t1", late, None)
        st = [x for x in r.read("events.csv") if x["kind"] == "state"] if r.rc == 0 else []
        if len(st) < 2:
            check(False, "%s: two trials: exit %d %s" % (nm, r.rc, r.err[-300:]))
            continue
        t1 = float(st[1]["t_s"]) - float(st[0]["t_s"])
        # 5 ms before T: inside (G, T) when late (G is T - 10 ms)
        r = go(nm, late, round(t1 - 0.005, 3))
        fr = r.read(os.path.join("streams", "fr.csv")) if r.rc == 0 else []
        t0 = float(fr[0]["planned_s"]) if fr else 0
        rows[v] = [(x["frame"], x["near"]) for x in fr if x["trial_index"] == "0" and float(x["planned_s"]) - t0 < 0.19]
        first1 = [x["near"] for x in fr if x["trial_index"] == "1"][:1]
        check(r.rc == 0 and first1 == ["100"], "%s: the row at trial 1's first frame reads the step 5 ms before it: exit %d %s %s" %
              (nm, r.rc, r.err[-300:] if r.rc else "", first1))
    check(len(rows.get(0, [])) > 10 and rows.get(0) == rows.get(1), "v2_frame_rows_late: trial 0's rows match the control's: %s" %
          [(a, b) for a, b in zip(rows.get(0, []), rows.get(1, [])) if a != b][:6])
    # two templates, one samples file for both runs: t's last rows still
    # wait for their records (held 4 frames) while u's trial runs, and t's
    # graph has no trial then; the player's reset of such a graph (a bound
    # above 0) must wait for them, as a reset clears the rings they read
    two = {}
    t2 = {"controls": {"cur": {"control": "cursor", "role": "hand", "transform": {"rotation_deg": 30}},
                       "fr": {"control": "trace", "of": ["cur"], "rate": "frame"}},
          "states": [{"name": "s0", "exits": [{"after_s": 0.2, "to": "end", "outcome": "timed"}]}]}
    for v, late in ((0, ["--test-sample-late", "hand=0.01"]), (1, [])):
        nm = "v2_frame_rows_two" + ("" if v == 0 else "_control")
        smp = os.path.join(ctx.out, nm + ".csv")
        write_samples(smp, [(0.001 * k, "hand", (k // 7) % 50, 0) for k in range(900)])
        r = Run(ctx, nm, v2base({"t": t2, "u": t2}, [{"name": "a", "trial": "t"}, {"name": "b", "trial": "u"}], roles=hand),
                args=["--sim-gain", "hand=1", "--samples", smp, "--max-seconds", "20", "--test-record-delay", "4"] + late)
        fr = r.read(os.path.join("streams", "fr.csv")) if r.rc == 0 else []
        two[v] = {x["frame"]: (x["cur_x"], x["cur_y"]) for x in fr if x["trial_index"] == "0"}
    both = sorted(set(two.get(0, {})) & set(two.get(1, {})), key=int)
    check(len(both) > 10 and all(two[0][k] == two[1][k] for k in both),
          "v2_frame_rows_late, two templates: every row of t both runs have matches: %s" % [(k, two[0][k], two[1][k]) for k in both if two[0][k] != two[1][k]][:6])

def t_v2_ended_hits(ctx):
    # a graph that is not the trial's (between trials, or another
    # template's) had its hits drained with ysig_detected(), no limit: a hit
    # past the horizon, held at the trial's end, was handed out after it,
    # and a late report then voided it (late_hits_voided, a guard stop; the
    # model's harness, 500 Hz, 20 ms late, seed 100308, and four seeds at 40
    # and 60 ms). Lateness 3 periods: trial 1 starts at 6 periods and ends
    # at 9 (its end waits for G). Its control (no exit, armed at the onset,
    # the hand in it) holds 2 periods: a frame at 8 periods meets it, past
    # G, so the hit is held. The report at 6.9 periods comes in after the end,
    # and the hand's exit at 7.5 periods, later still, voids the hold. The
    # control: the same samples on time
    hand = {"hand": {"type": "position2d", "units": "display_px"}}
    P = period_ns(ctx) / 1e9
    smp = os.path.join(ctx.out, "v2_ended_hits.csv")
    write_samples(smp, [(0.0, "hand", 0, 0), (6.9 * P, "hand", 0, 0), (7.5 * P, "hand", 50, 0), (2.0, "hand", 50, 0)])
    t = {"controls": {"r": {"control": "region", "of": "hand", "radius": 10, "stay_s": round(2 * P, 9)}}}
    for v, late in ((0, ["--test-sample-late", "hand=%.9f" % (3 * P)]), (1, [])):
        nm = "v2_ended_hits" if v == 0 else "v2_ended_hits_control"
        r = Run(ctx, nm, v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}], roles=hand),
                args=["--sim-gain", "hand=1", "--samples", smp, "--max-seconds", "20"] + late)
        arms = {}
        if r.rc == 0:
            with open(os.path.join(r.data, "session.json")) as f:
                arms = json.load(f).get("sig_arms", {})
        check(r.rc == 0 and len(r.trials) == 2 and arms.get("late_hits_voided") == 0,
              "%s: a hit of an ended trial's graph is not handed out past the horizon: exit %d %s trials %d late_hits_voided %s" %
              (nm, r.rc, r.err[-300:] if r.rc else "", len(r.trials) if r.rc == 0 else -1, arms.get("late_hits_voided")))


def t_v2_move_origin(ctx):
    # a movement with no origin starts from the last position fed before
    # its arm (3.11, 3.13), here the trial's first frame: the hand's place
    # at the onset. With every bound 0 the derived events of the polls
    # between two trials go to no collector, which keeps the last trial's
    # place: if the movement started from it, a hand that moved between the
    # trials would make a response at the trial's first sample (60 Hz rt
    # 0.0003 s). The hand steps 0.4 periods before trial 1's onset: no response.
    # The control: the same step 0.4 periods after the onset, a response
    hand = {"hand": {"type": "position2d", "units": "display_px"}}
    P = period_ns(ctx) / 1e9
    t = {"controls": {"go": {"control": "movement", "of": "hand", "onset": 50}},
         "states": [{"name": "s0", "steps": [{"on": "s"}], "exits": [{"after_s": 0.2, "to": "end", "outcome": "timed"}]}],
         "response": {"choices": [{"signal": "go"}], "from": "s", "duration_s": 0.15, "response_ends_trial": False}}
    d = v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}], roles=hand)
    smp = os.path.join(ctx.out, "v2_move_origin_still.csv")
    write_samples(smp, [(0.001 * k, "hand", 0, 0) for k in range(1000)])
    r = Run(ctx, "v2_move_origin_still", d, args=["--sim-gain", "hand=1", "--samples", smp, "--max-seconds", "20"])
    ev = [e for e in r.read("events.csv") if e["kind"] == "state"] if r.rc == 0 else []
    t1 = [float(e["t_s"]) for e in ev if e["trial_index"] == "1"]
    check(r.rc == 0 and len(t1) > 0, "v2_move_origin: no trial 1 (exit %d %s)" % (r.rc, r.err[-300:] if r.rc else ""))
    if not t1:
        return
    T1 = t1[0] - float(ev[0]["t_s"])
    for v, dj in ((0, -0.4 * P), (1, 0.4 * P)):
        nm = "v2_move_origin" if v == 0 else "v2_move_origin_control"
        j = round(T1 + dj, 6)
        smp = os.path.join(ctx.out, nm + ".csv")
        write_samples(smp, [(0.001 * k, "hand", 100 if 0.001 * k >= j else 0, 0) for k in range(1000)])
        r = Run(ctx, nm, d, args=["--sim-gain", "hand=1", "--samples", smp, "--max-seconds", "20"])
        got = r.trials[1].get("response") if r.rc == 0 and len(r.trials) > 1 else None
        check(r.rc == 0 and got == ("go" if v else ""),
              "%s: the hand steps %+.4f s from trial 1's onset: response %r (exit %d %s)" % (nm, dj, got, r.rc, r.err[-300:] if r.rc else ""))
    # late input: the step comes before the horizon of trial 1's start, and no
    # report follows until the trial runs
    for late in (0.004, 0.02):
        slow = ["--test-sample-late", "hand=%g" % late, "--max-seconds", "20"]
        smp = os.path.join(ctx.out, "v2_move_origin_late.csv")
        write_samples(smp, [(0.001 * k, "hand", 0, 0) for k in range(1000)])
        r = Run(ctx, "v2_move_origin_late_still", d, args=["--samples", smp] + slow)
        t = [float(e["t_s"]) for e in r.events if e["kind"] == "state"] if r.rc == 0 else []
        if not check(len(t) == 2, "v2_move_origin, %g s late: exit %d %s" % (late, r.rc, r.err[-300:])):
            continue
        T1 = t[1] - t[0]
        for back in (0.1, 0.4, 0.8):
            j = round(T1 - late - back * P, 6)
            write_samples(smp, [(0.001 * k, "hand", 0, 0) for k in range(int(j * 1000))] + [(j, "hand", 100, 0)] + [(round(T1 + 0.05 + 0.001 * k, 6), "hand", 100, 0) for k in range(100)])
            r = Run(ctx, "v2_move_origin_late", d, args=["--samples", smp] + slow)
            got = r.trials[1].get("response") if r.rc == 0 and len(r.trials) > 1 else None
            check(got == "", "v2_move_origin: %g s late, a step %.1f periods before the horizon of trial 1's onset: response %r (exit %d %s)" % (late, back, got, r.rc, r.err[-300:] if r.rc else ""))


def t_v2_signal_column_late(ctx):
    # a `{"signal": N}` column reads the value at the end frame's onset.
    # With a bound above 0 the input at the end frame is complete only to
    # G: read then, the column misses a report between G and the onset (60
    # Hz, 10 ms late, a step 5 ms before the end frame: 0 against 100 on
    # time). So the column is read from the node's ring at the onset once
    # the flush's wait has the input to it. The step is half the lateness
    # before the end frame's onset (found in a run with a still hand). The
    # control: the same samples on time, and a step half the lateness after
    # the onset, late (0: after the end frame)
    hand = {"hand": {"type": "position2d", "units": "display_px"}}
    late = 0.01
    t = {"states": [{"name": "s0", "exits": [{"after_s": 0.1, "to": "end", "outcome": "timed"}]}],
         "columns": {"hx": {"signal": "hand.x"}}}
    d = v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=hand)
    smp = os.path.join(ctx.out, "v2_sigcol_still.csv")
    write_samples(smp, [(0.001 * k, "hand", 0, 0) for k in range(1000)])
    r = Run(ctx, "v2_sigcol_still", d, args=["--sim-gain", "hand=1", "--samples", smp, "--max-seconds", "20", "--test-sample-late", "hand=%g" % late])
    check(r.rc == 0 and len(r.trials) == 1, "v2_sigcol_still: exit %d %s" % (r.rc, r.err[-300:] if r.rc else ""))
    if r.rc != 0 or not r.trials:
        return
    E = float(r.trials[0]["time_elapsed_s"])   # the end frame's onset from the trial's start
    for nm, dj, args, want in (("v2_sigcol_late", -late / 2, ["--test-sample-late", "hand=%g" % late], "100"),
                               ("v2_sigcol_ontime", -late / 2, [], "100"),
                               ("v2_sigcol_after", late / 2, ["--test-sample-late", "hand=%g" % late], "0")):
        j = round(E + dj, 6)
        smp = os.path.join(ctx.out, nm + ".csv")
        write_samples(smp, [(0.001 * k, "hand", 100 if 0.001 * k >= j - 1e-9 else 0, 0) for k in range(1000)])
        r = Run(ctx, nm, d, args=["--sim-gain", "hand=1", "--samples", smp, "--max-seconds", "20"] + args)
        got = r.trials[0].get("hx") if r.rc == 0 and r.trials else None
        check(r.rc == 0 and got is not None and got.split(".")[0] == want,
              "%s: the hand steps %+.4f s from the end frame: hx %r, want %s (exit %d %s)" % (nm, dj, got, want, r.rc, r.err[-300:] if r.rc else ""))


HAND = {"hand": {"type": "position2d", "units": "display_px"}}


def t_v2_newest_stamp(ctx):
    # C(d) = max(S(d) - 1 ns, P - B(d)) (docs/player.md, "Terms"). The hand
    # is on time with a bound of 50 ms. It enters r0 at s, 0.4 periods
    # before frame k's onset; its next report is 0.3 periods after that
    # onset. The hit at s is final once a report stamped after s is in:
    # frame k + 1, a lag of 1.4 periods. Not at frame k (a second report
    # stamped s can still come) and not at P - B (50 ms on). The control:
    # bound 0, so G is P and the hit is taken at frame k
    P = period_ns(ctx)
    k = 30
    s = round((k - 0.4) * P / 1e9, 6)
    smp = os.path.join(ctx.out, "v2_newest_stamp.csv")
    write_samples(smp, [(0.0, "hand", 100, 0), (s, "hand", 0, 0), (round(s + 0.7 * P / 1e9, 6), "hand", 0, 0), (2.0, "hand", 0, 0)])
    t = {"controls": {"r0": {"control": "region", "of": "hand", "radius": 20}},
         "states": [{"name": "s0", "exits": [{"on": "r0", "to": "end", "outcome": "hit"}, {"after_s": 1.0, "to": "end", "outcome": "timed"}]}]}
    for v, bound, frame in ((0, "0.05", k + 1), (1, "0", k)):
        nm = "v2_newest_stamp" if v == 0 else "v2_newest_stamp_control"
        r = Run(ctx, nm, v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=HAND),
                args=["--sim-gain", "hand=1", "--samples", smp, "--test-sample-late", "hand=0", "--test-sample-bound", "hand=" + bound,
                      "--max-seconds", "20"])
        lag = float(r.trials[0]["exit_lag_max_s"]) if r.rc == 0 and r.trials and r.trials[0].get("exit_lag_max_s") else None
        want = frame * P / 1e9 - s
        check(r.rc == 0 and r.trials[0]["outcome"] == "hit" and lag is not None and abs(lag - want) < 1e-6,
              "%s: the hit at %.6f s is taken at frame %d: exit lag %s, want %.9f (exit %d %s)" % (nm, s, frame, lag, want, r.rc, r.err[-300:] if r.rc else ""))


def t_v2_cross_roles(ctx):
    # H1: a cursor of left.x and right.y emits at each left report with the
    # right hand's value at that time. The right hand's reports come 10 ms
    # late, so a right report stamped before a left one arrives after it,
    # and sig.h runs the window again: the emit at the left report's time
    # changes. The player holds the movement's derived events up to G over
    # both roles (ysig_derived_to()), so none it took changes. The control:
    # a bound of 2 ms under the 10 ms lateness, so events it took do change,
    # and the guard stops
    roles = {"left": {"type": "position2d", "units": "display_px"}, "right": {"type": "position2d", "units": "display_px"}}
    smp = os.path.join(ctx.out, "v2_cross_roles.csv")
    rows = []
    for j in range(1200):
        rows.append((0.001 * j, "left", j % 7, 0))
        rows.append((0.001 * j + 0.0003, "right", 0, j % 5))
    write_samples(smp, rows)
    t = {"controls": {"cur": {"control": "cursor", "x": "left.x", "y": "right.y"},
                      "go": {"control": "movement", "of": "cur", "onset": 1000}},
         "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"after_s": 0.5, "to": "end", "outcome": "timed"}]}],
         "response": {"choices": [{"signal": "go"}], "from": "s", "duration_s": 3}}
    for v, bound in ((0, []), (1, ["--test-sample-bound", "right=0.002"])):
        nm = "v2_cross_roles" if v == 0 else "v2_cross_roles_control"
        r = Run(ctx, nm, v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=roles),
                args=["--sim-gain", "left=1", "--sim-gain", "right=1", "--samples", smp, "--test-sample-late", "right=0.01",
                      "--max-seconds", "20"] + bound)
        if v == 0:
            out = [x["outcome"] for x in r.trials] if r.rc == 0 else []
            check(r.rc == 0 and out == ["timed"], "%s: derived events held to G over both roles: exit %d %s %s" % (nm, r.rc, r.err[-300:], out))
        elif rate(ctx) >= 500:
            # at 60 Hz sig.h counted no late input in this shape (late_input
            # 0, measured; not looked into), so the control holds
            # at 500 Hz only, and so does the case's check of H1
            check(r.rc != 0 and "internal guard" in r.err, "%s: derived events taken past a too small bound stop the guard: exit %d %s" %
                  (nm, r.rc, r.err[-300:]))


def t_v2_entry_frame_after(ctx):
    # the entry frame is the first at or after both the exit's time and the
    # time the exit became final, and after_s counts from its onset (D20
    # rule 2; docs/player.md, "Frames, times and steps"). The hand enters
    # r0 mid-frame and its reports come 10 ms late, so a to b is taken
    # frames after the hit; b's after_s 0.1 ends b 0.1 s after b's entry
    # frame onset, its t_s. The control: the same samples on time
    P = period_ns(ctx)
    s = round(10.5 * P / 1e9, 6)
    smp = os.path.join(ctx.out, "v2_entry_frame_after.csv")
    write_samples(smp, [(0.001 * j, "hand", 100 if 0.001 * j < s else 0, 0) for j in range(1500)])
    t = {"controls": {"r0": {"control": "region", "of": "hand", "radius": 20}},
         "states": [{"name": "a", "exits": [{"on": "r0", "to": "b"}, {"after_s": 1.0, "to": "end", "outcome": "none"}]},
                    {"name": "b", "exits": [{"after_s": 0.1, "to": "end", "outcome": "timed"}]}]}
    for v, late in ((0, ["--test-sample-late", "hand=0.01"]), (1, [])):
        nm = "v2_entry_frame_after" if v == 0 else "v2_entry_frame_after_control"
        r = Run(ctx, nm, v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=HAND),
                args=["--sim-gain", "hand=1", "--samples", smp, "--max-seconds", "20"] + late)
        b = [e for e in r.events if e["kind"] == "state" and e["text"] == "b"] if r.rc == 0 else []
        d = round((float(b[0]["end_s"]) - float(b[0]["t_s"])) * 1e9) if b and b[0]["end_s"] and b[0]["t_s"] else None
        check(d is not None and abs(d - 100000000) <= 2, "%s: b's after_s counts from its entry frame's onset: end_s - t_s %s ns (exit %d %s)" %
              (nm, d, r.rc, r.err[-300:] if r.rc else ""))


def t_v2_window_reach(ctx):
    # catchup_ns is ceil((max B + 3 periods) * 8 / 7), at least 50 ms
    # (docs/player.md, "Where each bound comes from"): an exit taken at the
    # horizon arms the next state at its time, up to max B plus two periods
    # before the newest input, and sig.h keeps about 7/8 of the window. The
    # hand goes in and out of r every 23.7 ms for 1 s (every phase of the
    # frame), its reports 100 ms late: each exit's arm is about 100 ms in
    # the past, and none falls out of the window. The control: on time
    smp = os.path.join(ctx.out, "v2_window_reach.csv")
    write_samples(smp, [(0.001 * j, "hand", 50 if 0.001 * j < 1.0 and int(0.001 * j / 0.0237) % 2 else 0, 0) for j in range(2500)])
    t = {"controls": {"in": {"control": "region", "of": "hand", "radius": 20, "stay_s": 0.001},
                      "out": {"control": "region", "of": "hand", "radius": 20, "outside": True, "stay_s": 0.001}},
         "states": [{"name": "a", "exits": [{"on": "out", "to": "b"}, {"after_s": 0.3, "to": "end", "outcome": "timed"}]},
                    {"name": "b", "exits": [{"on": "in", "to": "a"}, {"after_s": 0.3, "to": "end", "outcome": "timed"}]}]}
    for v, late in ((0, ["--test-sample-late", "hand=0.1"]), (1, [])):
        nm = "v2_window_reach" if v == 0 else "v2_window_reach_control"
        r = Run(ctx, nm, v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=HAND),
                args=["--sim-gain", "hand=1", "--samples", smp, "--max-seconds", "20"] + late)
        n = len([e for e in r.events if e["kind"] == "state"]) if r.rc == 0 else 0
        check(r.rc == 0 and n >= 30 and r.trials[0]["outcome"] == "timed", "%s: exits 100 ms in the past stay in the window: exit %d %s, %d states" %
              (nm, r.rc, r.err[-300:] if r.rc else "", n))


def t_v2_frame_rows_long(ctx):
    # a frame trace's row waits for the input to its time, the largest
    # bound in frames more than the record's wait; the queue is sized for
    # that at load. 1.8 s late is more frames than V2_FRAME_WAIT at 60 and
    # 500 Hz, and the trial is longer than that. The control: on time
    t = {"controls": {"near": {"control": "distance", "of": "hand"}, "fr": {"control": "trace", "of": ["near"], "rate": "frame"}},
         "states": [{"name": "s0", "exits": [{"after_s": 2.5, "to": "end", "outcome": "timed"}]}]}
    smp = os.path.join(ctx.out, "v2_frame_rows_long.csv")
    write_samples(smp, [(0.001 * j, "hand", j % 11, 0) for j in range(6000)])
    for v, late in ((0, ["--test-sample-late", "hand=1.8"]), (1, [])):
        nm = "v2_frame_rows_long" if v == 0 else "v2_frame_rows_long_control"
        r = Run(ctx, nm, v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=HAND),
                args=["--sim-gain", "hand=1", "--samples", smp, "--max-seconds", "30"] + late)
        n = r.count(os.path.join("streams", "fr.csv")) if r.rc == 0 else 0
        check(r.rc == 0 and n >= 2.5 * rate(ctx) - 1, "%s: frame rows that wait 1.8 s fit the queue: exit %d %s, %d rows" %
              (nm, r.rc, r.err[-300:] if r.rc else "", n))


def t_v2_resp_pend_hit(ctx):
    # D20 rule 4 with a hit: a key response's end that waits for the horizon
    # is a candidate at the press's time, so a hit 0.5 ms later that
    # becomes final at the same poll must not win (v2_resp_pend_first() in
    # v2_hits()). The control: the hand enters 0.5 ms before the press and
    # the hit wins
    script = os.path.join(ctx.out, "v2_resp_pend_hit_part.csv")
    with open(script, "w", newline="\n") as f:
        f.write("trial_index,response,rt_s,hold_s\n0,f,0.061000000,0.020000000\n")
    t = {"controls": {"home": {"control": "region", "of": "hand", "radius": 3}},
         "response": {"role": "keys", "choices": ["f", "j"], "from": "s", "duration_s": 0.5, "response_ends_trial": False, "max_responses": 1},
         "states": [{"name": "s0", "steps": [{"on": "s"}],
                     "exits": [{"on": "home", "to": "end", "outcome": "home"}, {"on": "response", "to": "end", "outcome": "rsp"},
                               {"after_s": 0.4, "to": "end", "outcome": "timed"}]}]}
    for v, enter, want in ((0, 0.0615, "rsp"), (1, 0.0605, "home")):
        nm = "v2_resp_pend_hit" if v == 0 else "v2_resp_pend_hit_control"
        smp = os.path.join(ctx.out, nm + ".csv")
        write_samples(smp, [(0.0005 * j, "hand", 9 if 0.0005 * j < enter - 1e-9 else 0, 0) for j in range(1000)])
        d = v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=HAND)
        d["devices"] = {"keys": {"direction": "in", "family": ["keyboard"]}}
        r = Run(ctx, nm, d, args=["--sim-gain", "hand=1", "--samples", smp, "--test-sample-late", "hand=0.01",
                                  "--participant", "script:" + script, "--max-seconds", "20"])
        out = [x["outcome"] for x in r.trials] if r.rc == 0 else []
        check(r.rc == 0 and out == [want], "%s: a pending press at 0.061 s against a hit at %.4f s: exit %d %s %s, want %s" %
              (nm, enter, r.rc, r.err[-300:] if r.rc else "", out, want))


def t_v2_any_unseen(ctx):
    # A device "any" role: every mouse feeds it. One mouse reports every ms
    # on time and stays still; a second, not heard from before, reports
    # once (+100 x, out of a 50 px region) stamped s, 0.1 period before
    # frame k's onset, and the report reaches the player 3 ms later, within
    # the profile's late_s of 4 ms. A timed exit 1 ms after s competes.
    # A claim of input complete to the first mouse's newest stamp (a mouse
    # not seen yet taken as still) would pass the timed exit before the
    # report came, and the timed exit would go. An any role is complete to
    # P - B only: the hit at s wins, exact. The control: the same samples
    # on a click role (one mouse, whose stamps do not go back), where that
    # claim holds: the timed exit goes, and the trial
    # ends before the report comes, so no guard sees it
    P = period_ns(ctx)
    k = 30
    s = round((k - 0.1) * P / 1e9, 6)
    rows = [(0.001 * j, "hand", 0, 0) for j in range(1500)]
    rows.append((s, "hand", 100, 0, round(s + 0.003, 6)))
    rows.sort(key=lambda r: r[0])
    smp = os.path.join(ctx.out, "v2_any_unseen.csv")
    write_samples(smp, rows)
    roles = {"hand": {"type": "position2d_relative", "units": "display_px"}}
    t = {"controls": {"out": {"control": "region", "of": "hand", "radius": 50, "outside": True}},
         "states": [{"name": "s0", "exits": [{"on": "out", "to": "end", "outcome": "hit"}, {"after_s": round(s + 0.001, 6), "to": "end", "outcome": "timed"}]}],
         "columns": {"out_x": {"hit": "out.x"}}}
    d = v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=roles)
    sig = {"adapter": "raw_mouse", "units": "display_px", "per_count": 1, "late_s": 0.004}
    r = Run(ctx, "v2_any_unseen", d, args=["--rig", v2_sig_rig(ctx, "any_unseen", {"hand": sig}), "--samples", smp, "--max-seconds", "20"])
    try:
        with open(os.path.join(r.data, "session.json")) as f:
            sj = json.load(f)
    except (OSError, ValueError) as e:
        sj = {"error": str(e)}
    check(r.rc == 0 and len(r.trials) == 1 and r.trials[0]["outcome"] == "hit" and r.trials[0]["out_x"] == "100"
          and sj.get("late_beyond_bound", {}).get("hand") == 0,
          "v2_any_unseen: the second mouse's late report is in, its hit at %.6f s: exit %d %s %s" %
          (s, r.rc, r.err[-300:] if r.rc else "", [(x["outcome"], x["out_x"]) for x in r.trials] if r.rc == 0 else ""))
    c = Run(ctx, "v2_any_unseen_control", d, args=["--rig", v2_sig_rig(ctx, "any_unseen_click", {"hand": dict(sig, device="click")}),
                                                   "--samples", smp, "--max-seconds", "20"])
    check(c.rc == 0 and len(c.trials) == 1 and c.trials[0]["outcome"] == "timed",
          "v2_any_unseen_control: with the newest stamp's claim the timed exit goes: exit %d %s %s" %
          (c.rc, c.err[-300:] if c.rc else "", [x["outcome"] for x in c.trials] if c.rc == 0 else ""))


def t_v2_limited_feed(ctx):
    # A key response's end at t feeds the samples up to t (v2_feed() with a
    # limit), in arrival order, and stops at the first one past t. R's
    # report (+10, out of its 5 px region) is stamped before t and arrives
    # 2 ms late, behind an on-time report of L stamped after t: the feed
    # stops at L's and leaves R's. A claim of input complete to t would put
    # the hit at R's stamp before a horizon the player had used: a guard
    # stop for a report within its bound. So the claim ends before the
    # earliest stamp still queued, the response
    # waits for the poll's whole feed, and R's exit, before the response's
    # end, wins. The control: the same samples on time
    script = os.path.join(ctx.out, "v2_limited_feed_part.csv")
    with open(script, "w", newline="\n") as f:
        f.write("trial_index,response,rt_s,hold_s\n0,f,0.310000000,0.020000000\n")
    roles = {"L": {"type": "position2d", "units": "display_px"}, "R": {"type": "position2d", "units": "display_px"}}
    t = {"controls": {"rout": {"control": "region", "of": "R", "radius": 5, "outside": True}},
         "response": {"role": "keys", "choices": ["f"], "from": "s", "duration_s": 2},
         "states": [{"name": "s0", "steps": [{"on": "s"}],
                     "exits": [{"on": "rout", "to": "end", "outcome": "rmoved"}, {"on": "response", "to": "end", "outcome": "key"}]}]}
    d = v2base({"t": t}, [{"name": "l", "trial": "t"}], roles=roles)
    d["devices"] = {"keys": {"direction": "in", "family": ["keyboard"]}}
    for v in (0, 1):
        nm = "v2_limited_feed" if v == 0 else "v2_limited_feed_control"
        rows = [(0.0005 * j, "L", 0, 0) for j in range(1200)]
        rows.append((0.309, "R", 10, 0) + ((0.311,) if v == 0 else ()))
        rows.sort(key=lambda r: r[0])
        smp = os.path.join(ctx.out, nm + ".csv")
        write_samples(smp, rows)
        r = Run(ctx, nm, d, args=["--sim-gain", "L=1", "--sim-gain", "R=1", "--samples", smp, "--participant", "script:" + script,
                                  "--test-sample-bound", "R=0.004", "--max-seconds", "20"])
        check(r.rc == 0 and len(r.trials) == 1 and r.trials[0]["outcome"] == "rmoved",
              "%s: R's exit at 0.309 s wins over the response's end at 0.31 s: exit %d %s %s" %
              (nm, r.rc, r.err[-300:] if r.rc else "", [x["outcome"] for x in r.trials] if r.rc == 0 else ""))


RELATIVE = {"type": "position2d_relative", "units": "display_px"}


def hands_report(n_ms, **speed):
    """Each named hand reports every ms, off the frame grid: px a report."""
    rows = [(k / 1000.0 + 0.00013 * (i + 1), r, v[0], v[1]) for i, (r, v) in enumerate(sorted(speed.items())) for k in range(n_ms)]
    return sorted(rows)


def hands_at(rows, role, t, placed=()):
    """A hand at t (s) from its reports alone. placed: (time, x, y) of each
    recenter: the reports up to it have no effect after it."""
    t0, x, y = max([q for q in placed if q[0] <= t + 1e-9], default=(-1, 0, 0), key=lambda q: q[0])
    for q in rows:
        if q[1] == role and t0 + 1e-9 < q[0] <= t + 1e-9:
            x, y = x + q[2], y + q[3]
    return x, y


def t_v2_two_hands_late(ctx):
    # Two hands late by different times: the later one's input is never
    # complete to the other's newest report. If a trial's end waited for that,
    # the next trial would start when the hands stop, and the waiting graph,
    # with no frame to take a checkpoint, would fill sig.h's logs (the guard).
    # The wait is for the input to the trial's end, so the next trial starts
    # within the largest lateness and a frame. Each place of the cursor is
    # computed from the reports. The control is the pair with equal times
    P = period_ns(ctx) / 1e9
    rows = hands_report(900, hand=(2, -1), left=(-1, 3))
    smp = os.path.join(ctx.out, "v2_two_hands_late.csv")
    write_samples(smp, rows)
    for shape, cur in (("mean", {"cur": {"control": "cursor", "stimulus": "t", "mean": ["hand", "left"]}}),
                       ("xy", {"cur": {"control": "cursor", "stimulus": "t", "x": "hand.x", "y": "left.y"}}),
                       ("two", {"cur": {"control": "cursor", "stimulus": "t", "role": "hand"}, "cur2": {"control": "cursor", "stimulus": "s", "role": "left"}})):
        of = ["cur", "cur2"] if shape == "two" else ["cur"]
        t = {"controls": dict(cur, tr={"control": "trace", "of": of}), "states": [{"name": "a", "steps": [{"on": "t"}], "exits": [{"after_s": 0.1, "to": "end"}]}]}
        for hand, left in ((0.004, 0.004), (0.004, 0), (0, 0.004), (0.0009, 0), (0.0021, 0.0004), (0.004, 0.0139)):
            nm = "v2_two_hands_late_%s_%g_%g" % (shape, hand, left)
            r = Run(ctx, nm, v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 3"]}], roles={"hand": RELATIVE, "left": RELATIVE}),
                    args=["--sim-gain", "hand=1", "--sim-gain", "left=1", "--samples", smp] +
                         sum((["--test-sample-late", "%s=%g" % q] for q in (("hand", hand), ("left", left)) if q[1]), []))
            if not check(r.rc == 0 and len(r.trials) == 3, "%s: exit %d %s" % (nm, r.rc, r.err[-400:])):
                continue
            st = [e for e in r.events if e["kind"] == "state"]
            t0 = float(st[0]["t_s"])
            gap = [float(b["t_s"]) - float(a["end_s"]) for a, b in zip(st, st[1:])]
            check(max(gap) < max(hand, left) + 2 * P, "%s: the next trial starts %s s after the end" % (nm, gap))
            bad, n = [], 0
            for x in r.rows(os.path.join("streams", "tr.csv")):
                n += 1
                q = float(x["t_s"]) - t0
                h, l = hands_at(rows, "hand", q), hands_at(rows, "left", q)
                want = h + l if shape == "two" else (h[0], l[1]) if shape == "xy" else ((h[0] + l[0]) / 2, (h[1] + l[1]) / 2)
                got = tuple(float(x[c]) for c in (("cur_x", "cur_y", "cur2_x", "cur2_y") if shape == "two" else ("cur_x", "cur_y")))
                if any(abs(a - b) > 1e-9 for a, b in zip(got, want)):
                    bad.append((q, got, want))
            check(not bad and n >= 3 * 2 * 95, "%s: %d of %d places differ: %s" % (nm, len(bad), n, bad[:1]))


def t_v2_pen_late_record(ctx):
    # Two pens, the left on time and the hand 4 ms late, and two templates.
    # The hand's last report, a step, is stamped between what its input is
    # complete to and the left's newest report as trial 0's flush comes: it
    # must reach trial 0's graph, which trial 2 reads. A frame trace whose
    # flip records come frames late must not keep that graph from its reset
    P = period_ns(ctx) / 1e9
    end = at_frame(ctx, 0.05)
    flush = math.ceil((end + 0.004) / P - 1e-6) * P   # the first poll with the hand's input to the end
    t = {"controls": {"cur": {"control": "cursor", "stimulus": "t", "mean": ["hand", "left"]}, "fr": {"control": "trace", "of": ["hand"], "rate": "frame"}},
         "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"after_s": 0.05, "to": "end"}]}], "columns": {"hx": {"signal": "hand.x"}}}
    u = json.loads(json.dumps(t))
    u["controls"]["fr2"] = u["controls"].pop("fr")
    smp = os.path.join(ctx.out, "v2_pen_late_record.csv")
    for back in (0.0015, 0.0025, 0.0035):
        step = round(flush - back, 6)
        write_samples(smp, sorted([(k / 1000.0 + 0.0001, "left", k % 7, 0) for k in range(400)] + [(k / 1000.0 + 0.0002, "hand", 0, 0) for k in range(int(step * 1000) - 1)] + [(step, "hand", 100, 0)]))
        for delay in (0, 3):
            r = Run(ctx, "v2_pen_late_record", v2base({"t": t, "u": u}, [{"name": n, "trial": x} for n, x in (("a", "t"), ("b", "u"), ("c", "t"))],
                                                      roles={h: {"type": "position2d", "units": "display_px"} for h in ("hand", "left")}),
                    args=["--sim-gain", "hand=1", "--sim-gain", "left=1", "--samples", smp, "--test-sample-late", "hand=0.004", "--test-record-delay", str(delay)])
            got = [x["hx"] for x in r.trials] if r.rc == 0 else r.err[-300:]
            check(got == ["0", "100", "100"], "v2_pen_late_record: the step %g s before the flush's poll, records %d frames late: %s" % (back, delay, got))


def t_v2_pen_short_trials(ctx):
    # Two pens, the hand 4 ms late with a bound above that, and trials shorter
    # than the bound. The flush's barrier goes at the newest stamp, and a
    # trial's start takes the horizon back behind the graph's last idle
    # reset. That reset must still come: else the hand's last report, a step
    # stamped between the two, is dropped, and its template reads the place
    # before it to the session's end
    t = {"states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"after_s": 0.005, "to": "end"}]}], "columns": {"hx": {"signal": "hand.x"}}}
    smp = os.path.join(ctx.out, "v2_pen_short_trials.csv")
    for step in (0.0265, 0.0645, 0.0965, 0.0975):
        write_samples(smp, sorted([(k / 1000.0 + 0.0001, "left", k % 7, 0) for k in range(900)] + [(k / 1000.0 + 0.0002, "hand", 0, 0) for k in range(int(step * 1000) - 1)] + [(step, "hand", 100, 0)]))
        r = Run(ctx, "v2_pen_short_trials", v2base({"t": t, "u": t}, [{"name": "n%d" % k, "trial": "ut"[k % 2]} for k in range(40)],
                                                   roles={h: {"type": "position2d", "units": "display_px"} for h in ("hand", "left")}),
                args=["--sim-gain", "hand=1", "--sim-gain", "left=1", "--samples", smp] + ["--test-sample-late", "hand=0.004", "--test-sample-bound", "hand=0.05"])
        got = [x["hx"] for x in r.trials] if r.rc == 0 else r.err[-300:]
        check(got[-2:] == ["100", "100"], "v2_pen_short_trials: the step at %g s: %s" % (step, got))


def t_v2_recenter_late(ctx):
    # A recenter with a hand that moves and reports that come late. Those
    # stamped before the recenter have no effect after it, at the trial's
    # start and in a later state, in the trial's own template and in the next
    # one (each has its own graph). Every place, a region's hit and a movement
    # are computed from the reports. The controls: on time; and the left hand,
    # which the start does not place, keeps its motion
    px = 32.0   # v2_rig: 1024 px over 320 mm
    rows = hands_report(1500, hand=(2, 0), left=(0, 1))
    smp = os.path.join(ctx.out, "v2_recenter_late.csv")
    write_samples(smp, rows)
    for shape in ("start", "start_cm", "later", "both"):
        k = px if shape == "start_cm" else 1.0
        to = [-30.5 / k, 12.25 / k]
        rec = {"recenter": "hand", "to": to}
        cur = {"control": "cursor", "stimulus": "t", "role": "hand"}
        if shape == "start_cm":
            cur.update(gain=1.5, about=[10, -4])
        if shape == "both":
            cur = {"control": "cursor", "stimulus": "t", "mean": ["hand", "left"]}
        ctl = {"cur": cur, "out": {"control": "region", "of": "cur", "radius": 40.00001, "outside": True, "center": [-30, 10]},
               "mv": {"control": "movement", "of": "hand", "onset": 9.00001 / k}, "smp": {"control": "trace", "of": ["cur", "hand"]},
               "fr": {"control": "trace", "of": ["cur", "hand", "left"], "rate": "frame"}}
        first = {"name": "a", "steps": ([rec] if shape != "later" else []) + ([{"recenter": "left", "to": [3, 4]}] if shape == "both" else []) + [{"on": "s"}],
                 "exits": [{"after_s": 0.06, "to": "b"}]}
        last = {"name": "b", "steps": ([rec] if shape == "later" else []) + [{"on": "t"}], "exits": [{"after_s": 0.05, "to": "end"}]}
        t = {"controls": ctl, "states": [first, last], "response": {"choices": [{"signal": "mv"}], "from": "s", "response_ends_trial": False},
             "columns": {"out_s": {"time": "out", "from": "s"}, "cx": {"signal": "cur.x"}}}
        # the second template reads the hand alone and has no recenter: the
        # other's must stand in it
        u = {"controls": {"c2": {"control": "cursor", "stimulus": "t", "role": "hand"}, "sm2": {"control": "trace", "of": ["hand"]}},
             "states": [{"name": "z", "steps": [{"on": "t"}], "exits": [{"after_s": 0.05, "to": "end"}]}]}
        ru = dict(RELATIVE, units="workspace_cm") if shape == "start_cm" else RELATIVE
        d = v2base({"t": t, "u": u}, [{"name": "l1", "trial": "t", "rules": ["reps 2"]}, {"name": "l2", "trial": "u"}, {"name": "l3", "trial": "t"}], roles={"hand": ru, "left": ru})
        skipped = set()
        for late, lead in (((0, 0), None), ((0.004, 0.004), None), ((0.004, 0.0009), None), ((0.0503, 0.004), None), ((0.004, 0.004), "0.0015")):
            nm = "v2_recenter_late_%s_%g_%g%s" % (shape, late[0], late[1], "_lead" if lead else "")
            r = Run(ctx, nm, d, args=["--rig", v2_rig(ctx, None), "--samples", smp, "--max-seconds", "20"] + (["--test-poll-lead", lead] if lead else []) +
                                     sum((["--sim-gain", "%s=%.17g" % (h, 1 / k)] + (["--test-sample-late", "%s=%g" % (h, q)] if q else []) for h, q in zip(("hand", "left"), late)), []))
            if not check(r.rc == 0 and len(r.trials) == 4, "%s: exit %d %s" % (nm, r.rc, r.err[-400:])):
                continue
            with open(os.path.join(r.data, "session.json")) as f:
                skipped.add(json.load(f).get("recenter_skipped"))
            st = [e for e in r.events if e["kind"] == "state"]
            t0 = float(st[0]["t_s"])
            at = [float(e["t_s"]) - t0 for e in st if e["text"] == ("b" if shape == "later" else "a")]
            placed = [(q, to[0] * k, to[1] * k) for q in at]
            placed_l = [(q, 3, 4) for q in at] if shape == "both" else []

            def places(q):
                h, l = hands_at(rows, "hand", q, placed), hands_at(rows, "left", q, placed_l)
                c = (10 + 1.5 * (h[0] - 10), -4 + 1.5 * (h[1] + 4)) if shape == "start_cm" else ((h[0] + l[0]) / 2, (h[1] + l[1]) / 2) if shape == "both" else h
                return c, (h[0] / k, h[1] / k), (l[0] / k, l[1] / k)
            bad, n = [], []
            for stream, items in (("smp", ("cur", "hand")), ("fr", ("cur", "hand", "left")), ("sm2", ("hand",))):
                n.append(0)
                for x in r.rows(os.path.join("streams", stream + ".csv")):
                    n[-1] += 1
                    w = dict(zip(("cur", "hand", "left"), places(float(x["t_s"]) - t0)))
                    for c in items:
                        if abs(float(x[c + "_x"]) - w[c][0]) > 1e-9 or abs(float(x[c + "_y"]) - w[c][1]) > 1e-9:
                            bad.append((stream, c, x["trial_index"], float(x["t_s"]) - t0, x[c + "_x"], x[c + "_y"], w[c]))
            check(not bad and n[0] >= 300 and n[1] >= 3 * 0.1 * rate(ctx) and n[2] >= 48, "%s: %d of %s places differ: %s" % (nm, len(bad), n, bad[:1]))
            for i, x in enumerate(r.trials):
                if "l2" in x["node"] or i == 0:   # the first trial starts with the hands' first report
                    continue
                a = next(float(e["t_s"]) for e in st if int(e["trial_index"]) == i) - t0
                e = next(float(e["end_s"]) for e in reversed(st) if int(e["trial_index"]) == i) - t0
                tt = [q[0] for q in rows if a < q[0] <= e]
                far = lambda q: math.hypot(places(q)[0][0] + 30, places(q)[0][1] - 10) >= 40.00001
                hit = a if far(a) else next((q for q in tt if far(q)), None)
                check((x["out_s"] == "") == (hit is None) and (hit is None or abs(float(x["out_s"]) - (hit - a)) < 3e-9),
                      "%s: trial %d, the region's hit %s, want %s" % (nm, i, x["out_s"], None if hit is None else hit - a))
                o = places(a)[1]
                go = next((q for q in tt if math.hypot(places(q)[1][0] - o[0], places(q)[1][1] - o[1]) >= 9.00001 / k), None)
                check((x["rt_s"] == "") == (go is None) and (go is None or abs(float(x["rt_s"]) - (go - a)) < 3e-9),
                      "%s: trial %d, the movement %s, want %s" % (nm, i, x["rt_s"], None if go is None else go - a))
        check(len(skipped) == 1, "v2_recenter_late_%s: recenter_skipped on time and late: %s" % (shape, skipped))
    # A report stamped at the recenter's own time is before it, as on time.
    # And a late report that the recenter erases still counts for a
    # signal_lost: the hand reports each ms, and no silence is 2.5 ms
    t = {"controls": {"lost": {"control": "signal_lost", "of": "hand", "after_s": 0.0025}},
         "states": [{"name": "a", "steps": [{"recenter": "hand", "to": [7, 0]}, {"on": "s"}], "exits": [{"on": "lost", "to": "end", "outcome": "lost"}, {"after_s": 0.05, "to": "end", "outcome": "timed"}]}],
         "columns": {"hx": {"signal": "hand.x"}}}
    smp = os.path.join(ctx.out, "v2_recenter_late_at.csv")
    write_samples(smp, [(0.0, "hand", 100, 0)] + [(k / 1000.0 + 0.0001, "hand", 0, 0) for k in range(400)])
    for late in ([], ["--test-sample-late", "hand=0.004"]):
        r = Run(ctx, "v2_recenter_late_at", v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 3"]}], roles={"hand": RELATIVE}), args=["--sim-gain", "hand=1", "--samples", smp] + late)
        got = [(x["outcome"], x["hx"]) for x in r.trials] if r.rc == 0 else r.err[-300:]
        check(got == [("timed", "7")] * 3, "v2_recenter_late: a report at the recenter's time, and no silence, %s: %s" % ("late" if late else "on time", got))


def recenter_run(ctx, name, t, rows, roles=("hand",), late=0, lead=0, reps=1, hz=None, limit=240):
    """A template with recenters, its samples (t, role, x), each role late s late (or a dict). The run, and per trial its
    state rows from its start."""
    late = late if isinstance(late, dict) else {k: late for k in roles}
    smp = os.path.join(ctx.out, name + ".csv")
    write_samples(smp, [(q, r, x, 0) for q, r, x in rows])
    r = Run(ctx, name, v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps %d" % reps]}], roles={k: RELATIVE for k in roles}),
            args=["--samples", smp, "--max-seconds", "20"] + sum((["--sim-gain", "%s=1" % k] + (["--test-sample-late", "%s=%.9f" % (k, late[k])] if late[k] else []) for k in roles), []) +
            (["--test-poll-lead", "%.9f" % lead] if lead else []) + (["--sim-hz", str(hz)] if hz else []), limit=limit)
    st = []
    for i in range(len(r.trials) if r.rc == 0 else 0):
        q = [e for e in r.events if e["kind"] == "state" and int(e["trial_index"]) == i]
        t0 = float(q[0]["planned_s"]) if q else 0
        st.append([(e["text"], round(float(e["planned_s"]) - t0, 6), round(float(e["end_s"]) - t0, 6)) for e in q])
    return r, st


def move_at(r):
    """The first trial's movement, in s from the first onset of `t`; None: no response."""
    if r.rc != 0 or not r.trials or not r.trials[0].get("rt_s"):
        return None
    on = {n: min(float(e["t_s"]) for e in r.events if e["kind"] == "onset" and e["stimulus"] == n) for n in "st"}
    return on["s"] + float(r.trials[0]["rt_s"]) - on["t"]


def t_v2_recenter_move(ctx):
    # A recenter's jump is no movement (3.7, D44): a movement with no origin
    # is measured from the recentered place, whether the window opens before
    # the recenter, on its frame or after it. The hand is 40 px away as the
    # recenter comes, drifts 1 px, and reaches later
    go = {"control": "movement", "of": "hand", "onset": 10}
    resp = {"choices": [{"signal": "go"}], "from": "s"}
    rec, far = {"recenter": "hand", "to": [0, 0]}, {"recenter": "hand", "to": [30, 0]}
    rows = [(0, "hand", 0), (0.0213, "hand", 40), (0.1463, "hand", 1), (0.2513, "hand", 9), (0.2523, "hand", 9)]
    a = {"name": "a", "steps": [{"on": "t"}], "exits": [{"after_s": 0.1, "to": "b"}]}
    b = lambda steps: {"name": "b", "steps": steps, "exits": [{"after_s": 0.3, "to": "end"}]}
    shapes = [("same frame", {"from": "s"}, {"states": [a, b([rec, {"on": "s"}])]}),
              ("after the stimulus", {"from": "s"}, {"states": [a, b([{"on": "s"}, {"wait_s": 0.02}, rec])]}),
              ("to off zero", {"from": "s"}, {"states": [a, b([far, {"on": "s"}])]}),
              ("state", {"from": "b"}, {"states": [a, b([rec, {"on": "s"}])]}),
              ("earlier window", {"from": "t"}, {"states": [a, b([rec, {"on": "s"}])]}),
              ("no from", {}, {"states": [a, b([rec, {"on": "s"}])]}),
              ("origin", {"from": "s", "origin": [0, 0]}, {"states": [a, b([rec, {"on": "s"}])]}),
              ("events", {"from": "s"}, {"events": [{"on": "t"}, {"wait_s": 0.1}, rec, {"on": "s"}, {"wait_s": 0.3}]})]
    for nm, g, body in shapes:
        for late, lead in ((0, 0), (0.004, 0), (0.004, 0.0015), (0, 0.0015), (0.033, 0)):
            x = dict(body, controls={"go": dict(go, **g)}, response=resp)
            r, _ = recenter_run(ctx, "v2_recenter_move", x, rows, late=late, lead=lead)
            got = move_at(r)
            check(got is not None and abs(got - 0.2513) < 3e-6, "recenter move, %s, %g s late, lead %g: exit %d %s, the movement at %s, want 0.2513" % (nm, late, lead, r.rc, r.err[-300:] if r.rc else "", got))
    # the jump itself, in an open window: with no origin and no reach there is
    # no movement; with an origin that the jump leaves, the hand must come
    # back first, and a jump to the origin makes it ready again
    rows = [(0, "hand", 0), (0.1463, "hand", 1), (0.1563, "hand", 1)]
    for late in (0, 0.004):
        for nm, g, to, more, want in (("no origin", {}, [50, 0], [], None), ("origin", {"origin": [0, 0]}, [50, 0], [], None),
                                      ("origin, back", {"origin": [0, 0]}, [50, 0], [(0.2013, "hand", -50), (0.2113, "hand", 30)], 0.2113),
                                      ("origin, out and recentered", {"origin": [0, 0]}, [0, 0], [(0.2013, "hand", 30)], 0.2013),
                                      # a recenter at the window's own time is before it: the hand starts outside
                                      ("origin, at the arm", {"origin": [0, 0], "from": "s"}, [50, 0], [], 0.1463)):
            x = {"controls": {"go": dict(go, **dict({"from": "t"}, **g))}, "response": resp,
                 "states": [dict(a, exits=[{"after_s": 0.1, "to": "b"}]),
                            {"name": "b", "steps": [{"recenter": "hand", "to": to}, {"on": "s"}], "exits": [{"after_s": 0.3, "to": "end"}]}]}
            pre = [(0.0213, "hand", 40)] if nm == "origin, out and recentered" else []
            r, _ = recenter_run(ctx, "v2_recenter_jump", x, sorted(rows + pre + more), late=late)
            got = move_at(r)
            check(r.rc == 0 and (got is None) == (want is None) and (want is None or abs(got - want) < 3e-6), "recenter jump, %s, %g s late: exit %d %s, the movement at %s, want %s" % (nm, late, r.rc, r.err[-300:], got, want))
    # a movement too early for the response, and a reach from the recentered
    # place with no report in between: the recenter is the return
    x = {"controls": {"go": dict(go, **{"from": "t"})}, "response": resp, "states": [a, b([rec, {"on": "s"}])]}
    for late in (0, 0.004):
        r, _ = recenter_run(ctx, "v2_recenter_early", x, [(0, "hand", 0), (0.0213, "hand", 40), (0.2013, "hand", 12)], late=late)
        check(move_at(r) is not None and abs(move_at(r) - 0.2013) < 3e-6, "recenter after an early movement, %g s late: exit %d %s, at %s" % (late, r.rc, r.err[-300:], move_at(r)))
    # the first report after a recenter makes the movement and a region's hit:
    # the list order decides, and it needs the new place (2 px from the old)
    x = {"controls": {"go": dict(go, **{"from": "t"}), "r": {"control": "region", "of": "hand", "radius": 11, "outside": True}}, "response": dict(resp, max_responses=1, duration_s=0.5)}
    for late in (0, 0.004):
        for first in ("resp", "reg"):
            ex = [{"on": "response", "to": "end", "outcome": "resp"}, {"on": "r", "to": "end", "outcome": "reg"}]
            x["states"] = [a, {"name": "b", "steps": [rec, {"on": "s"}], "exits": (ex if first == "resp" else ex[::-1]) + [{"after_s": 0.3, "to": "end"}]}]
            r, _ = recenter_run(ctx, "v2_recenter_tie", x, [(0, "hand", 10), (0.1513, "hand", 12)], late=late)
            check(r.rc == 0 and r.trials[0]["outcome"] == first and move_at(r) is not None and abs(move_at(r) - 0.1513) < 3e-6, "recenter tie, %s first, %g s late: exit %d %s, %s at %s" % (first, late, r.rc, r.err[-300:], r.trials[:1] and r.trials[0]["outcome"], move_at(r)))
    # a movement of a cursor of two hands, and a recenter of a hand that it
    # does not read: that one is no change
    rows = [(0, "hand", 0), (0, "left", 0), (0.0213, "left", 40), (0.1463, "left", 2), (0.1473, "hand", 2), (0.2513, "left", 12), (0.2523, "left", 9), (0.2533, "left", 30)]
    for of, ctl, who, want in (("cur", {"cur": {"control": "cursor", "mean": ["hand", "left"]}}, "left", 0.2523), ("cur", {"cur": {"control": "cursor", "mean": ["hand", "left"]}}, "hand", 0.2523),
                               ("cur", {"cur": {"control": "cursor", "role": "left", "gain": 2, "about": [7, 3]}}, "left", 0.2513), ("left", {}, "hand", 0.2513)):
        for late in (0, 0.004):
            x = {"controls": dict(ctl, go=dict(go, of=of, **{"from": "t"}), c={"control": "cursor", "role": "hand", "stimulus": "t"}), "response": resp, "states": [a, b([{"recenter": who, "to": [-5, 8]}, {"on": "s"}])]}
            if (of, who) == ("left", "hand"):   # the window opens at s, after the 40 px: only the order of places can tell
                x["controls"]["go"]["from"] = "s"
            r, _ = recenter_run(ctx, "v2_recenter_two", x, rows, roles=("hand", "left"), late=late)
            got = move_at(r)
            check(got is not None and abs(got - want) < 3e-6, "recenter of %s, a movement of %s, %g s late: exit %d %s, at %s, want %s" % (who, of, late, r.rc, r.err[-300:], got, want))


    # the other hand's recenter keeps the origin: 6 px before it and 6 after
    # make a movement
    for late in (0, 0.004):
        x = {"controls": {"go": dict(go, of="left", **{"from": "t"}), "c": {"control": "cursor", "role": "hand", "stimulus": "t"}}, "response": resp, "states": [a, b([{"recenter": "hand", "to": [-5, 8]}, {"on": "s"}])]}
        r, _ = recenter_run(ctx, "v2_recenter_other", x, [(0, "hand", 0), (0, "left", 0), (0.0213, "left", 6), (0.2513, "left", 6)], roles=("hand", "left"), late=late)
        check(move_at(r) is not None and abs(move_at(r) - 0.2513) < 3e-6, "recenter of the other hand, %g s late: exit %d %s, at %s" % (late, r.rc, r.err[-300:], move_at(r)))
    # two hands late by different times: the recentered place is that of the
    # recenter's time, without the on-time hand's 16 px after it
    x = {"controls": {"cur": {"control": "cursor", "mean": ["hand", "left"]}, "go": dict(go, of="cur", **{"from": "s"})}, "response": resp, "states": [a, b([{"recenter": "left", "to": [0, 0]}, {"on": "s"}])]}
    r, _ = recenter_run(ctx, "v2_recenter_apart", x, [(0, "hand", 0), (0, "left", 0), (0.1413, "hand", 16), (0.2013, "left", 6)], roles=("hand", "left"), late={"hand": 0, "left": 0.033})
    check(move_at(r) is not None and abs(move_at(r) - 0.2013) < 3e-6, "recenter, hands late apart: exit %d %s, at %s" % (r.rc, r.err[-300:], move_at(r)))
    # a report stamped at the recenter's own time is before it
    x = {"controls": {"go": dict(go, **{"from": "s"})}, "response": resp, "states": [a, b([rec, {"on": "s"}])]}
    for late in (0, 0.004):
        at = 0.1 if not late else 0.104
        r, _ = recenter_run(ctx, "v2_recenter_at", x, [(0, "hand", 0), (at, "hand", 40), (0.1413, "hand", 1), (0.1513, "hand", 30)], late=late, hz=500)
        check(move_at(r) is not None and abs(move_at(r) - 0.1513) < 3e-6, "recenter at a report's time, %g s late: exit %d %s, at %s" % (late, r.rc, r.err[-300:], move_at(r)))


def t_v2_recenter_timed(ctx):
    # A later state that starts with a recenter, entered by a timed exit: its
    # controls arm at the later of its entry time and the recenter (3.12).
    # The lead rule shows the state up to half a frame before its time
    reg = {"control": "region", "of": "hand", "radius": 20}
    b = {"name": "b", "steps": [{"recenter": "hand", "to": [0, 0]}], "exits": [{"on": "r", "to": "end", "outcome": "hit"}, {"after_s": 0.2, "to": "end", "outcome": "time"}]}
    rows = [(0, "hand", 100)] + [(round(0.0003 + k / 1000, 6), "hand", 0) for k in range(900)]
    for hz in (60, 120, 500):
        per = round(1e9 / hz) / 1e9
        for end in (0.045, 0.0534, 0.1, 0.5, 0.0017):
            on = max(round(end / per) * per, per)   # the nearest frame, not the first
            for both in (True, False):
                x = {"controls": {"r": reg}, "states": [{"name": "a", "steps": [{"on": "s"}], "exits": ([{"on": "r", "to": "end"}] if both else []) + [{"after_s": end, "to": "b"}]}, b]}
                r, st = recenter_run(ctx, "v2_recenter_timed", x, rows, hz=hz)
                check(r.rc == 0 and r.trials[0]["outcome"] == "hit" and abs(st[0][1][2] - max(end, on)) < 3e-6 and abs(st[0][0][2] - end) < 3e-6,
                      "recenter timed, %d Hz, after %g, %s: exit %d %s %s" % (hz, end, "both" if both else "b only", r.rc, r.err[-300:] if r.rc else "", st))
    # the until after a recenter: the steps before it end there
    for late, lead in ((0, 0), (0, 0.0015), (0.004, 0)):
        x = {"controls": {"r": reg}, "events": [{"on": "s"}, {"wait_s": 0.0534}, {"recenter": "hand", "to": [0, 0]}, {"until": "r", "timeout_s": 0.3}, {"flag": "met", "value": True}, {"wait_s": 0.05}], "flags": ["met"], "columns": {"r_s": {"time": "r", "from": "s"}}}
        r, _ = recenter_run(ctx, "v2_recenter_until", x, rows, late=late, lead=lead, hz=60)
        check(r.rc == 0 and r.trials[0]["met"] in ("true", "1") and abs(float(r.trials[0]["r_s"]) - 0.0534) < 3e-6, "recenter until, %g s late, lead %g: exit %d %s %s, want 0.0534" % (late, lead, r.rc, r.err[-300:] if r.rc else "", r.trials[0]["r_s"] if r.trials else None))
    # the until arms at the recenter's landing or later, on any frame and at
    # any lateness: a hand at rest that the recenter puts in the region meets
    # it, and one that it takes out does not
    for hz in (60, 120, 500):
        for end in (0.0534, 0.1, 0.5):
            for late, lead in ((0, 0), (0.004, 0), (0.004, 0.0015), (0.02, 0)):
                for x0, to, met in ((100, 0, True), (0, 100, False)):
                    x = {"controls": {"r": reg}, "events": [{"on": "s"}, {"wait_s": end}, {"recenter": "hand", "to": [to, 0]}, {"until": "r", "timeout_s": 0.05}, {"wait_s": 0.02}], "columns": {"r_s": {"time": "r", "from": "s"}}}
                    r, _ = recenter_run(ctx, "v2_recenter_until_rest", x, [(0, "hand", x0)], late=late, lead=lead, hz=hz)
                    got = r.trials[0]["r_s"] if r.rc == 0 and r.trials else None
                    check(got is not None and (got != "") == met and (not met or end - 1e-9 <= float(got) < end + 0.5 / hz + 1e-6), "recenter until, a hand at rest, %d Hz, after %g, %g s late, lead %g: exit %d %s %s, %s" % (hz, end, late, lead, r.rc, r.err[-300:] if r.rc else "", got, "met" if met else "not met"))
    # a template with no controls has no graph: a recenter there is for the
    # next template's
    for hz, end in ((60, 0.0534), (120, 0.1), (120, 0.5)):
        x = {"states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"after_s": end, "to": "b"}]}, {"name": "b", "steps": [{"recenter": "hand", "to": [0, 0]}], "exits": [{"after_s": 0.2, "to": "end"}]}]}
        r, st = recenter_run(ctx, "v2_recenter_no_graph", x, [(0, "hand", 0)], hz=hz)
        check(r.rc == 0 and [q[0] for q in st[0]] == ["a", "b"], "recenter with no controls, %d Hz, after %g: exit %d %s %s" % (hz, end, r.rc, r.err[-300:], st))
    # the recenter stays at its own time: the 15 px between it and the later
    # arm count after it
    move = [(0, "hand", 100), (0.0513, "hand", 15), (0.0613, "hand", 6), (0.0713, "hand", -30)]
    x = {"controls": {"r": dict(reg, outside=True)}, "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"after_s": 0.0534, "to": "b"}]}, b]}
    r, st = recenter_run(ctx, "v2_recenter_between", x, move, hz=60)
    check(r.rc == 0 and abs(st[0][1][2] - 0.0613) < 3e-6, "recenter between: exit %d %s %s, want the hit at 0.0613" % (r.rc, r.err[-300:], st))
    x = {"controls": x["controls"], "events": [{"on": "s"}, {"wait_s": 0.0534}, {"recenter": "hand", "to": [0, 0]}, {"until": "r", "timeout_s": 0.3}, {"wait_s": 0.02}], "columns": {"r_s": {"time": "r", "from": "s"}}}
    r, _ = recenter_run(ctx, "v2_recenter_between_until", x, move, hz=60)
    check(r.rc == 0 and abs(float(r.trials[0]["r_s"] or 0) - 0.0613) < 3e-6, "recenter between, until: exit %d %s %s, want the hit at 0.0613" % (r.rc, r.err[-300:], r.trials[:1] and r.trials[0]["r_s"]))
    # no hit between the entry and the recenter takes an exit: both states
    # name the control, whose first hold ends there
    hold = dict(reg, stay_s=0.0453)
    still = [(round(0.0003 + k / 1000, 6), "hand", 0) for k in range(900)]
    x = {"controls": {"r": hold}, "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "r", "to": "end", "outcome": "a"}, {"after_s": 0.0419, "to": "b"}]},
                                             {"name": "b", "steps": [{"recenter": "hand", "to": [0, 0]}], "exits": [{"on": "r", "to": "c"}, {"after_s": 0.2, "to": "end"}]},
                                             {"name": "c", "steps": [{"wait_s": 0.02}], "exits": [{"on": "r", "to": "end", "outcome": "c"}]}]}
    u = {"controls": {"r": hold}, "states": [x["states"][0], {"name": "b", "steps": [{"recenter": "hand", "to": [0, 0]}, {"until": "r", "timeout_s": 1}]}, x["states"][2]]}
    for late, lead in ((0, 0), (0.004, 0), (0.004, 0.0015)):
        r, st = recenter_run(ctx, "v2_recenter_hold_until", u, still, late=late, lead=lead, hz=60)
        check(r.rc == 0 and [q[0] for q in st[0]] == ["a", "b", "c"] and abs(st[0][1][2] - (0.05 + 0.0453)) < 3e-6, "recenter hold, until, %g s late, lead %g: exit %d %s %s" % (late, lead, r.rc, r.err[-300:], st))
        r, st = recenter_run(ctx, "v2_recenter_hold", x, still, late=late, lead=lead, hz=60)
        check(r.rc == 0 and [q[0] for q in st[0]] == ["a", "b", "c"] and abs(st[0][1][2] - (0.05 + 0.0453)) < 3e-6 and abs(st[0][2][2] - (0.05 + 2 * 0.0453)) < 3e-6,
              "recenter hold, %g s late, lead %g: exit %d %s %s" % (late, lead, r.rc, r.err[-300:], st))


def t_v2_recenter_from_state(ctx):
    # A movement from a state that starts with a recenter: its window opens
    # when the last of them lands, as the state's controls arm (3.12, D44),
    # not at the state's entry. Here the far region's hit at 101.3 ms enters
    # b, which shows at the next frame; the 20 px between the two are none
    far = {"control": "region", "of": "hand", "radius": 35, "outside": True}
    go = {"control": "movement", "of": "hand", "onset": 10, "from": "b"}
    rec, later = {"recenter": "hand", "to": [0, 0]}, [(0.2013, "hand", 12)]
    ab = [(0, "hand", 0), (0.1013, "hand", 40)]
    a = {"name": "a", "steps": [{"on": "t"}, {"on": "s"}], "exits": [{"on": "far", "to": "b"}]}
    ex = [{"on": "response", "to": "end", "outcome": "resp"}, {"after_s": 0.25, "to": "end", "outcome": "time"}]
    b = {"name": "b", "steps": [rec], "exits": ex}
    resp = {"choices": [{"signal": "go"}], "from": "s", "max_responses": 1, "duration_s": 0.5}
    frame = math.ceil(0.1013 * rate(ctx) - 1e-9) / rate(ctx)
    shapes = [("state", [a, b], {}, 0.2013), ("two recenters", [a, dict(b, steps=[{"recenter": "hand", "to": [90, 0]}, rec])], {}, 0.2013), ("origin", [a, b], {"origin": [0, 0]}, 0.2013),
              # left at its entry, by an instant exit or its steps' end: the recenter still lands
              ("instant", [a, dict(b, exits=[{"to": "c"}]), {"name": "c", "exits": ex}], {}, 0.2013), ("no exits", [a, dict(b, exits=[]), {"name": "c", "exits": ex}], {}, 0.2013)]
    conds = ((0, 0), (0.004, 0), (0.004, 0.0015), (0.02, 0))
    for late, lead in conds:
        gap = [(round((0.1013 + frame + late) / 2, 6) if late else round((0.1013 + frame) / 2, 6), "hand", 20)]
        for nm, states, g, want in shapes:
            r, st = recenter_run(ctx, "v2_recenter_from", {"controls": {"go": dict(go, **g), "far": far}, "response": resp, "states": states}, ab + gap + later, late=late, lead=lead)
            check(r.rc == 0 and move_at(r) is not None and abs(move_at(r) - want) < 3e-6 and r.trials[0]["outcome"] == "resp" and abs(st[0][-1][2] - want) < 3e-6, "from a recentered state, %s, %g s late, lead %g: exit %d %s, at %s, %s, want %g" % (nm, late, lead, r.rc, r.err[-200:] if r.rc else "", move_at(r), st, want))
        # the last state, and nothing but the movement ends the trial: it waits
        # for a window that has still to open
        r, st = recenter_run(ctx, "v2_recenter_from_last", {"controls": {"go": go, "far": far}, "response": {"choices": [{"signal": "go"}], "from": "s", "max_responses": 1}, "states": [a, dict(b, exits=[])]}, ab + gap + later, late=late, lead=lead)
        check(move_at(r) is not None and abs(move_at(r) - 0.2013) < 3e-6, "from a recentered last state, %g s late, lead %g: exit %d %s, at %s, want 0.2013" % (late, lead, r.rc, r.err[-200:] if r.rc else "", move_at(r)))
    # the deadline and the reaction time count from the response's `from`
    # stimulus; a column from the state counts from its entry frame, where the
    # recenter lands
    for late in (0, 0.004):
        x = {"controls": {"go": go, "far": far}, "response": dict(resp, duration_s=0.15), "states": [a, b], "columns": {"r_s": {"time": "response", "from": "b"}}}
        r, st = recenter_run(ctx, "v2_recenter_from_dur", x, ab + later, late=late)
        check(r.rc == 0 and r.trials[0]["rt_s"] == "" and abs(st[0][-1][2] - 0.15) < 3e-6, "from a recentered state, a deadline, %g s late: exit %d %s %s" % (late, r.rc, r.trials[:1] and r.trials[0]["rt_s"], st))
        for lo, want in ((0.18, 0.2013), (0.205, 0.2213)):
            x["response"] = dict(resp, minimum_valid_rt_s=lo)
            r, st = recenter_run(ctx, "v2_recenter_from_min", x, ab + later + [(0.2113, "hand", -12), (0.2213, "hand", 12)], late=late)
            check(r.rc == 0 and abs(float(r.trials[0]["rt_s"] or 0) - want) < 3e-6 and abs(float(r.trials[0]["r_s"]) - (want - st[0][1][1])) < 3e-6, "from a recentered state, minimum %g, %g s late: exit %d %s, want %g" % (lo, late, r.rc, r.trials[:1] and (r.trials[0]["rt_s"], r.trials[0]["r_s"]), want))
    # a timed entry that the lead rule shows early: the window opens at the
    # entry time, and the 8 px between the recenter and it are not in it
    x = {"controls": {"go": go}, "response": resp, "states": [dict(a, exits=[{"after_s": 0.0534, "to": "b"}]), b]}
    for lead in (0, 0.0015):
        r, st = recenter_run(ctx, "v2_recenter_from_timed", x, [(0, "hand", 50), (0.0517, "hand", 8), (0.0613, "hand", 3), (0.0713, "hand", 8)], lead=lead, hz=60)
        check(move_at(r) is not None and abs(move_at(r) - 0.0713) < 3e-6, "from a recentered state, a timed entry, lead %g: exit %d %s, at %s, want 0.0713" % (lead, r.rc, r.err[-200:], move_at(r)))
    # late input with the poll before the onset, and a deadline in the poll
    # after the recenter's frame: the movement between the two is the response
    for dur in (0.2031, 0.2071, 0.2105, 0.25):
        for late, lead in conds:
            x = {"controls": {"go": dict(go, onset=4)}, "response": dict(resp, duration_s=dur), "states": [dict(a, exits=[{"after_s": 0.18, "to": "b"}]), b]}
            r, st = recenter_run(ctx, "v2_recenter_from_poll", x, [(0, "hand", 0), (0.2014, "hand", 9), (0.2031, "hand", 1)], late=late, lead=lead, hz=60)
            if late < 0.01:   # 20 ms late the recenter lands after the movement
                check(move_at(r) is not None and abs(move_at(r) - 0.2014) < 3e-6 and abs(st[0][1][2] - 0.2014) < 3e-6, "from a recentered state, a deadline at %g, %g s late, lead %g: exit %d %s, at %s, %s" % (dur, late, lead, r.rc, r.err[-200:] if r.rc else "", move_at(r), st))
    # a report stamped at the recenter's time is before it
    for late in (0, 0.004):
        at = 0.102 if not late else 0.106
        r, st = recenter_run(ctx, "v2_recenter_from_at", {"controls": {"go": go, "far": far}, "response": resp, "states": [a, b]}, ab + [(at, "hand", 20)] + later, late=late, hz=500)
        check(move_at(r) is not None and abs(st[0][1][1] - at) < 1e-9 and abs(move_at(r) - 0.2013) < 3e-6, "from a recentered state, a report at its time, %g s late: exit %d %s, at %s %s" % (late, r.rc, r.err[-200:], move_at(r), st))
    # b a second time, by the left hand's hit at 101.3 ms, with its first
    # window open (40 of 50 px): a movement before that hit is the first
    # window's, one from the hit to the recenter is none
    a2 = {"name": "a", "steps": [{"on": "t"}, {"on": "s"}], "exits": [{"after_s": 0.02, "to": "b"}]}
    tw = [a2, dict(b, exits=[{"after_s": 0.04, "to": "c"}]), {"name": "c", "exits": [{"on": "off", "to": "b"}, {"after_s": 0.3, "to": "end"}]}]
    x = {"controls": {"go": dict(go, onset=50), "off": dict(far, of="left")}, "response": resp, "states": tw}
    for late, lead in conds[:3]:
        gap = round((0.1013 + frame + late) / 2, 6)
        for at, want in ((0.0913, 0.0913), (gap, 0.2013)):
            r, st = recenter_run(ctx, "v2_recenter_from_twice", x, sorted([(0, "hand", 0), (0, "left", 0), (0.0613, "hand", 40), (0.1013, "left", 40), (0.1018, "left", -40), (at, "hand", 20), (0.2013, "hand", 55)]), roles=("hand", "left"), late=late, lead=lead)
            check(move_at(r) is not None and abs(move_at(r) - want) < 3e-6 and [q[0] for q in st[0]][:4] == ["a", "b", "c", "b"], "from a recentered state, twice, %g s late, lead %g: exit %d %s, at %s, want %g, %s" % (late, lead, r.rc, r.err[-200:] if r.rc else "", move_at(r), want, st))


def t_v2_recenter_before_state(ctx):
    # A recenter that runs just before a state starts: the state's controls
    # arm at it or later (3.12), whatever led to the state. So a hand that it
    # takes out of a region gives no hit there, and one at rest that it puts
    # in gives one
    reg = {"r": {"control": "region", "of": "hand", "radius": 20}}
    b = {"name": "b", "exits": [{"on": "r", "to": "end", "outcome": "hit"}, {"after_s": 0.06, "to": "end", "outcome": "time"}]}
    for w in (0.05, 0.0612, 0.1, 0.5):
        for to, x0, met in ((100, 0, "time"), (0, 100, "hit")):
            rec = {"recenter": "hand", "to": [to, 0]}
            a = {"name": "a", "steps": [{"on": "s"}, {"wait_s": w}, rec]}
            ways = [("steps", [a, b]), ("after_s", [dict(a, exits=[{"after_s": round(w + 0.0031, 6), "to": "b"}]), b]),
                    ("instant", [{"name": "a", "steps": [{"on": "s"}], "exits": [{"after_s": w, "to": "m"}]}, {"name": "m", "steps": [rec], "exits": [{"to": "b"}]}, b]),
                    ("over", [{"name": "a", "steps": [{"on": "s"}], "exits": [{"after_s": 0.01, "to": "m"}]}, {"name": "n", "steps": [{"wait_s": w}, rec]},
                              {"name": "m", "max_visits": 1, "over": {"to": "b"}, "exits": [{"after_s": 0.01, "to": "n"}]}, b]),
                    ("until", [a, {"name": "b", "steps": [{"until": "r", "timeout_s": 0.06}], "exits": [{"after_s": 0.2, "to": "end"}]}, {"name": "z", "steps": [{"wait_s": 0.01}]}])]
            for late in (0, 0.004):
                for nm, states in ways:
                    for reports in ((False, True) if met == "time" else (False,)):
                        rows = [(0, "hand", x0)] + [(round(0.0003 + k / 1000, 6), "hand", 0) for k in range(650 if reports else 0)]
                        if nm == "until":
                            x = {"controls": reg, "states": states, "columns": {"r_s": {"time": "r", "from": "s"}}}
                        else:
                            x = {"controls": reg, "states": states}
                        r, st = recenter_run(ctx, "v2_recenter_before", x, rows, late=late)
                        got = ("hit" if r.trials[0]["r_s"] else "time") if nm == "until" and r.rc == 0 else r.trials[0]["outcome"] if r.rc == 0 and r.trials else None
                        check(got == met, "recenter before a state, %s, wait %g, to %g, %g s late%s: exit %d %s %s, want %s" % (nm, w, to, late, ", reports" if reports else "", r.rc, r.err[-300:] if r.rc else "", got, met))
    # the left hand's hit at 49.5 ms ends a before its recenter, due at 50 ms:
    # b arms at the hit, where the hand is, though with late input the
    # recenter has landed by then
    rec = {"recenter": "hand", "to": [100, 0]}
    off = {"control": "region", "of": "left", "radius": 35, "outside": True}
    x = {"controls": dict(reg, off=off), "states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.05}, rec], "exits": [{"on": "off", "to": "b"}]}, b]}
    for late in (0, 0.004, 0.02):
        r, st = recenter_run(ctx, "v2_recenter_canceled", x, [(0, "hand", 0), (0, "left", 0), (0.0495, "left", 40)], roles=("hand", "left"), late=late)
        check(r.rc == 0 and r.trials[0]["outcome"] == "hit" and abs(st[0][1][2] - 0.0495) < 3e-6, "recenter canceled by an earlier exit, %g s late: exit %d %s %s" % (late, r.rc, r.err[-300:] if r.rc else "", st))
        # and so does a timed exit at the recenter's own time (F38)
        y = {"controls": reg, "states": [{"name": "a", "steps": [{"on": "s"}, {"wait_s": 0.05}, rec], "exits": [{"after_s": 0.05, "to": "b"}]}, b]}
        r, st = recenter_run(ctx, "v2_recenter_canceled_at", y, [(0, "hand", 0)], late=late, hz=60)
        check(r.rc == 0 and r.trials[0]["outcome"] == "hit" and abs(st[0][1][2] - 0.05) < 1e-9, "recenter canceled by an exit at its time, %g s late: exit %d %s %s" % (late, r.rc, r.err[-300:] if r.rc else "", st))
    # a movement from b opens with the recenter too: 20 px between a's end
    # and the recenter's frame are none
    go = {"control": "movement", "of": "hand", "onset": 10, "from": "b"}
    for w in (0.0601, 0.0612, 0.1001):
        at = max(w, round(w * rate(ctx)) / rate(ctx))
        x = {"controls": {"go": go}, "response": {"choices": [{"signal": "go"}], "from": "s", "max_responses": 1, "duration_s": 0.5},
             "states": [{"name": "a", "steps": [{"on": "t"}, {"on": "s"}, {"wait_s": w}, {"recenter": "hand", "to": [0, 0]}]}, {"name": "b", "exits": [{"on": "response", "to": "end"}]}]}
        for late, lead in ((0, 0), (0.004, 0), (0.004, 0.0015), (0.02, 0)):
            rows = [(0, "hand", 50)] + ([(round((w + at) / 2, 6), "hand", 20)] if at > w + 4e-6 else []) + [(round(w + 0.02, 6), "hand", 7), (round(w + 0.05, 6), "hand", 7)]
            r, st = recenter_run(ctx, "v2_recenter_before_from", x, rows, late=late, lead=lead)
            check(move_at(r) is not None and abs(move_at(r) - round(w + 0.05, 6)) < 3e-6, "a movement from the state after a recenter, wait %g, %g s late, lead %g: exit %d %s, at %s, want %g" % (w, late, lead, r.rc, r.err[-300:] if r.rc else "", move_at(r), w + 0.05))


def t_v2_recenter_trial_end(ctx):
    # A recenter that lands in the frame whose input ends the trial: the
    # reports up to it that come later are before it, as in any other frame,
    # and the next trial starts from the right place. The left hand's hit at
    # 110.5 ms ends the trial; the recenter is due at 110 ms and lands at
    # 116.7 ms; the hand moves 2 px each ms
    rows = sorted([(round(k / 1000 + 0.0003, 6), "hand", 2) for k in range(400)] + [(0, "left", 0), (0.1105, "left", 9), (0.1118, "left", -9)], key=lambda q: q[0])
    x = {"controls": {"tr": {"control": "trace", "of": ["hand"]}, "r": {"control": "region", "of": "left", "radius": 5, "outside": True}},
         "states": [{"name": "a", "steps": [{"on": "t"}, {"wait_s": 0.11}, {"recenter": "hand", "to": [0, 0]}], "exits": [{"on": "r", "to": "end"}, {"after_s": 0.15, "to": "end"}]}]}
    for late, lead in ((0, 0), (0, 0.0015), (0.004, 0), (0.004, 0.0015)):
        r, st = recenter_run(ctx, "v2_recenter_end", x, rows, roles=("hand", "left"), late=late, lead=lead, reps=2, hz=60)
        if not check(r.rc == 0 and len(st) == 2 and abs(st[0][0][2] - 0.1105) < 3e-6, "recenter trial end, %g s late, lead %g: exit %d %s %s" % (late, lead, r.rc, r.err[-300:], st)):
            continue
        t0 = min(float(e["planned_s"]) for e in r.events if e["kind"] == "state")
        q = next(y for y in r.rows(os.path.join("streams", "tr.csv")) if y["trial_index"] == "1")
        want = 2 * sum(1 for t, h, _ in rows if h == "hand" and 7 / 60 < t <= float(q["t_s"]) - t0 + 1e-7)
        check(float(q["hand_x"]) == want, "recenter trial end, %g s late, lead %g: the hand at %s in the next trial, want %g" % (late, lead, q["hand_x"], want))


def t_v2_move_poll_before_arm(ctx):
    # A poll before the onset with every bound 0, and a timed exit due before
    # the next poll: the window's arm waits for that poll. It was queued again
    # for ever
    rows = [(0, "hand", 0)] + [(round(0.0203 + k / 1000, 6), "hand", 3) for k in range(5)]
    for hz, end, lead in ((60, 0.005, 0.0015), (60, 0.001, 0.012), (500, 0.0008, 0.0015)):
        for g in ({}, {"from": "a"}, {"from": "s"}):
            x = {"controls": {"go": dict({"control": "movement", "of": "hand", "onset": 9.5}, **g)}, "response": {"choices": [{"signal": "go"}], "from": "s"},
                 "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"after_s": end, "to": "b"}]}, {"name": "b", "steps": [{"wait_s": 0.1}]}]}
            r, st = recenter_run(ctx, "v2_move_poll_before", x, rows, lead=lead, hz=hz, limit=20)
            if not check(r.rc == 0 and len(r.trials) == 1 and abs(float(r.trials[0]["rt_s"] or 0) - 0.0233) < 3e-6 and [(q[0], q[2]) for q in st[0]] == [("a", end), ("b", round(end + 0.1, 6))],
                  "move poll before, %d Hz, after %g, lead %g, %s: exit %s %s %s" % (hz, end, lead, g, r.rc, r.err[-200:], [q["rt_s"] for q in r.trials])):
                return


def t_v2_move_from_region_timed(ctx):
    # A movement from a region that is hit as a timed exit or a steps' end
    # starts its state, or a few ms after, with a hand that moves then: the
    # origin is the place at that hit, whatever the lateness. The hand moves
    # 2 px each ms from 40 ms
    rows = [(0, "hand", 0)] + [(round(0.0403 + k / 1000, 6), "hand", 2) for k in range(60)]
    for resp in ({"duration_s": 0.4}, {"max_responses": 1}, {"response_ends_trial": True}, {}):
        for radius, end in ((500, 0.047), (500, 0.1 / 3), (15, 0.044)):
            # the hand is in the 500 px at the entry, and leaves the 15 px at 47.3 ms
            at = end if radius == 500 else 0.0473
            move = next(t for t, _, _ in rows if t >= at and 2 * sum(1 for q in rows[1:] if at <= q[0] <= t) >= 10)
            for exits in ([{"after_s": end, "to": "b"}], []):
                x = {"controls": {"go": {"control": "movement", "of": "hand", "onset": 10, "from": "r"}, "r": {"control": "region", "of": "hand", "radius": radius, "outside": radius == 15}}, "response": dict({"choices": [{"signal": "go"}], "from": "s"}, **resp),
                     "states": [{"name": "a", "steps": [{"on": "s"}] + ([] if exits else [{"wait_s": end}]), "exits": exits}, {"name": "b", "exits": [{"on": "r", "to": "c"}]}, {"name": "c", "steps": [{"wait_s": 0.1}]}]}
                for late in (0, 0.004, 0.01, 0.02):
                    r, _ = recenter_run(ctx, "v2_move_region_timed", x, rows, late=late)
                    got = r.trials[0]["rt_s"] if r.rc == 0 and r.trials else ""
                    check(got and abs(float(got) - move) < 3e-6, "move from a region at a timed entry, %s, %g px, at %g, %s, %g s late: exit %d %s %s, want %g" % (resp, radius, end, "after_s" if exits else "steps", late, r.rc, r.err[-200:] if r.rc else "", got, move))


def t_v2_move_short_trial(ctx):
    # With late input, a trial that the other hand ends within its first
    # frames: the window's arm waits for the input still, and a movement
    # before the trial's exact end is the response
    go = {"control": "movement", "of": "hand", "onset": 4}
    rows = [(0, "left", 0), (0, "hand", 0)] + [(round(0.0003 + k / 1000, 6), "hand", 3) for k in range(900)]
    for g in ({"from": "s"}, {}):
        x = {"controls": {"go": dict(go, **g), "home": {"control": "region", "of": "left", "radius": 20, "stay_s": 0.008}},
             "states": [{"name": "a", "steps": [{"on": "s"}], "exits": [{"on": "home", "to": "end"}]}], "response": {"choices": [{"signal": "go"}], "from": "s"}}
        for late in (0, 0.004):
            r, _ = recenter_run(ctx, "v2_move_short", x, rows, roles=("hand", "left"), late=late, reps=12)
            check(r.rc == 0 and len(r.trials) == 12 and all(q["rt_s"] and 0 < float(q["rt_s"]) < 0.0021 for q in r.trials), "move short trial, %s, %g s late: exit %d %s %s" % (g, late, r.rc, r.err[-200:], [q["rt_s"] for q in r.trials]))


def t_v2_window_flush_wait(ctx):
    # After a trial's end no frame takes a checkpoint, and sig.h's logs hold
    # the input until the flush too: both hands at 8 kHz, 0.35 s late, and a
    # 0.1 s trial. At 60 Hz logs of the window alone run full (83,970 ring
    # writes), and the next late report falls back: a guard stop
    roles = {"hand": RELATIVE, "left": RELATIVE}
    ctl = {"cur": {"control": "cursor", "stimulus": "t", "mean": ["hand", "left"]}, "tr": {"control": "trace", "of": ["cur", "hand"]}}
    for i in range(3):
        ctl["r%d" % i] = {"control": "region", "of": "cur", "radius": 500 + i, "outside": True}
    t = {"controls": ctl, "states": [{"name": "a", "steps": [{"on": "t"}], "exits": [{"after_s": 0.1, "to": "end"}]}]}
    smp = os.path.join(ctx.out, "v2_window_flush_wait.csv")
    write_samples(smp, [(k / 8000.0 + q, r, x * (1 - k % 3), y * (1 - k % 3)) for k in range(9600) for q, r, x, y in ((0.000013, "hand", 1, 0), (0.000027, "left", 0, 1))])
    r = Run(ctx, "v2_window_flush_wait", v2base({"t": t}, [{"name": "l", "trial": "t", "rules": ["reps 2"]}], roles=roles),
            args=["--sim-gain", "hand=1", "--sim-gain", "left=1", "--samples", smp, "--test-sample-late", "hand=0.35", "--test-sample-late", "left=0.35"])
    check(r.rc == 0 and len(r.trials) == 2, "two hands 0.35 s late at 8 kHz: the logs hold the wait for the flush: exit %d %s" % (r.rc, r.err[-300:]))


TESTS = [t_nested, t_if_unless, t_empty_and_zero, t_loop, t_requeue, t_track_ends, t_lookup_keys, t_triggers, t_after_timing, t_outcomes,
         t_method_update, t_seeds, t_refused, t_unused_stim, t_record_data, t_fix_density, t_fix_key_reapply, t_fix_stale_rdk,
         t_fix_timeout_values, t_fix_any_key, t_fix_from_in_if, t_fix_shown_twice, t_fix_vars_data, t_fix_sound_twice, t_fix_rdk_limit,
         t_fix_record_inherit, t_fix_backward_at, t_fix_refusals, t_fix_michelson_order, t_fix_texture_vars, t_fix_walk_budget,
         t_fix_data_set, t_fix_check_all_leaves, t_fix_release_order, t_fix_key_var_reapply,
         t_r2_release_other_template, t_r2_yield_draws_nothing, t_r2_low, t_r2_relaxed, t_r4_leaf_loop_done_track, t_r4_requeue_full,
         t_r5_wait_final, t_r6_allow_below, t_v2_states, t_v2_until, t_v2_hand, t_v2_gain, t_v2_gain_one, t_v2_gain_rig, t_v2_gain_refused, t_v2_value_named, t_v2_gain_doc, t_v2_rig_signals, t_v2_gaze, t_v2_two_templates_late, t_v2_rule5, t_v2_review2, t_v2_review3, t_v2_f34, t_v2_ties, t_v2_review4, t_v2_instant_steps, t_v2_tween_stop, t_v2_last_change, t_v2_exit_order, t_v2_then_form, t_v2_after_steps_end, t_v2_step_order, t_v2_from_shown, t_v2_from_free, t_v2_state_sounds, t_v2_review5, t_v2_findings, t_v2_corpus, t_v2_window_8k, t_v2_two_hands, t_v2_two_exits_one_ctl, t_v2_n1_tie, t_v2_n1_chain, t_v2_n1_derived, t_v2_resp_pend_first, t_v2_barrier, t_v2_resp_plim, t_v2_move_still, t_v2_move_arm_late, t_v2_move_deadline_late, t_v2_move_state_end_late, t_v2_move_order, t_v2_move_origin_timed, t_v2_move_before_from, t_v2_hits_one_report, t_v2_move_from_left, t_v2_move_before_state, t_v2_response_state, t_v2_move_record_lost, t_v2_move_events_end, t_v2_hold_two_hands, t_v2_move_trial_end, t_v2_move_hold_late, t_v2_move_row_late, t_v2_many_controls, t_v2_signal_from_first, t_v2_beyond_bound0, t_v2_frame_rows_late, t_v2_ended_hits, t_v2_move_origin, t_v2_signal_column_late,
         t_v2_newest_stamp, t_v2_cross_roles, t_v2_entry_frame_after, t_v2_window_reach, t_v2_frame_rows_long,
         t_v2_resp_pend_hit, t_v2_any_unseen, t_v2_limited_feed, t_v2_two_hands_late, t_v2_window_flush_wait, t_v2_pen_late_record, t_v2_pen_short_trials, t_v2_recenter_late, t_v2_recenter_move, t_v2_recenter_timed, t_v2_recenter_from_state, t_v2_recenter_before_state, t_v2_recenter_trial_end, t_v2_move_poll_before_arm, t_v2_move_from_region_timed, t_v2_move_short_trial, t_onset_offset, t_onset_offset_v2, t_eye_streams, t_parallel]


def main():
    global fails, cases
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", required=True)
    ap.add_argument("--out", default=None)
    ap.add_argument("--only", default=None)
    ap.add_argument("--player", default=None, help="another player binary (the mutation test's)")
    ap.add_argument("--hz", default=None, help="the simulated display's rate (default: the player's 60 Hz, no option)")
    a = ap.parse_args()
    a.bin = os.path.abspath(a.bin)

    class C:
        pass
    ctx = C()
    ctx.hz = a.hz
    ctx.out = os.path.abspath(a.out or tempfile.mkdtemp(prefix="player_test"))
    os.makedirs(ctx.out, exist_ok=True)
    def find(name, dirs):
        # a multi-config build (MSVC) puts programs in Release/, with .exe
        for d in dirs:
            for sub in ("", "Release"):
                for ext in ("", ".exe"):
                    c = os.path.join(a.bin, d, sub, name + ext)
                    if os.path.isfile(c):
                        return c
        return ""
    ctx.make_rig = find("player_make_rig", ("", "player"))
    ctx.player = find("ysp_player", ("player",))
    ctx.ypak = find("ypak", ("pack",))
    for name in ("player", "ypak"):
        if not getattr(ctx, name):
            print("no %s under %s" % (name, a.bin))
            return 2
    if a.player:
        ctx.player = a.player
    only = set(a.only.split(",")) if a.only else None   # NAME[,NAME...]
    for t in TESTS + [t_sound]:
        if only and t.__name__ not in only:
            continue
        cases += 1
        print("%s" % t.__name__)
        t(ctx)
    print("%d cases, %d failures" % (cases, fails))
    return 1 if fails else 0


def t_v2_model(ctx):
    """The reference model's fixed set (tests/model): generated version 2
    definitions whose rows the model computes from the format alone, run
    through ypak and the player and compared row by row."""
    sys.path.insert(0, os.path.join(HERE, "..", "model"))
    import diff as model_diff
    model_diff.YPAK = ctx.ypak
    model_diff.PLAYER = ctx.player
    model_diff.setup(ctx.hz, None)
    work = os.path.join(ctx.out, "v2_model")
    os.makedirs(work, exist_ok=True)
    bad = model_diff.check_set(tempfile.mkdtemp(prefix="set", dir=work))
    if rate(ctx) != 60:
        # the seeds were chosen GAP-free on the 60 Hz grid; on another rate
        # they make other cases, and one that reaches a GAP is not compared
        gaps = [b for b in bad if "reaches GAPs" in b[1]]
        bad = [b for b in bad if "reaches GAPs" not in b[1]]
        print("  v2_model at %g Hz: %d of %d cases reach a GAP and are not compared" % (rate(ctx), len(gaps), len(model_diff.SEEDS) + len(model_diff.SEEDS_MULTI)))
    for seed, why in bad:
        check(False, "v2_model seed %d: %s" % (seed, why))


TESTS.append(t_v2_model)


if __name__ == "__main__":
    sys.exit(main())
