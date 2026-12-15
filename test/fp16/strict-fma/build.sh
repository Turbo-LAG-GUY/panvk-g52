#!/bin/sh
# Strict fp16 FMA check (VK_KHR_shader_fma, shaderFmaFloat16). glslang 15.1 and SPIRV-Tools 2025.1 here do not know
# OpFmaKHR yet, so this rewrites the GLSL fma() in ../ops.spv as OpFmaKHR (patch_fma.py) and builds a copy of
# ../fp16_test.c that enables VK_KHR_shader_fma + shaderFmaFloat16. In part 1 the fma row must then have no notes
# (every result equal to the correctly rounded fused result). Needs a driver that reports shaderFmaFloat16, e.g.
#   PANVK13_ICD=$HOME/Documents/AI_Projects/mesa-panvk-fp16/install/share/vulkan/icd.d/panfrost_icd.aarch64.json \
#       ../../../panvk13 ./fp16_strict 1
set -e
cd "$(dirname "$0")"
MESA_INC=${MESA_INC:-$HOME/Documents/AI_Projects/mesa-panvk-fp16/include}   # headers new enough for VK_KHR_shader_fma
(cd .. && ./build.sh >/dev/null)
python3 -I patch_fma.py ../ops.spv ops.spv
for f in alu alu16 load load16; do cp ../$f.spv .; done
python3 -I - ../fp16_test.c fp16_strict.c <<'PY'
import sys
t = open(sys.argv[1]).read()
old_e11 = "VkPhysicalDeviceVulkan11Features e11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES,\n"
old_di = ".pQueueCreateInfos = &qi};"
assert t.count(old_e11) == 1 and t.count(old_di) == 1
t = t.replace(old_e11, "VkPhysicalDeviceShaderFmaFeaturesKHR efma = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FMA_FEATURES_KHR,\n"
              "                                            .shaderFmaFloat16 = VK_TRUE};\n"
              "    VkPhysicalDeviceVulkan11Features e11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &efma,\n")
t = t.replace(old_di, ".pQueueCreateInfos = &qi, .enabledExtensionCount = 1,\n"
              "                             .ppEnabledExtensionNames = (const char *[]){\"VK_KHR_shader_fma\"}};")
open(sys.argv[2], "w").write(t)
PY
gcc -O2 -Wall -Wno-parentheses -I"$MESA_INC" -DSHADER_DIR="\"$PWD\"" fp16_strict.c -o fp16_strict -lvulkan -lm
echo built "$PWD/fp16_strict"
