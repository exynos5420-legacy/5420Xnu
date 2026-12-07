#!/bin/bash
# build-mesa.sh: Mesa 26.2.4 + gpu/mesa-26.2.4-exynos5420-ios9.patch (Panfrost Mali-T628 fixes, iOS 9 armv7 build)
# -> build/mesa (source) and build/mesa-ios9 (static libs linked into the GL bundle by gpu/ios-gl/build.sh).
# Host needs: clang/lld/llvm-ar, meson, ninja, python3-mako, and Mesa's host tools mesa_clc + vtn_bindgen2 on PATH
# (mesa-clc/precomp-compiler = system; build them from the same patched tree natively, see README "GPU").
set -euo pipefail
R=$(cd "$(dirname "$0")/.." && pwd)
B=$R/build
mkdir -p "$B"
if [ ! -d "$B/mesa/.git" ]; then
  git clone --depth 1 --branch mesa-26.2.4 https://gitlab.freedesktop.org/mesa/mesa.git "$B/mesa"
  git -C "$B/mesa" apply "$R/gpu/mesa-26.2.4-exynos5420-ios9.patch"
fi
sed "s#@ROOT@#$R#g" "$R/gpu/toolchain/ios9-armv7.cross.in" > "$B/ios9-armv7.cross"
mkdir -p "$R/gpu/toolchain/pkgconfig"
sed "s#@ROOT@#$R#g" "$R/gpu/toolchain/pkgconfig/libdrm.pc.in" > "$R/gpu/toolchain/pkgconfig/libdrm.pc"
[ -f "$B/zig/lib/libc/include/any-darwin-any/stdio.h" ] || {
  echo "need Zig's darwin libc headers in build/zig/lib (zig 0.17.x: ln -s <zig-dir> build/zig)"; exit 1; }
[ -x "$B/bin/ld64" ] || { echo "need cctools-port ld64 at build/bin/ld64 (or LD64=...)"; exit 1; }
cd "$B/mesa"
[ -d "$B/mesa-ios9" ] || meson setup "$B/mesa-ios9" --cross-file "$B/ios9-armv7.cross" \
  -Dbuildtype=release -Dplatforms= -Dgallium-drivers=panfrost -Dvulkan-drivers= -Dglx=disabled -Degl=disabled \
  -Dgles1=enabled -Dgles2=enabled -Dllvm=disabled -Dmesa-clc=system -Dprecomp-compiler=system \
  -Dshader-cache=disabled -Dzstd=disabled -Dzlib=disabled -Dgallium-rusticl=false -Dtools=
ninja -C "$B/mesa-ios9"
