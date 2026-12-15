import os
import sys
from setuptools import setup, Extension

HERE = os.path.abspath(os.path.dirname(__file__))
REPO_ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))

# ysp/timeline.h lives in include/ under the repo root; that copy always wins in a dev tree so a
# stale staged copy cannot shadow it. Isolated builds (sdist / cibuildwheel see
# only this directory) get the header staged in include/ysp/ next to this file first.
# ysp/timeline.h is not a transport header and includes nothing from the
# collection, so it is the only header staged.
HEADER_DIR = os.path.join(REPO_ROOT, "include") if os.path.exists(os.path.join(REPO_ROOT, "include", "ysp", "timeline.h")) else os.path.join(HERE, "include")

# The table the module exports for ysp-vis (bindings/share/ysp_timeline_api.h)
# and the enum tables' code (ysp_enum.h, ysp_enum_py.h, ysp_buf_py.h): the same rule, staged
# in include/share/. The module's own tables, ysp_timeline_bind.h, sit next to
# the source.
SHARE_DIR = os.path.join(REPO_ROOT, "bindings", "share") if os.path.exists(os.path.join(REPO_ROOT, "bindings", "share", "ysp_timeline_api.h")) else os.path.join(HERE, "include", "share")

# Target the CPython 3.11+ stable ABI (Limited API): one .abi3.so works across
# Python versions. The macro must match Py_LIMITED_API in the C source.
PY_LIMITED = 0x030B0000

# Under the 3.11 Limited API, Py_INCREF() and Py_XDECREF() take PyObject*
# with no cast. GCC 14 refuses another pointer type; GCC 12 and Clang only
# warn. Make each of them refuse it, so a local build fails as CI does.
extra_compile_args = [] if sys.platform == "win32" else ["-Werror=incompatible-pointer-types"]

# Dotted name: the extension is built as ysp/timeline.abi3.so. There is no
# ysp/__init__.py anywhere, so `ysp` is a PEP 420 implicit namespace package and
# the ysp-* distributions install together or separately.
ext = Extension(
    name="ysp.timeline",
    sources=["ysp_timeline_ext.c"],
    include_dirs=[HEADER_DIR, SHARE_DIR],
    define_macros=[("Py_LIMITED_API", hex(PY_LIMITED))],
    py_limited_api=True,
    extra_compile_args=extra_compile_args,
)

# Metadata (name, version, description, readme, requires-python, license) lives
# in pyproject.toml only. setuptools >= 77 ignores a setup.py copy of a field
# pyproject.toml also declares, and warns about it, so two sources of truth here
# would silently drift. This call carries only what pyproject.toml cannot say:
# the C extension, the stub and the abi3 wheel tag.
setup(
    ext_modules=[ext],
    # `ysp` is a PEP 420 namespace: no __init__.py, nothing to package there.
    # The type stub goes to ysp-stubs/, PEP 561's stub-only layout
    # (tools/gen_stubs.py; docs/bindings.md, "Type stubs"). An explicit list
    # also stops setuptools auto-discovery from treating the ysp/ directory
    # (kept for in-place builds) as a package.
    packages=["ysp-stubs"],
    package_data={"ysp-stubs": ["timeline.pyi"]},
    # Build a cp311-abi3 wheel rather than a version-specific one.
    options={"bdist_wheel": {"py_limited_api": "cp311"}},
)
