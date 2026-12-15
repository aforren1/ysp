import os
import sys
from setuptools import setup, Extension

HERE = os.path.abspath(os.path.dirname(__file__))
REPO_ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))

# ysp/aep.h lives in include/ under the repo root; that copy always wins in a dev tree so a
# stale staged copy cannot shadow it. Isolated builds (sdist / cibuildwheel see
# only this directory) get the header staged in include/ysp/ next to this file by CI. One
# directory serves both cases: the async layer makes ysp/aep.h include
# ysp/rt.h, and the two headers are always staged together. The enum tables
# of bindings/share/ follow the same rule, staged in include/share/.
if os.path.exists(os.path.join(REPO_ROOT, "include", "ysp", "aep.h")):
    INCLUDE_DIRS = [os.path.join(REPO_ROOT, "include"), os.path.join(REPO_ROOT, "bindings", "share")]
else:
    INCLUDE_DIRS = [os.path.join(HERE, "include"), os.path.join(HERE, "include", "share")]

extra_compile_args = []
extra_link_args = []
libraries = []
if sys.platform != "win32":
    # The async layer's pump thread uses pthreads on Linux/macOS, and the
    # library needs libm there.
    extra_compile_args.append("-pthread")
    extra_link_args.append("-pthread")
    libraries.append("m")

# YAEP_MAX_TRIALS caps desc.max_trials, so a session or a data set longer
# than 512 trials needs a build with a larger value:
# YSP_AEP_MAX_TRIALS=1024 pip install . The history and the matrices are
# allocated per handle from desc.max_trials, so the cap costs nothing until
# it is used.
max_trials_env = os.environ.get("YSP_AEP_MAX_TRIALS", "512").strip()
try:
    MAX_TRIALS = int(max_trials_env)
except ValueError:
    sys.exit(f"YSP_AEP_MAX_TRIALS must be an integer, not {max_trials_env!r}")
if not 16 <= MAX_TRIALS <= 65536:
    sys.exit(f"YSP_AEP_MAX_TRIALS must be in 16..65536, not {MAX_TRIALS}")

# Target the CPython 3.11+ stable ABI (Limited API): one .abi3.so works across
# Python versions. The macro must match Py_LIMITED_API in the C source.
PY_LIMITED = 0x030B0000

# Under the 3.11 Limited API, Py_INCREF() and Py_XDECREF() take PyObject*
# with no cast. GCC 14 refuses another pointer type; GCC 12 and Clang only
# warn. Make each of them refuse it, so a local build fails as CI does.
if sys.platform != "win32":
    extra_compile_args.append("-Werror=incompatible-pointer-types")

# Dotted name: the extension is built as ysp/aep.abi3.so. There is no
# ysp/__init__.py anywhere, so `ysp` is a PEP 420 implicit namespace package and
# ysp-aep installs next to the other ysp-* distributions without owning it.
ext = Extension(
    name="ysp.aep",
    sources=["ysp_aep_ext.c"],
    # "ysp/aep.h", the "ysp/rt.h" it includes, the shared enum tables and
    # ysp_aep_bind.h (this folder)
    include_dirs=INCLUDE_DIRS + [HERE],
    # YAEP_ASYNC compiles the async layer (and ysp/rt.h's pump) in; the binding
    # always ships it, because a Python trial loop is where it pays.
    define_macros=[("Py_LIMITED_API", hex(PY_LIMITED)), ("YAEP_ASYNC", "1"),
                   ("YAEP_MAX_TRIALS", str(MAX_TRIALS))],
    py_limited_api=True,
    libraries=libraries,
    extra_compile_args=extra_compile_args,
    extra_link_args=extra_link_args,
)

# Metadata (name, version, description, readme, requires-python, license) lives
# in pyproject.toml only. setuptools >= 77 ignores a setup.py copy of a field
# pyproject.toml also declares, and warns about it, so two sources of truth here
# would silently drift. This call carries only what pyproject.toml cannot say:
# the C extension, the type stub (tools/gen_stubs.py, PEP 561's stub-only
# layout: docs/bindings.md, "Type stubs") and the abi3 wheel tag.
setup(
    ext_modules=[ext],
    # `ysp` is a PEP 420 namespace: no __init__.py. The one package is the
    # stub folder; naming it also stops setuptools auto-discovery from
    # treating the ysp/ directory (kept for in-place builds) or tests/ as one.
    packages=["ysp-stubs"],
    package_data={"ysp-stubs": ["aep.pyi"]},
    # Build a cp311-abi3 wheel rather than a version-specific one.
    # build_ext decides whether to recompile by file dates alone, so an object
    # left in build/ from another YSP_AEP_MAX_TRIALS (or another header) would
    # be linked as is. One C file is cheap to compile; always compile it.
    options={"bdist_wheel": {"py_limited_api": "cp311"},
             "build_ext": {"force": True}},
)
