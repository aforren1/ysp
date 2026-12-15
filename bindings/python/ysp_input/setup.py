import os
import sys
from setuptools import setup, Extension

HERE = os.path.abspath(os.path.dirname(__file__))
REPO_ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))

# ysp/input.h and the shared tables (bindings/share/) live under the
# repository root, and that copy wins in a development tree, so a stale
# staged copy cannot shadow it. An isolated build (an sdist, cibuildwheel)
# sees only this directory and gets them staged in include/ysp/ and
# include/share/ next to this file.
if os.path.exists(os.path.join(REPO_ROOT, "include", "ysp", "input.h")):
    INCLUDE_DIRS = [os.path.join(REPO_ROOT, "include"), os.path.join(REPO_ROOT, "bindings", "share")]
else:
    INCLUDE_DIRS = [os.path.join(HERE, "include"), os.path.join(HERE, "include", "share")]

PY_LIMITED = 0x030B0000

# Under the 3.11 Limited API, Py_INCREF() and Py_XDECREF() take PyObject*
# with no cast. GCC 14 refuses another pointer type; GCC 12 and Clang only
# warn. Make each of them refuse it, so a local build fails as CI does.
extra_compile_args = [] if sys.platform == "win32" else ["-Werror=incompatible-pointer-types"]

# Dotted name: built as ysp/input.abi3.so. `ysp` is a PEP 420 namespace (no
# __init__.py), shared with the other ysp-* distributions.
ext = Extension(
    name="ysp.input",
    sources=["ysp_input_ext.c"],
    include_dirs=INCLUDE_DIRS,
    define_macros=[("Py_LIMITED_API", hex(PY_LIMITED))],
    py_limited_api=True,
    extra_compile_args=extra_compile_args,
)

# Metadata lives in pyproject.toml only; this call carries the extension, the
# type stub (tools/gen_stubs.py, PEP 561's stub-only layout: docs/bindings.md,
# "Type stubs") and the abi3 wheel tag.
setup(
    ext_modules=[ext],
    packages=["ysp-stubs"],
    package_data={"ysp-stubs": ["input.pyi"]},
    options={"bdist_wheel": {"py_limited_api": "cp311"}},
)
