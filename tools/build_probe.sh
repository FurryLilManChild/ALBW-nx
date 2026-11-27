#!/bin/bash
# albw-nx: builds the Linux probe (cloud bring-up) from generated C.
# Usage: tools/build_probe.sh <gen dir> <obj dir> <out binary>   (run from the repo root)
set -e
GEN=$1; OBJ=$2; OUT=$3
mkdir -p "$OBJ"
FLAGS="-O1 -w -fno-strict-aliasing -ffp-contract=off -DMSR_TRACE $PROBE_FLAGS -Iruntime/cpu -Iruntime/os -Iruntime/gpu"
# PROBE_FLAGS=-DMSR_WATCH: log the call stacks that write PICA draw commands (runtime/probe/watch.c);
# it changes msr_cpu.h, so every generated unit rebuilds (use its own object folder)
RT="runtime/cpu/dispatch.c runtime/cpu/native.c runtime/os/log.c runtime/os/mem.c runtime/os/svc.c runtime/os/kernel.c runtime/os/boot.c
runtime/os/hle_apt.c runtime/os/hle_hid_gsp.c runtime/os/hle_fs_cfg.c runtime/os/sched.c runtime/os/hle_dsp.c
runtime/os/dsp_audio.c runtime/gpu/pica_cmd.c runtime/gpu/pica_shader.c runtime/gpu/sw_raster.c runtime/gpu/sw_light.c
runtime/gpu/frame_plan.c runtime/gpu/eye_reuse.c runtime/gpu/capture.c runtime/probe/main_probe.c runtime/probe/watch.c runtime/probe/ui_probe.c"
total=$(ls "$GEN"/unit_*.c | wc -l)
# generated units: only rebuild when the source or a CPU header is newer than the object
for f in "$GEN"/unit_*.c "$GEN"/table.c; do
  b=$(basename "$f" .c)
  o="$OBJ/$b.o"
  if [ -f "$o" ] && [ "$o" -nt "$f" ] && [ "$o" -nt runtime/cpu/msr_cpu.h ]; then continue; fi
  echo "gcc $FLAGS -I$GEN -c $f -o $o"
done | xargs -P "$(nproc)" -I{} sh -c "{}"
for f in $RT; do
  gcc $FLAGS -c "$f" -o "$OBJ/rt_$(basename "$f" .c).o"
done
gcc -rdynamic -o "$OUT" "$OBJ"/*.o -lm -pthread
echo "built $OUT"
