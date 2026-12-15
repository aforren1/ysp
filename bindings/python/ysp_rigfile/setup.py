import os
import sys
from setuptools import setup, Extension

HERE = os.path.abspath(os.path.dirname(__file__))
REPO_ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))

# The headers live in include/ under the repository root, and that copy wins in
# a development tree, so a stale staged copy cannot shadow it. An isolated build
# (an sdist, cibuildwheel) sees only this directory and gets them staged in
# include/ysp/ next to this file: ysp/rigfile.h and the headers it includes
# (device.h, json.h, rt.h, input.h, box.h, serial.h), and eye.h and dpx.h,
# whose declarations its desc() for eye and dpx roles needs (nothing of them
# is linked). The enum tables (bindings/share/: ysp_enum.h, ysp_enum_py.h,
# ysp_input_enums.h, ysp_box_enums.h) follow the same rule, staged in
# include/share/.
if os.path.exists(os.path.join(REPO_ROOT, "include", "ysp", "rigfile.h")):
    INCLUDE_DIRS = [os.path.join(REPO_ROOT, "include"), os.path.join(REPO_ROOT, "bindings", "share")]
else:
    INCLUDE_DIRS = [os.path.join(HERE, "include"), os.path.join(HERE, "include", "share")]

extra_compile_args = []
extra_link_args = []
libraries = []
if sys.platform == "win32":
    # ysp/serial.h lists ports with SetupAPI and the registry; a #pragma
    # reaches MSVC only, so name them for MinGW too.
    libraries += ["setupapi", "advapi32"]
else:
    # ysp/device.h, compiled in with ysp/rigfile.h, has threads
    extra_compile_args.append("-pthread")
    extra_link_args.append("-pthread")

PY_LIMITED = 0x030B0000

# Under the 3.11 Limited API, Py_INCREF() and Py_XDECREF() take PyObject*
# with no cast. GCC 14 refuses another pointer type; GCC 12 and Clang only
# warn. Make each of them refuse it, so a local build fails as CI does.
if sys.platform != "win32":
    extra_compile_args.append("-Werror=incompatible-pointer-types")

# Dotted name: built as ysp/rigfile.abi3.so. `ysp` is a PEP 420 namespace (no
# __init__.py), shared with the other ysp-* distributions.
ext = Extension(
    name="ysp.rigfile",
    sources=["ysp_rigfile_ext.c"],
    include_dirs=INCLUDE_DIRS,
    define_macros=[("Py_LIMITED_API", hex(PY_LIMITED))],
    py_limited_api=True,
    libraries=libraries,
    extra_compile_args=extra_compile_args,
    extra_link_args=extra_link_args,
)

# Metadata lives in pyproject.toml only; this call carries the extension, the
# stub and the abi3 wheel tag. The stub goes to ysp-stubs/, PEP 561's
# stub-only layout (tools/gen_stubs.py; docs/bindings.md, "Type stubs").
setup(
    ext_modules=[ext],
    packages=["ysp-stubs"],
    package_data={"ysp-stubs": ["rigfile.pyi"]},
    options={"bdist_wheel": {"py_limited_api": "cp311"}},
)
