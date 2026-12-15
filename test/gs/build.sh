#!/bin/sh
set -e
cd "$(dirname "$0")"
for s in gs.vert drawid.vert gs.frag quad.geom pass.geom wire.geom two.geom points.geom primid.geom layer.geom tri.geom; do
    glslangValidator -V --target-env vulkan1.3 -o "$s.spv" "$s" > /dev/null
done
gcc -O1 -Wall -DSHADER_DIR="\"$PWD\"" gs_test.c -o gs_test -lvulkan
