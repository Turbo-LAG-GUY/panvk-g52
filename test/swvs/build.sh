#!/bin/sh
set -e
cd "$(dirname "$0")"
glslangValidator -V --target-env vulkan1.3 swvs.vert -o swvs.spv
glslangValidator -V --target-env vulkan1.3 -DSELF swvs.vert -o swvs_self.spv
gcc -O1 -Wall -DSHADER_DIR="\"$PWD\"" swvs_test.c -o swvs_test -lvulkan
