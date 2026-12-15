import os
import sys
from setuptools import setup, Extension

HERE = os.path.abspath(os.path.dirname(__file__))
REPO_ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))

# The headers live in include/ under the repository root, and that copy wins in
# a development tree, so a stale staged copy cannot shadow it. An isolated build
# (an sdist, cibuildwheel) sees only this directory and gets them staged in
# include/ next to this file: include/ysp/ with ysp/eye.h and the headers it
# includes (rt.h, input.h), and include/eye_fake_eyelink.h, the tests' fake
# libeyelink_core that the extension compiles in (Tracker(fake=True)).
# The enum tables of bindings/share/ follow the same rule, staged in
# include/share/.
if os.path.exists(os.path.join(REPO_ROOT, "include", "ysp", "eye.h")):
    INCLUDE_DIRS = [os.path.join(REPO_ROOT, "include"), os.path.join(REPO_ROOT, "tests", "adapt"),
                    os.path.join(REPO_ROOT, "bindings", "share")]
else:
    INCLUDE_DIRS = [os.path.join(HERE, "include"), os.path.join(HERE, "include", "share")]

extra_compile_args = []
extra_link_args = []
libraries = []
if sys.platform == "win32":
    # the Pupil sockets; the header's #pragma reaches MSVC only
    libraries += ["ws2_32"]
else:
    # the reader thread and the connect helper
    extra_compile_args.append("-pthread")
    extra_link_args.append("-pthread")
    if sys.platform.startswith("linux"):
        # dlopen for libeyelink_core; glibc before 2.34 (manylinux) has it in libdl
        libraries += ["dl"]

PY_LIMITED = 0x030B0000

# Under the 3.11 Limited API, Py_INCREF() and Py_XDECREF() take PyObject*
# with no cast. GCC 14 refuses another pointer type; GCC 12 and Clang only
# warn. Make each of them refuse it, so a local build fails as CI does.
if sys.platform != "win32":
    extra_compile_args.append("-Werror=incompatible-pointer-types")

# Dotted name: built as ysp/eye.abi3.so. `ysp` is a PEP 420 namespace (no
# __init__.py), shared with the other ysp-* distributions.
ext = Extension(
    name="ysp.eye",
    sources=["ysp_eye_ext.c"],
    include_dirs=INCLUDE_DIRS + [HERE],
    define_macros=[("Py_LIMITED_API", hex(PY_LIMITED))],
    py_limited_api=True,
    libraries=libraries,
    extra_compile_args=extra_compile_args,
    extra_link_args=extra_link_args,
)

# Metadata lives in pyproject.toml only; this call carries the extension, the
# type stub (tools/gen_stubs.py) and the abi3 wheel tag. The stub goes to
# ysp-stubs/, PEP 561's stub-only layout, not beside the module: there a
# type checker reads it only with ysp/py.typed, a file every ysp-* wheel
# would ship and the first uninstall would remove for all of them
# (docs/bindings.md, "Type stubs").
setup(
    ext_modules=[ext],
    packages=["ysp-stubs"],
    package_data={"ysp-stubs": ["eye.pyi"]},
    options={"bdist_wheel": {"py_limited_api": "cp311"}},
)
