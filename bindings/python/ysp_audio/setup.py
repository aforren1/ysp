import hashlib
import os
import sys
import urllib.request
from setuptools import setup, Extension

HERE = os.path.abspath(os.path.dirname(__file__))
REPO_ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))

# ysp/audio.h (with ysp/rt.h) lives in include/ under the repo root; that copy
# always wins in a dev tree so a stale staged copy cannot shadow it. Isolated
# builds (sdist / cibuildwheel see only this directory) get the headers staged
# in include/ysp/ next to this file first.
HEADER_DIR = os.path.join(REPO_ROOT, "include") if os.path.exists(os.path.join(REPO_ROOT, "include", "ysp", "audio.h")) else os.path.join(HERE, "include")

# The shared table (bindings/share/ysp_audio_api.h) and the enum tables'
# helpers (ysp_enum.h, ysp_enum_py.h, ysp_buf_py.h): the same rule, staged in include/share/.
# ysp_audio_bind.h (this module's enum tables, which the MEX file reads too)
# sits next to this file.
SHARE_DIR = os.path.join(REPO_ROOT, "bindings", "share") if os.path.exists(os.path.join(REPO_ROOT, "bindings", "share", "ysp_audio_api.h")) else os.path.join(HERE, "include", "share")

# miniaudio.h 0.11.25, the pin of CMakeLists.txt's YSP_FETCH_MINIAUDIO. From
# YSP_MINIAUDIO_DIR, else staged in include/ (CI copies it there), else
# downloaded there and checked against the SHA-256 value.
MA_URL = "https://raw.githubusercontent.com/mackron/miniaudio/0.11.25/miniaudio.h"
MA_SHA256 = "ac7af4de748b7e26b777f37e01cee313a308a7296a3eb080e2906b320cc55c89"


def miniaudio_dir():
    for d in (os.environ.get("YSP_MINIAUDIO_DIR"), os.path.join(HERE, "include")):
        if d and os.path.exists(os.path.join(d, "miniaudio.h")):
            with open(os.path.join(d, "miniaudio.h"), "rb") as f:
                if hashlib.sha256(f.read()).hexdigest() != MA_SHA256:
                    sys.exit("ysp-audio: %s/miniaudio.h is not miniaudio 0.11.25 (SHA-256 differs)" % d)
            return d
    d = os.path.join(HERE, "include")
    os.makedirs(d, exist_ok=True)
    data = urllib.request.urlopen(MA_URL, timeout=60).read()
    if hashlib.sha256(data).hexdigest() != MA_SHA256:
        sys.exit("ysp-audio: the downloaded miniaudio.h has another SHA-256 value; refused")
    with open(os.path.join(d, "miniaudio.h"), "wb") as f:
        f.write(data)
    return d


extra_compile_args = []
extra_link_args = []
libraries = []
if sys.platform != "win32":
    # miniaudio's device thread and ysp/rt.h's threads; miniaudio loads its
    # backends with dlopen. Windows links nothing: miniaudio loads its DLLs.
    extra_compile_args.append("-pthread")
    extra_link_args.append("-pthread")
    libraries += ["m"] + (["dl"] if sys.platform.startswith("linux") else [])

# macOS 14 is ysp's floor (README). python.org's CPython targets 10.9
# (3.10, 3.11) or 10.13 (3.12+), and an extension built for its Python's
# target below 10.12 gets miniaudio 0.11.25's whole-second timer, so its null
# device hands over a second of frames at once (docs/audio.md, "The null
# device on macOS").
if sys.platform == "darwin":
    target = os.environ.get("MACOSX_DEPLOYMENT_TARGET", "")
    if not target or tuple(int(x) for x in target.split(".")[:2]) < (14, 0):
        os.environ["MACOSX_DEPLOYMENT_TARGET"] = "14.0"

# Target the CPython 3.11+ stable ABI (Limited API): one .abi3.so works across
# Python versions. The macro must match Py_LIMITED_API in the C source.
PY_LIMITED = 0x030B0000

# Under the 3.11 Limited API, Py_INCREF() and Py_XDECREF() take PyObject*
# with no cast. GCC 14 refuses another pointer type; GCC 12 and Clang only
# warn. Make each of them refuse it, so a local build fails as CI does.
if sys.platform != "win32":
    extra_compile_args.append("-Werror=incompatible-pointer-types")

ext = Extension(
    name="ysp.audio",
    sources=["ysp_audio_ext.c"],
    include_dirs=[HEADER_DIR, SHARE_DIR, miniaudio_dir()],
    define_macros=[("Py_LIMITED_API", hex(PY_LIMITED))],
    py_limited_api=True,
    libraries=libraries,
    extra_compile_args=extra_compile_args,
    extra_link_args=extra_link_args,
)

# Metadata lives in pyproject.toml only; this call carries the C extension, the
# type stub and the abi3 wheel tag.
setup(
    ext_modules=[ext],
    # `ysp` is a PEP 420 namespace: no __init__.py. The only package is the
    # stub-only ysp-stubs/ (PEP 561), ysp-stubs/audio.pyi from
    # tools/gen_stubs.py (docs/bindings.md, "Type stubs"); an explicit list
    # also stops setuptools auto-discovery from treating ysp/ as a package.
    packages=["ysp-stubs"],
    package_data={"ysp-stubs": ["audio.pyi"]},
    options={"bdist_wheel": {"py_limited_api": "cp311"}},
)
