#!/bin/bash
# Builds shaders.pack from the configuration dumps vs.bin and fs.bin in the build folder, inside the
# devkitA64 container: /w the build folder, /r the repository's runtime folder, /t its tools folder.
# The pack and everything made on the way are game-derived: they stay out of the repository.
set -e
UAM=/opt/devkitpro/tools/bin/uam
cd /w
rm -rf pk_gen pk_dksh && mkdir -p pk_gen pk_dksh
python3 /t/shaders/pica2glsl.py vs.bin pk_gen > /dev/null
# Fragment shaders: the straight-line generator (runtime/gpu/fs_straight.c, the same code the Switch
# uses for its own compiles). The container has no host compiler, so build it into the build folder
# first, from the repository root: cc -O2 -o <build folder>/fsgen_straight tools/shaders/fsgen_straight.c runtime/gpu/fs_straight.c
[ -x ./fsgen_straight ] || { echo "mkpack.sh: ./fsgen_straight missing (see the comment above)"; exit 1; }
for src in /r/gpu/fs_straight.c /r/gpu/fs_straight.h /t/shaders/fsgen_straight.c; do
  [ ./fsgen_straight -nt $src ] || { echo "mkpack.sh: ./fsgen_straight is older than $src, rebuild it"; exit 1; }
done
./fsgen_straight fs.bin pk_gen
for f in pk_gen/vs_*.glsl pk_gen/fs_*.glsl; do
  b=$(basename $f .glsl)
  case $b in vs_*) st=vert;; *) st=frag;; esac
  echo "$UAM -s $st -o pk_dksh/$b.dksh $f"
done | xargs -P 4 -I{} sh -c '{}'
python3 /t/shaders/mkpack.py pk_dksh shaders.pack
