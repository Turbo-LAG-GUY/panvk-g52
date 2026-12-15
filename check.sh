#!/usr/bin/env bash
# check.sh: verify the Mesa-main panvk (Vulkan 1.3) on the Mali-G52. GPU only, no NPU jobs:
# every Vulkan program runs under the NPU guard (through ./panvk13 or SYSENV).
#   1. vulkaninfo summary (version, driver)
#   2. test/vk13_test: 1.3 features + real GPU work, every result checked
#   3. vk_bench2 from npu-upscale/gpu-speed: one training step, GPU gradients vs the CPU reference,
#      on the new driver and on the system driver (25.2.8) for comparison
# Stops with exit code 9 if the kernel logs a new GPU error.
set -u
here="$(cd "$(dirname "$0")" && pwd)"
GS=/home/jordan/Documents/AI_Projects/npu-upscale/gpu-speed
GUARD=$GS/build/no-npu-guard.so
# Ubuntu's panvk 25.2.8 ICD; root step 260 diverted it to .ubuntu-25.2.8
SYSICD="$here/ubuntu-25.2.8-panfrost_icd.json"   # copy of the diverted file with an absolute library path: a bare name now resolves to /usr/local (root step 260)
[ -f "$SYSICD" ] || SYSICD=/usr/share/vulkan/icd.d/panfrost_icd.json
SYSENV=(LD_PRELOAD="$GUARD" PAN_I_WANT_A_BROKEN_VULKAN_DRIVER=1 VK_DRIVER_FILES="$SYSICD" VK_ICD_FILENAMES="$SYSICD")
NOISE='not a conformant|npu-guard: blocked|failed to open device'

kcount() { journalctl -k -b --no-pager 2>/dev/null | grep -ciE 'panfrost.*(fault|timeout|error|reset)|gpu sched timeout|etnaviv.*(fault|timeout|error)'; }
guarded() { # label, then the command
  local label="$1" before after rc; shift
  before=$(kcount)
  "$@"; rc=$?
  sleep 1; after=$(kcount)
  echo "[$label] exit code $rc, new kernel GPU error lines: $((after - before))"
  [ "$after" -gt "$before" ] && { journalctl -k -b --no-pager | grep -iE 'panfrost|gpu sched timeout|etnaviv' | tail -n 20; exit 9; }
  return "$rc"
}

fail=0
echo "== 1. vulkaninfo (Mesa main panvk)"
guarded vulkaninfo bash -c "'$here/panvk13' vulkaninfo --summary 2>&1 | sed -n '/^Devices/,\$p' | grep -E 'apiVersion|driverInfo|deviceName|conformance'" || fail=1

echo; echo "== 2. Vulkan 1.3 test (Mesa main panvk)"
guarded vk13_test bash -c "'$here/panvk13' '$here/test/vk13_test' 2>&1 | grep -vE '$NOISE'; exit \${PIPESTATUS[0]}" || fail=1

if [ -x "$GS/build/vk_bench2" ]; then
  cd "$GS"
  echo; echo "== 3a. vk_bench2 on Mesa main panvk (20 steps)"
  guarded vk_bench2-main bash -c "'$here/panvk13' env VK_LOADER_LAYERS_DISABLE='~all~' NODEVICE_SELECT=1 build/vk_bench2 build 20 8 2>&1 | grep -vE '$NOISE' | tail -n 12; exit \${PIPESTATUS[0]}" || fail=1
  echo; echo "== 3b. vk_bench2 on system panvk 25.2.8 (20 steps, for comparison)"
  guarded vk_bench2-system bash -c "env ${SYSENV[*]} VK_LOADER_LAYERS_DISABLE='~all~' NODEVICE_SELECT=1 build/vk_bench2 build 20 8 2>&1 | grep -vE '$NOISE' | tail -n 12; exit \${PIPESTATUS[0]}" || fail=1
else
  echo; echo "== 3. skipped: $GS/build/vk_bench2 not built"
fi

echo; [ $fail = 0 ] && echo "check.sh: ALL PASS" || echo "check.sh: FAILURES above"
exit $fail
