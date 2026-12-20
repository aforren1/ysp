"""Write the type stubs of the Python bindings: bindings/python/<dist>/ysp-stubs/<m>.pyi.

    python tools/gen_stubs.py ysp.eye           # write
    python tools/gen_stubs.py --check ysp.eye   # exit 1 with a diff when stale

Run it with the interpreter that has the binding installed: it imports the
built module. Its inputs are the module and the package's <m>.pyi.in, which
holds only the types (docs/bindings.md, "Type stubs"). The package of ysp.<m>
is bindings/python/ysp_<m>, except for a distribution of several modules
(ysp-vis: ysp.screen, ysp.gfx, ysp.video), listed in DISTS.

- "# @generated" in the template becomes the module's enum classes (every
  enum.IntEnum and IntFlag, members and values as the module has them, so as
  the C table has them, and the classmethod user(n) of a class with a
  caller-reserved range, which needs "from typing_extensions import Self" in
  the template) and its int, float and str constants. A constant
  the template annotates itself (a path known only at run time) is left
  to the template.
- A template class whose module class is a structseq lists its fields with
  their types; the stub gets a final tuple subclass with one read-only
  property per field, in the module's order, and __match_args__. Fields
  past the tuple's items (n_sequence_fields) are properties only, listed
  last in the template. A field
  named as a tuple method (index, count) gets "# type: ignore[override]",
  and a NamedTuple's field so named "# type: ignore[assignment]".
- Each class, function, method and property gets the module's docstring.
- "from ysp.<m> import X as X" re-exports a class another module defines
  (ysp.video's errors are ysp.screen's). An exception's "name: type" lines
  are attributes set when it is raised, so they are not in the class; so
  are a types.SimpleNamespace subclass's (set when it is made).

It fails when a public name is in the module and not in the stub or the
reverse, when a structseq's fields differ from the module's, and when the
module's __version__ differs from pyproject.toml's (a stale install). The
output depends only on these inputs, so CI regenerates it and diffs.
"""
import argparse
import ast
import difflib
import enum
import importlib
import os
import re
import sys
import types

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARK = "# @generated"
TUPLE_NAMES = sorted(n for n in vars(tuple) if not n.startswith("_"))


class StubError(Exception):
    pass


# ysp.<m> whose package is not bindings/python/ysp_<m>
DISTS = {"screen": "ysp_vis", "gfx": "ysp_vis", "video": "ysp_vis"}


def paths(modname):
    pkg, _, leaf = modname.partition(".")
    if pkg != "ysp" or not leaf or "." in leaf:
        raise StubError("%s: expected ysp.<name>" % modname)
    d = os.path.join(ROOT, "bindings", "python", DISTS.get(leaf, "ysp_" + leaf))
    # PEP 561's stub-only directory: each wheel owns its own file there, and
    # no shared ysp/py.typed is needed (docs/bindings.md, "Type stubs")
    return d, os.path.join(d, leaf + ".pyi.in"), os.path.join(d, "ysp-stubs", leaf + ".pyi")


def doc_node(text):
    return ast.Expr(ast.Constant(text.strip()))


def runtime_doc(obj):
    d = getattr(obj, "__doc__", None)
    return d if isinstance(d, str) and d.strip() else None


def public(name):
    return not name.startswith("_") or name == "__version__"


def enum_block(mod, own=()):
    """The enum classes and constants, in the module's order; not the names
    in own (the template's)."""
    out = []
    for name, v in vars(mod).items():
        if not public(name) or name == "__version__" or name in own:
            continue
        if isinstance(v, type) and issubclass(v, enum.Enum):
            base = "enum.IntFlag" if issubclass(v, enum.IntFlag) else "enum.IntEnum"
            if not issubclass(v, (enum.IntFlag, enum.IntEnum)):
                raise StubError("%s: an enum, not IntEnum or IntFlag" % name)
            out.append("class %s(%s):" % (name, base))
            d = runtime_doc(v)
            if d:
                out.append("    %r" % d)
            for m in v.__members__.values():
                out.append("    %s = %d" % (m.name, int(m)))
            # a caller-reserved range (bindings/share/ysp_enum_py.h): its
            # values without a member come from user(n)
            if "user" in vars(v):
                out.append("    @classmethod")
                out.append("    def user(cls, n: int) -> Self:")
                d = runtime_doc(getattr(v, "user"))
                out.append("        %r" % d if d else "        ...")
            out.append("")
        elif type(v) in (int, float, str):
            out.append("%s: Final = %r" % (name, v))
    return "\n".join(out) + "\n"


def expand_structseq(node, rt):
    """class X(structseq): f: T ... -> a final tuple subclass of properties."""
    fields = []
    for st in node.body:
        if isinstance(st, ast.AnnAssign) and isinstance(st.target, ast.Name):
            fields.append((st.target.id, st.annotation))
        elif not (isinstance(st, ast.Expr) and isinstance(st.value, ast.Constant)):
            raise StubError("%s: a structseq lists only 'field: type'" % node.name)
    names = [f[0] for f in fields]
    # the tuple's items, then the fields that are attributes only (a field
    # added in a fourth-number release, so that unpacking keeps working)
    order = list(rt.__match_args__)
    extra = names[len(order):]
    if (names[:len(order)] != order or rt.n_fields != len(names) or
            any(not hasattr(rt, n) or n in TUPLE_NAMES for n in extra)):
        raise StubError("%s: fields %s in the template, %s in the module (%d fields)" % (
            node.name, names, order, rt.n_fields))
    tup = ast.Subscript(ast.Name("tuple"), ast.Tuple([a for _, a in fields[:len(order)]]))
    body = []
    d = runtime_doc(rt)
    if d:
        body.append(doc_node(d))
    body.append(ast.AnnAssign(ast.Name("__match_args__"), ast.Name("Final"),
                              ast.Tuple([ast.Constant(n) for n in order]), simple=1))
    for n, ann in fields:
        fd = runtime_doc(getattr(rt, n))
        fbody = [doc_node(fd)] if fd else [ast.Expr(ast.Constant(...))]
        args = ast.arguments(posonlyargs=[], args=[ast.arg("self")], kwonlyargs=[], kw_defaults=[], defaults=[])
        body.append(ast.FunctionDef(name=n, args=args, body=fbody, decorator_list=[ast.Name("property")],
                                    returns=ann))
    return ast.ClassDef(name=node.name, bases=[ast.Subscript(ast.Name("structseq"), ast.Name("Any")), tup],
                        keywords=[], body=body, decorator_list=[ast.Name("final")])


def with_doc(body, d):
    rest = [s for s in body if not (isinstance(s, ast.Expr) and isinstance(s.value, ast.Constant))]
    if d:
        return [doc_node(d)] + rest
    return rest or [ast.Expr(ast.Constant(...))]


def build(modname):
    pkgdir, tpl_path, out_path = paths(modname)
    mod = importlib.import_module(modname)
    with open(os.path.join(pkgdir, "pyproject.toml"), encoding="utf-8") as f:
        want = re.search(r'^version\s*=\s*"([^"]+)"', f.read(), re.M).group(1)
    have = getattr(mod, "__version__", None)
    if have != want:
        raise StubError("%s %s is installed, pyproject.toml has %s: build and install it first" % (modname, have, want))
    with open(tpl_path, encoding="utf-8") as f:
        tpl = f.read()
    if tpl.count(MARK + "\n") != 1:
        raise StubError("%s: one line '%s'" % (tpl_path, MARK))
    own = {n.target.id for n in ast.parse(tpl).body if isinstance(n, ast.AnnAssign) and isinstance(n.target, ast.Name)}
    block = enum_block(mod, own)
    if "-> Self:" in block and not re.search(r"^from typing_extensions import .*\bSelf\b", tpl, re.M):
        raise StubError("%s: an enum has user(n); import Self from typing_extensions" % tpl_path)
    tree = ast.parse(tpl.replace(MARK + "\n", block))
    errors = []
    body = []
    for node in tree.body:
        if isinstance(node, ast.ClassDef) and public(node.name):
            rt = getattr(mod, node.name, None)
            if rt is None:
                errors.append("class %s: not in the module" % node.name)
            elif isinstance(rt, type) and issubclass(rt, tuple) and hasattr(rt, "n_fields"):
                node = expand_structseq(node, rt)
            elif not issubclass(rt, enum.Enum):
                have = {n for n in vars(rt) if not n.startswith("_")}
                stub = set()
                # an exception's 'name: type' lines are set on the instance
                # when it is raised, and a types.SimpleNamespace subclass's
                # (ysp.aep.Snapshot) when it is made: not in the class
                exc = issubclass(rt, (BaseException, types.SimpleNamespace))
                for st in node.body:
                    # a NamedTuple's fields: 'name: type' in the template
                    if isinstance(st, ast.AnnAssign) and isinstance(st.target, ast.Name) and not exc:
                        stub.add(st.target.id)
                    if isinstance(st, ast.FunctionDef):
                        stub.add(st.name)
                        if not st.name.startswith("_"):
                            st.body = with_doc(st.body, runtime_doc(vars(rt).get(st.name)))
                errors += ["%s.%s: in the module, not in the stub" % (node.name, n) for n in sorted(have - stub)]
                errors += ["%s.%s: in the stub, not in the module" % (node.name, n)
                           for n in sorted(stub - have) if not n.startswith("_")]
                node.body = with_doc(node.body, runtime_doc(rt) if "__doc__" in vars(rt) else None)
        elif isinstance(node, ast.FunctionDef) and public(node.name):
            node.body = with_doc(node.body, runtime_doc(getattr(mod, node.name, None)))
        body.append(node)
    tree.body = body
    stub_names = set()
    for node in body:
        if isinstance(node, (ast.ClassDef, ast.FunctionDef)):
            stub_names.add(node.name)
        elif isinstance(node, ast.ImportFrom):
            # 'from m import X as X': the stub re-exports another module's class
            stub_names.update(a.name for a in node.names if a.asname == a.name)
        elif isinstance(node, ast.AnnAssign) and isinstance(node.target, ast.Name):
            stub_names.add(node.target.id)
    stub_names = {n for n in stub_names if public(n)}
    have = {n for n in vars(mod) if public(n)}
    errors += ["%s: in the module, not in the stub" % n for n in sorted(have - stub_names)]
    errors += ["%s: in the stub, not in the module" % n for n in sorted(stub_names - have)]
    if errors:
        raise StubError("%s:\n  %s" % (modname, "\n  ".join(errors)))
    ast.fix_missing_locations(tree)
    src = ast.unparse(tree)
    # a blank line before each top-level class and def, for the reader
    src = re.sub(r"\n(?=(@|class |def ))", "\n\n", src)
    # a structseq field named as a tuple method (Record.index) replaces it
    src = re.sub(r"(\n    @property\n    def (?:%s)\(self\) -> [^\n]*:)(?=\n)" % "|".join(TUPLE_NAMES),
                 r"\1  # type: ignore[override]", src)
    # and a NamedTuple field so named (ysp.trials.TrialInfo.index) likewise
    src = re.sub(r"\nclass \w+\(NamedTuple\):\n(?:    [^\n]*\n)+",
                 lambda m: re.sub(r"(\n    (?:%s): [^\n]*)(?=\n)" % "|".join(TUPLE_NAMES),
                                  r"\1  # type: ignore[assignment]", m.group(0)), src)
    head = ("# Generated by tools/gen_stubs.py from %s and the built %s %s. Do not edit:\n"
            "# change the template or the C tables, then run the tool.\n"
            % (os.path.basename(tpl_path), modname, want))
    return out_path, head + src + "\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--check", action="store_true", help="fail with a diff when a stub is stale")
    ap.add_argument("modules", nargs="+", help="ysp.<name>")
    a = ap.parse_args()
    stale = 0
    for m in a.modules:
        try:
            out_path, text = build(m)
        except StubError as e:
            print("gen_stubs: %s" % e, file=sys.stderr)
            return 2
        old = None
        if os.path.exists(out_path):
            with open(out_path, encoding="utf-8", newline="") as f:
                old = f.read()
        if a.check:
            if old != text:
                sys.stdout.writelines(difflib.unified_diff((old or "").splitlines(True), text.splitlines(True),
                                                           out_path + " (committed)", out_path + " (generated)"))
                stale = 1
            continue
        if old != text:
            with open(out_path, "w", encoding="utf-8", newline="\n") as f:
                f.write(text)
            print("wrote", os.path.relpath(out_path, ROOT))
    return stale


if __name__ == "__main__":
    sys.exit(main())
