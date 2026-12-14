#!/bin/sh
# Time each face model variant through the whole pipeline (cam_run frames):
# landmark variants in video mode, detector variants in image mode (the
# detector on every frame). Writes VARDIR/<variant>/run.rec for shrink.py
# lmdrift, and prints the stage lines with the load average around each run.
#   sh tools/eye_cam_shrink/time_face.sh CAM_RUN RGB W H N VARDIR CPUS [VARIANT...]
set -eu
cam_run=$1 rgb=$2 w=$3 h=$4 n=$5 var=$6 cpus=$7
shift 7
if [ $# -eq 0 ]; then
    set -- $(cd "$var" && ls -d lm_* det_*)
fi
for v in "$@"; do
    d=$var/$v
    [ -d "$d" ] || continue
    case $v in det_*) mode=image ;; *) mode=video ;; esac
    before=$(cut -d' ' -f1 /proc/loadavg)
    out=$(taskset -c "$cpus" "$cam_run" frames "$d" "$rgb" "$w" "$h" "$n" "$d/run.rec" 2 1 $mode 2>&1 |
          grep -e '^detector' -e '^landmarks' -e '^tracked' -e 'ONNX Runtime:') || out="failed"
    after=$(cut -d' ' -f1 /proc/loadavg)
    echo "== $v ($mode) load $before $after"
    echo "$out"
done
