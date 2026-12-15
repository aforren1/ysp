import os
import sys
from setuptools import setup, Extension

HERE = os.path.abspath(os.path.dirname(__file__))
REPO_ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))

# The headers live in include/ under the repository root, and that copy wins in
# a development tree, so a stale staged copy cannot shadow it. An isolated build
# (an sdist, cibuildwheel) sees only this directory and gets them staged in
# include/ysp/ next to this file: ysp/device.h and the headers it includes
# (rt.h, input.h, box.h, serial.h), and parallel.h for the parallel-port
# transport (not on macOS).
HEADER_DIR = (os.path.join(REPO_ROOT, "include")
              if os.path.exists(os.path.join(REPO_ROOT, "include", "ysp", "device.h"))
              else os.path.join(HERE, "include"))

extra_compile_args = []
extra_link_args = []
libraries = []
if sys.platform == "win32":
    # ysp/serial.h lists ports with SetupAPI and the registry; a #pragma
    # reaches MSVC only, so name them for MinGW too.
    libraries += ["setupapi", "advapi32"]
else:
    # the reader thread, the trailing-edge worker, the binding's queue
    extra_compile_args.append("-pthread")
    extra_link_args.append("-pthread")

# The enum tables (bindings/share/: ysp_enum.h, ysp_enum_py.h,
# ysp_box_enums.h, ysp_input_enums.h) follow the same rule, staged in
# include/share/.
SHARE_DIR = (os.path.join(REPO_ROOT, "bindings", "share")
             if os.path.exists(os.path.join(REPO_ROOT, "include", "ysp", "device.h"))
             else os.path.join(HERE, "include", "share"))

PY_LIMITED = 0x030B0000

# Under the 3.11 Limited API, Py_INCREF() and Py_XDECREF() take PyObject*
# with no cast. GCC 14 refuses another pointer type; GCC 12 and Clang only
# warn. Make each of them refuse it, so a local build fails as CI does.
if sys.platform != "win32":
    extra_compile_args.append("-Werror=incompatible-pointer-types")

# Dotted name: built as ysp/device.abi3.so. `ysp` is a PEP 420 namespace (no
# __init__.py), shared with the other ysp-* distributions.
ext = Extension(
    name="ysp.device",
    sources=["ysp_device_ext.c"],
    include_dirs=[HEADER_DIR, SHARE_DIR, HERE],
    define_macros=[("Py_LIMITED_API", hex(PY_LIMITED))],
    py_limited_api=True,
    libraries=libraries,
    extra_compile_args=extra_compile_args,
    extra_link_args=extra_link_args,
)

# Metadata lives in pyproject.toml only; this call carries the extension, the
# type stub (tools/gen_stubs.py; PEP 561's stub-only layout, docs/bindings.md
# "Type stubs") and the abi3 wheel tag.
setup(
    ext_modules=[ext],
    packages=["ysp-stubs"],
    package_data={"ysp-stubs": ["device.pyi"]},
    options={"bdist_wheel": {"py_limited_api": "cp311"}},
)
