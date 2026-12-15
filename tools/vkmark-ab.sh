#!/bin/bash
# vkmark A/B across panvk builds: ROUNDS rounds of every config, the order rotated each round so drift (heat, other
# load) does not favour one build. Default vkmark run (13 scenes x 10 s, 800x600 window), through the panvk13 guard.
#   vkmark-ab.sh OUTDIR [ROUNDS]      then: vkmark-ab-summary.py OUTDIR
# Stops before a run if Steam is running. Writes OUTDIR/<round>-<config>.log, OUTDIR/progress, OUTDIR/kernel.log.
set -u
OUT=${1:?usage: vkmark-ab.sh OUTDIR [ROUNDS]}; ROUNDS=${2:-3}
W=/home/jordan/Documents/AI_Projects/mesa-panvk-gs; I=share/vulkan/icd.d/panfrost_icd.aarch64.json
GUARD=/home/jordan/Documents/AI_Projects/panvk13/panvk13
CONFIGS=("base|" "step6a|" "step6a-on|PANVK_G52_GEOMETRY=1" "step7-tess-wip|"
         "step7-tess-wip-on|PANVK_G52_GEOMETRY=1 PANVK_G52_TESSELLATION=1")
mkdir -p "$OUT"; start=$(date +%s); n=${#CONFIGS[@]}
echo "start $(date -Is) uptime $(cut -d' ' -f1 /proc/uptime)" > "$OUT/progress"
for ((r = 0; r < ROUNDS; r++)); do
  for ((k = 0; k < n; k++)); do
    c=${CONFIGS[$(((k + r) % n))]}; name=${c%%|*}; envs=${c#*|}; build=${name%-on}
    if pgrep -x steam > /dev/null; then echo "STOP: Steam is running" >> "$OUT/progress"; exit 1; fi
    log="$OUT/$((r + 1))-$name.log"
    echo "run $((r + 1))/$ROUNDS $name  uptime $(cut -d' ' -f1 /proc/uptime)  load $(cut -d' ' -f1 /proc/loadavg)" >> "$OUT/progress"
    env $envs PANVK13_ICD="$W/install-$build/$I" MESA_SHADER_CACHE_DISABLE=true \
      timeout 600 "$GUARD" vkmark > "$log" 2>&1
    echo "  rc $?  $(grep -o 'Score: [0-9]*' "$log")" >> "$OUT/progress"
    sleep 5
  done
done
journalctl -k --since "@$start" | grep -iE 'panfrost|mali' > "$OUT/kernel.log"
echo "done $(date -Is), panfrost kernel lines: $(wc -l < "$OUT/kernel.log")" >> "$OUT/progress"
