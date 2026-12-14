#!/bin/sh
# Time each embedding variant through eye.h's session settings (cam_run
# strips), one after another, with the load average before and after each.
#   sh tools/eye_cam_shrink/time_emb.sh CAM_RUN STRIPS VARDIR CPUS REPS [VARIANT...]
# $YSP_ONNXRUNTIME_PATH names the runtime. Writes VARDIR/emb_*/emb.f32.
set -eu
cam_run=$1 strips=$2 var=$3 cpus=$4 reps=$5
shift 5
if [ $# -eq 0 ]; then
    set -- $(cd "$var" && ls -d emb_* | sed 's/^emb_//')
fi
for v in "$@"; do
    d=$var/emb_$v
    [ -d "$d" ] || continue
    before=$(cut -d' ' -f1 /proc/loadavg)
    line=$(taskset -c "$cpus" "$cam_run" strips "$d" "$strips" "$d/emb.f32" 2 "$reps" 2>&1 | grep -e "^embedding" -e "ONNX Runtime:" | cut -c1-160) || line="failed"
    after=$(cut -d' ' -f1 /proc/loadavg)
    echo "$v $line load $before $after"
done
