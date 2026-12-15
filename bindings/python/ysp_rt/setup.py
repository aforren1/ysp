import os
import sys
from setuptools import setup, Extension

HERE = os.path.abspath(os.path.dirname(__file__))
REPO_ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))

# ysp/rt.h lives in include/ under the repo root; that copy always wins in a dev tree so a
# stale staged copy cannot shadow it. Isolated builds (sdist / cibuildwheel see
# only this directory) get the header staged in include/ysp/ next to this file first.
# The shared enum tables (bindings/share/) likewise, staged in include/share/.
if os.path.exists(os.path.join(REPO_ROOT, "include", "ysp", "rt.h")):
    INCLUDE_DIRS = [os.path.join(REPO_ROOT, "include"), os.path.join(REPO_ROOT, "bindings", "share")]
else:
    INCLUDE_DIRS = [os.path.join(HERE, "include"), os.path.join(HERE, "include", "share")]

extra_compile_args = []
extra_link_args = []
if sys.platform != "win32":
    # The header's thread layer (worker, pump) is compiled in, though not bound.
    extra_compile_args.append("-pthread")
    extra_link_args.append("-pthread")

# Target the CPython 3.11+ stable ABI (Limited API): one .abi3.so works across
# Python versions. The macro must match Py_LIMITED_API in the C source.
PY_LIMITED = 0x030B0000

# Under the 3.11 Limited API, Py_INCREF() and Py_XDECREF() take PyObject*
# with no cast. GCC 14 refuses another pointer type; GCC 12 and Clang only
# warn. Make each of them refuse it, so a local build fails as CI does.
if sys.platform != "win32":
    extra_compile_args.append("-Werror=incompatible-pointer-types")

# Dotted name: the extension is built as ysp/rt.abi3.so. There is no
# ysp/__init__.py anywhere, so `ysp` is a PEP 420 implicit namespace package and
# the ysp-* distributions install together or separately.
ext = Extension(
    name="ysp.rt",
    sources=["ysp_rt_ext.c"],
    include_dirs=INCLUDE_DIRS,
    define_macros=[("Py_LIMITED_API", hex(PY_LIMITED))],
    py_limited_api=True,
    extra_compile_args=extra_compile_args,
    extra_link_args=extra_link_args,
)

# Metadata (name, version, description, readme, requires-python, license) lives
# in pyproject.toml only. setuptools >= 77 ignores a setup.py copy of a field
# pyproject.toml also declares, and warns about it, so two sources of truth here
# would silently drift. This call carries only what pyproject.toml cannot say:
# the C extension and the abi3 wheel tag.
setup(
    ext_modules=[ext],
    # `ysp` is a PEP 420 namespace: no __init__.py. The one package is the
    # type stub (tools/gen_stubs.py, PEP 561's stub-only layout:
    # docs/bindings.md, "Type stubs"); naming it also stops setuptools
    # auto-discovery from treating the ysp/ directory (kept for in-place
    # builds) as a package.
    packages=["ysp-stubs"],
    package_data={"ysp-stubs": ["rt.pyi"]},
    # Build a cp311-abi3 wheel rather than a version-specific one.
    options={"bdist_wheel": {"py_limited_api": "cp311"}},
)
