import os
import sys
from setuptools import setup, Extension

HERE = os.path.abspath(os.path.dirname(__file__))
REPO_ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))

# ysp/serial.h lives in include/ under the repo root; that copy always wins in a dev tree so a
# stale staged copy cannot shadow it. Isolated builds (sdist / cibuildwheel see
# only this directory) get the header staged in include/ysp/ next to this file by CI.
# ysp/serial.h includes ysp/rt.h, and the two headers are always staged together.
# The enum tables' helpers (bindings/share/: ysp_enum.h, ysp_enum_py.h, ysp_buf_py.h,
# ysp_rt_enums.h) follow the same rule, staged in include/share/;
# ysp_serial_bind.h (this module's tables, which the MEX file reads too) sits next
# to this file.
if os.path.exists(os.path.join(REPO_ROOT, "include", "ysp", "serial.h")):
    INCLUDE_DIRS = [os.path.join(REPO_ROOT, "include"), os.path.join(REPO_ROOT, "bindings", "share"), HERE]
else:
    INCLUDE_DIRS = [os.path.join(HERE, "include"), os.path.join(HERE, "include", "share"), HERE]

extra_compile_args = []
extra_link_args = []
libraries = []
if sys.platform == "win32":
    # Port enumeration uses SetupAPI and the registry. MSVC picks both up from
    # a #pragma comment in the implementation; naming them here also covers a
    # MinGW build, which has no such pragma.
    libraries += ["setupapi", "advapi32"]
else:
    # The async-pulse worker uses pthreads on Linux/macOS.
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

# Dotted name: the extension is built as ysp/serial.abi3.so. There is no
# ysp/__init__.py anywhere, so `ysp` is a PEP 420 implicit namespace package and
# ysp-parallel and ysp-serial can be installed together or separately.
ext = Extension(
    name="ysp.serial",
    sources=["ysp_serial_ext.c"],
    include_dirs=INCLUDE_DIRS,  # for "ysp/serial.h", the "ysp/rt.h" it includes, and the tables
    define_macros=[("Py_LIMITED_API", hex(PY_LIMITED))],
    py_limited_api=True,
    libraries=libraries,
    extra_compile_args=extra_compile_args,
    extra_link_args=extra_link_args,
)

# Metadata (name, version, description, readme, requires-python, license) lives
# in pyproject.toml only. setuptools >= 77 ignores a setup.py copy of a field
# pyproject.toml also declares, and warns about it, so two sources of truth here
# would silently drift. This call carries only what pyproject.toml cannot say:
# the C extension, the type stub (tools/gen_stubs.py; PEP 561's stub-only
# layout, docs/bindings.md "Type stubs") and the abi3 wheel tag.
setup(
    ext_modules=[ext],
    # `ysp` is a PEP 420 namespace: no __init__.py. The only package is the
    # stub-only ysp-stubs/, which also stops setuptools auto-discovery from
    # treating the ysp/ directory (kept for in-place builds) as a package.
    packages=["ysp-stubs"],
    package_data={"ysp-stubs": ["serial.pyi"]},
    # Build a cp311-abi3 wheel rather than a version-specific one.
    options={"bdist_wheel": {"py_limited_api": "cp311"}},
)
