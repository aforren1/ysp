#!/bin/sh
# A minimal ONNX Runtime with only the kernels of the webcam models, for the
# size measurement of docs/eye_cam_models.md. Not part of any build.
#   sh tools/eye_cam_shrink/build_ort_minimal.sh ORT_SRC BUILD_DIR OPS_CONFIG CONFIG [CPUS]
# ORT_SRC: a checkout of onnxruntime at v1.32.0. OPS_CONFIG: the
# required_operators_and_types.config that
# onnxruntime.tools.convert_onnx_models_to_ort --enable_type_reduction writes.
# CONFIG: MinSizeRel or Release. CPUS: a taskset list (default 12-19, the
# i5-14500's E-cores, so a measurement on the P-cores is not disturbed).
# Exceptions stay on: with --disable_exceptions an error (a model that does
# not load) calls abort() instead of returning a status to ysp/eye.h.
set -eu
src=$1 build=$2 ops=$3 config=$4 cpus=${5:-12-19}
start=$(date +%s)
taskset -c "$cpus" nice -n 19 uv run -q --no-project --python 3.12 --with cmake==3.31.6 --with ninja==1.13.0 --with flatbuffers==26.12.11 \
    python "$src/tools/ci_build/build.py" --build_dir "$build" --config "$config" --update --build \
    --build_shared_lib --minimal_build --disable_ml_ops --disable_rtti \
    --include_ops_by_config "$ops" --enable_reduced_operator_type_support \
    --skip_tests --skip_submodule_sync --parallel 8 --cmake_generator Ninja \
    --compile_no_warning_as_error --cmake_extra_defines onnxruntime_BUILD_UNIT_TESTS=OFF
echo "build seconds: $(( $(date +%s) - start ))"
