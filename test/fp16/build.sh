#!/bin/sh
# Build the fp16 test (shaders + program). Run it with: ../../panvk13 ./fp16_test [1|2|3]
set -e
cd "$(dirname "$0")"
V="glslangValidator -V --target-env vulkan1.3 -S comp"
$V ops.comp -o ops.spv >/dev/null
$V alu.comp -o alu.spv >/dev/null
$V -DF16 alu.comp -o alu16.spv >/dev/null
$V load.comp -o load.spv >/dev/null
$V -DF16 load.comp -o load16.spv >/dev/null
gcc -O2 -Wall -Wno-parentheses -DSHADER_DIR="\"$PWD\"" fp16_test.c -o fp16_test -lvulkan -lm
echo built "$PWD/fp16_test"
