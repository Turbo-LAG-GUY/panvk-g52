#!/bin/sh
set -e
cd "$(dirname "$0")"
for s in tess.vert solo.vert tess.tesc quads.tese points.tese isolines.tese ssbo.tese tess.frag ssbo.frag; do
    glslangValidator -V --target-env vulkan1.3 -o "$s.spv" "$s" > /dev/null
done
gcc -O1 -Wall -DSHADER_DIR="\"$PWD\"" tess_test.c -o tess_test -lvulkan
