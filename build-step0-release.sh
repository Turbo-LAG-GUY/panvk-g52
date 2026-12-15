#!/bin/bash
# Release builds (asserts off) of the step 0 driver, commit 7db7eb171733 on g52-geometry, for installing everywhere.
# Builds from a separate clean worktree (mesa-panvk-step0), so uncommitted work in mesa-panvk-gs cannot leak in.
#   arm64  -> mesa-panvk-step0/stage-arm64/usr/local   (same options as the system build of root steps 260/270)
#   x86_64 -> x86-mesa-panvk/stage-x86_64-7db7eb1717    (same options as build-x86_64-fp16)
#   i386   -> already built by x86-mesa-panvk/build-i386-gs.sh: stage-i386-7db7eb1717 (tested under FEX 2026-12-08)
# Builds and stages only: installs nothing. Logs next to each build directory.
set -eo pipefail
P=$HOME/Documents/AI_Projects; C=7db7eb171733; S=$P/mesa-panvk-step0; X=$P/x86-mesa-panvk
clean() { [ -z "$(git -C "$S" status --porcelain -uno)" ] && [ "$(git -C "$S" rev-parse --short=12 HEAD)" = "$C" ]; }
[ -d "$S" ] || git -C "$P/mesa-panvk-gs" worktree add --detach "$S" "$C"
clean || { echo "STOP: $S is not a clean checkout of $C"; exit 1; }
common=(-Dbuildtype=release -Db_ndebug=true -Dvulkan-drivers=panfrost -Dgallium-drivers= -Dpanfrost-rust=false
        -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=false -Dgles1=disabled -Dgles2=disabled
        -Dvulkan-layers= -Dtools= -Dvideo-codecs=)

build() {  # name build-dir stage-dir lib-path-in-stage meson-setup-args...
  local n=$1 B=$2 D=$3 L=$4; shift 4
  [ ! -e "$D" ] || { echo "STOP: $D exists"; exit 1; }
  echo "$(date +%T) [$n] CONFIGURE"
  [ -f "$B/build.ninja" ] || meson setup "$B" "$S" "$@" > "$B.configure.log" 2>&1 ||
    { tail -15 "$B.configure.log"; echo "STOP: [$n] configure failed"; exit 1; }
  echo "$(date +%T) [$n] BUILD"
  nice -n 10 ninja -C "$B" -j2 > "$B.ninja.log" 2>&1 ||
    { grep -E "error:|FAILED:" "$B.ninja.log" | cut -c1-250 | head; echo "STOP: [$n] build failed"; exit 1; }
  clean || { echo "STOP: source changed during the build"; exit 1; }
  DESTDIR=$D meson install -C "$B" --no-rebuild > "$B.stage.log" 2>&1 || { tail -5 "$B.stage.log"; echo "STOP: [$n] stage failed"; exit 1; }
  file -b "$D/$L" | cut -c1-70
  strings "$D/$L" | grep -m1 -o "git-${C:0:10}" || echo "[$n] version string git-${C:0:10} NOT FOUND"
  sha256sum "$D/$L"; (cd "$D" && find . -type f -not -path '*wayland-protocols*' -not -name '*.pc')
  echo "$(date +%T) [$n] DONE, warnings: $(grep -c 'warning:' "$B.ninja.log" || true)"
}

build arm64 "$S/build-arm64" "$S/stage-arm64" usr/local/lib/aarch64-linux-gnu/libvulkan_panfrost.so \
  "${common[@]}" -Dprefix=/usr/local -Dplatforms=x11,wayland -Dllvm=enabled -Dshared-llvm=enabled \
  -Dmesa-clc=enabled -Dprecomp-compiler=enabled

build x86_64 "$X/build-x86_64-step0" "$X/stage-x86_64-${C:0:10}" usr/lib/x86_64-linux-gnu/libvulkan_panfrost.so \
  "${common[@]}" --cross-file "$X/x86_64-cross-fp16.ini" --native-file "$X/native-fp16.ini" -Dprefix=/usr \
  -Dlibdir=lib/x86_64-linux-gnu -Dplatforms=x11 -Dllvm=disabled -Dmesa-clc=system -Dprecomp-compiler=system \
  -Dvalgrind=disabled -Dlibunwind=disabled -Dlmsensors=disabled -Dteflon=false -Dbuild-tests=false -Dzstd=enabled \
  -Dexpat=enabled

echo "i386 (built earlier): $(sha256sum "$X/stage-i386-${C:0:10}/usr/lib/i386-linux-gnu/libvulkan_panfrost.so")"
echo "$(date +%T) ALL DONE"
