import os
import sys
from setuptools import setup, Extension

HERE = os.path.abspath(os.path.dirname(__file__))
REPO_ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))

# The headers live in include/ under the repository root, and that copy wins in
# a development tree, so a stale staged copy cannot shadow it. An isolated build
# (an sdist, cibuildwheel) sees only this directory and gets them staged next
# to this file: include/ysp/{dpx,rt,input}.h and include/adapt/dpx_fake.h, the
# fake libdpx that ysp.dpx.Sim runs on. The enum tables (bindings/share/:
# ysp_enum.h, ysp_enum_py.h, ysp_buf_py.h, ysp_input_enums.h) follow the same rule, staged
# in include/share/.
if os.path.exists(os.path.join(REPO_ROOT, "include", "ysp", "dpx.h")):
    HEADER_DIR = os.path.join(REPO_ROOT, "include")
    FAKE_DIR = os.path.join(REPO_ROOT, "tests", "adapt")
    SHARE_DIR = os.path.join(REPO_ROOT, "bindings", "share")
else:
    HEADER_DIR = os.path.join(HERE, "include")
    FAKE_DIR = os.path.join(HERE, "include", "adapt")
    SHARE_DIR = os.path.join(HERE, "include", "share")

extra_compile_args = []
extra_link_args = []
libraries = []
if sys.platform != "win32":
    # the reader thread and the binding's queue
    extra_compile_args.append("-pthread")
    extra_link_args.append("-pthread")
    if sys.platform.startswith("linux"):
        # libdpx is loaded at run time (dlopen); glibc before 2.34 keeps it in libdl
        libraries.append("dl")

PY_LIMITED = 0x030B0000

# Under the 3.11 Limited API, Py_INCREF() and Py_XDECREF() take PyObject*
# with no cast. GCC 14 refuses another pointer type; GCC 12 and Clang only
# warn. Make each of them refuse it, so a local build fails as CI does.
if sys.platform != "win32":
    extra_compile_args.append("-Werror=incompatible-pointer-types")

# Dotted name: built as ysp/dpx.abi3.so. `ysp` is a PEP 420 namespace (no
# __init__.py), shared with the other ysp-* distributions.
ext = Extension(
    name="ysp.dpx",
    sources=["ysp_dpx_ext.c"],
    include_dirs=[HEADER_DIR, FAKE_DIR, SHARE_DIR, HERE],
    define_macros=[("Py_LIMITED_API", hex(PY_LIMITED))],
    py_limited_api=True,
    libraries=libraries,
    extra_compile_args=extra_compile_args,
    extra_link_args=extra_link_args,
)

# Metadata lives in pyproject.toml only; this call carries the extension and
# the abi3 wheel tag.
setup(
    ext_modules=[ext],
    # The type stub goes to ysp-stubs/, PEP 561's stub-only layout
    # (tools/gen_stubs.py; docs/bindings.md, "Type stubs").
    packages=["ysp-stubs"],
    package_data={"ysp-stubs": ["dpx.pyi"]},
    options={"bdist_wheel": {"py_limited_api": "cp311"}},
)
