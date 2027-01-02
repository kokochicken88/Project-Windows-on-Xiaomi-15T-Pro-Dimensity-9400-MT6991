#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Ko_KO_CHICKEN
# build_panvk_win_v0_16.sh - build Mesa PanVK (libvulkan_panfrost.dll) for Windows ARM64 on KlimtGpu v0.7.
# pIMP G6.  Runs in WSL (Ubuntu 24.04 recommended), from the unpacked panvk-win folder:
#
#     bash scripts/build_panvk_win_v0_16.sh                (Mesa tarball downloaded from mesa3d.org)
#     MESA_TAR=/mnt/c/path/mesa-26.3.1.tar.xz bash scripts/build_panvk_win_v0_16.sh
#     WITH_LOADER=0 bash scripts/build_panvk_win_v0_16.sh  (skip step 8: loader + vkcube + vulkaninfo)
#
# Steps (each step is skipped when its result already exists; delete $WORK to start over):
#   1. apt packages (sudo) + meson 1.12.1 venv (Ubuntu meson 1.3.2 is too old) + LLVM 18, libclc, SPIRV-LLVM-Translator
#   2. llvm-mingw (GitHub release)    aarch64-w64-mingw32 clang toolchain, ucrt
#   3. Mesa 26.3.1 + our patch        patches/mesa-26.3.1-panvk-klimtgpu-win_v0_1.patch
#   4. native host tools              mesa_clc + panfrost_compile (Linux x86_64, same source + patch)
#   5. kgdrm.a                        panthor uAPI over D3DKMT; d3dkmthk.h from the EWDK (E: = /mnt/e)
#   6. Mesa cross build               libvulkan_panfrost.dll (static runtime, no extra DLLs)
#   7. vktest_panvk_v0_16.exe          direct-ICD test (no loader needed)
#   8. Khronos SDK pieces, tag $VK_TAG (default v1.4.370): Vulkan-Headers, Vulkan-Loader -> vulkan-1.dll,
#      Vulkan-Tools -> vkcube.exe + vulkaninfo.exe (static).  On by default since v0.9 (WITH_LOADER=0 skips).
#   9. out/                           everything to copy to the phone + SHA256SUMS.txt
# Everything is written below $WORK (default ~/panvk-klimtgpu); nothing outside it except apt.
# v0.4: kgdrm only (BO_CREATE writes the rounded size back; VM_BIND refusals print why) -> step 5 + relink.
# v0.5: kgdrm only (sync lists deduplicated, refused lists printed) + vktest -> step 5 + relink.
# v0.6: kgdrm only (syncobj timeline base: reset + re-signal from point 1 maps above the old fence) -> step 5 + relink.
# v0.7: Mesa add-on patch mesa-26.3.1-panvk-klimtgpu-win_v0_7-wsi.patch (panvk_wsi.c: wsi sw flag on _WIN32 so the
#   win32 CPU present path waits for the frame fence) -> ninja recompiles panvk_wsi.c; vktest gains compute,
#   offscreen triangle and window tests (links gdi32/user32; SPIR-V in vktest/vktest_shaders_v0_7.h).
# v0.8: vktest only (staged graphics G1-G3, --gfx-only, exit code 3); Mesa, kgdrm and patches as v0.7.
# v0.9: step 8 on by default: vulkan-1.dll (Vulkan-Loader v1.4.370, MinGW, no MASM/GAS trampolines) and
#   vkcube.exe / vulkaninfo.exe (Vulkan-Tools v1.4.370) - so normal Vulkan programs can use PanVK.  Mesa, kgdrm,
#   patches and vktest code as v0.8.
# v0.10: vktest only (G4 depth D16, G5 optimal texture, G6 LINEAR texture; SPIR-V in vktest_shaders_v0_10.h);
#   Mesa, kgdrm, patches, loader and tools as v0.9 (nothing rebuilt except vktest + relink).
# v0.12: Mesa add-on patch mesa-26.3.1-panvk-klimtgpu-win_v0_12-fillmode.patch (panvk_vX_physical_device.c reports
#   fillModeNonSolid on _WIN32 - Minecraft's Vulkan backend requires it; PanVK draws LINE/POINT polygons filled)
#   -> ninja recompiles that file + DLL relink.  kgdrm, loader, tools, vktest unchanged.
# v0.16: Mesa add-on patch mesa-26.3.1-panvk-klimtgpu-win_v0_16-terrain.patch: draws with a first instance (Minecraft's
#   terrain) are set up with 17 instead of 250 instructions each in the GPU's command front end, or by the hardware
#   alone (install_panvk tries both with vktest and keeps the better one).  Only PanVK is recompiled (a few minutes).
#   vktest: G7/G8, --draws-only.  kgdrm: kgdrm_instance_mode(), more in the performance log, first tiler heap 256 MB.
# v0.15: kgdrm only: the tiler heap is created with all the chunks PanVK allows (KlimtGpu does not add chunks later,
#   so a frame with more than 10 MB of geometry was drawn in several partial passes), memory PanVK wants uncached
#   on the GPU is marked for KlimtGpu >= 0.9.1, more in the performance log.  Mesa patches as v0.14.  The include
#   folders now have the same path for every version ($WORK/kgsrc): Mesa is recompiled once more this time, later
#   versions only rebuild kgdrm.
# v0.14: speed.  kgdrm waits on events instead of Sleep(1), submits without waiting on the CPU, second lock for
#   memory operations; new kgpresent.c (presenter thread) + kgperf.c (per-second log); Mesa add-on patch
#   mesa-26.3.1-panvk-klimtgpu-win_v0_14-present.patch (wsi_common_win32.cpp uses the presenter thread); the compiler
#   options changed (ARMv8.2, new include folder) -> the first v0.14 build recompiles all of Mesa once.
# v0.13: kgdrm only (KlimtGpu >= 0.7.8: one GROUP_SUBMIT = one multi-stream packet, so the VT/FRAG/COMP streams
#   of a submission always run side by side - fixes the Minecraft TDR; KGDRM_MULTI=0 = old path) -> step 5 + DLL
#   relink.  The vulkaninfo.cpp marker stays "klimtgpu v0.12" on purpose (already patched trees are skipped).
# v0.11: kgdrm only (submit waits done on the CPU first - fixes the vkcube hang; KGDRM_LOG / KGDRM_GPUWAIT /
#   KGDRM_CPUWAIT_MS) -> step 5 + DLL relink; vulkaninfo.cpp patched (Vulkan-Tools loads user32 only under
#   _MSC_VER, so the mingw vulkaninfo crashed creating its window) -> vulkaninfo rebuilt.  vktest unchanged
#   (still vktest_panvk_v0_10.exe).
# v0.3: Mesa add-on patch mesa-26.3.1-panvk-klimtgpu-win_v0_3-cacheops.patch (util_has_cache_ops() false on
#   _WIN32: Windows ARM64 user mode cannot read CTR_EL0 / run DC CVAC -> STATUS_ILLEGAL_INSTRUCTION in
#   util_cache_granularity(), seen on the phone right after "Found compatible device"); ninja rebuilds what
#   includes cache_ops.h.  Same $WORK as before.
# v0.2: same $WORK as v0.1, so an earlier v0.1 build is reused (only kgdrm + the DLL link + vktest are redone).
#   kgdrm: device created BEFORE the GPU VA reservation (v0.1 order failed: "failed to open device"),
#   failing D3DKMT calls printed to stderr; vktest_panvk_v0_10: Vulkan debug messenger prints Mesa's reasons.
set -euo pipefail

HERE=$(cd "$(dirname "$0")/.." && pwd)
WORK=${WORK:-$HOME/panvk-klimtgpu}
MESA_VER=26.3.1
MESA_TAR=${MESA_TAR:-}
EWDK=${EWDK:-/mnt/e}
JOBS=${JOBS:-$(nproc)}
LOG=$WORK/build_panvk_win_v0_16.log
mkdir -p "$WORK"
exec > >(tee -a "$LOG") 2>&1
say() { printf '\n==== %s\n' "$*"; }
die() { printf '\nERROR: %s\n(full log: %s)\n' "$*" "$LOG"; exit 1; }

say "panvk-win v0.16 build  $(date)  WORK=$WORK  HERE=$HERE"

# ------------------------------------------------------------------ 1. packages
say "1. apt packages"
. /etc/os-release
echo "distro: $PRETTY_NAME"
[ "${VERSION_ID%%.*}" -ge 24 ] || echo "WARNING: Ubuntu 24.04+ recommended (LLVM 18 / libclc 18 / llvm-spirv 18)"
PKGS="meson ninja-build python3-mako python3-yaml python3-packaging python3-ply python3-venv python3-pip pkg-config bison flex \
 llvm-18-dev libclang-18-dev clang-18 libclc-18-dev libclc-18 libllvmspirvlib-18-dev spirv-tools \
 glslang-tools libdrm-dev libexpat1-dev zlib1g-dev curl xz-utils git cmake"
MISSING=""
for p in $PKGS; do dpkg -s "$p" >/dev/null 2>&1 || MISSING="$MISSING $p"; done
if [ -n "$MISSING" ]; then
  echo "installing:$MISSING"
  sudo apt-get update
  sudo apt-get install -y --no-install-recommends $MISSING
fi
# Mesa 26.3 needs meson >= 1.5; Ubuntu 24.04 ships 1.3.2. Use a private venv (does not touch the system meson).
meson_ok() { python3 - "$("$1" --version 2>/dev/null || echo 0.0)" <<'EOF'
import sys
v = tuple(int(x) for x in (sys.argv[1].split('.') + ['0'])[:2]); sys.exit(0 if v >= (1, 5) else 1)
EOF
}
if ! meson_ok meson; then
  VENV=$WORK/venv
  if ! meson_ok "$VENV/bin/meson"; then
    echo "system meson $(meson --version) < 1.5 -> installing meson into $VENV"
    rm -rf "$VENV"; python3 -m venv "$VENV" || die "python3 -m venv failed (apt install python3-venv)"
    "$VENV/bin/pip" install 'meson==1.12.1' mako pyyaml packaging ply || die "pip install meson failed"
  fi
  export PATH="$VENV/bin:$PATH"
fi
hash -r
echo "meson $(meson --version) at $(command -v meson)"
meson_ok meson || die "meson >= 1.5 still not found"

# ------------------------------------------------------------------ 2. llvm-mingw
say "2. llvm-mingw"
LM=$WORK/llvm-mingw
if [ ! -x "$LM/bin/aarch64-w64-mingw32-clang" ]; then
  URL=${LLVM_MINGW_URL:-$(curl -fsSL https://api.github.com/repos/mstorsjo/llvm-mingw/releases/latest |
        grep -o 'https://[^"]*llvm-mingw-[^"]*-ucrt-ubuntu-[^"]*-x86_64\.tar\.xz' | head -1)}
  [ -n "$URL" ] || die "could not find the llvm-mingw release URL (set LLVM_MINGW_URL)"
  echo "download $URL"
  curl -fL "$URL" -o "$WORK/llvm-mingw.tar.xz"
  mkdir -p "$LM"
  tar xf "$WORK/llvm-mingw.tar.xz" -C "$LM" --strip-components=1
fi
export PATH="$LM/bin:$PATH"
aarch64-w64-mingw32-clang --version | head -1

# ------------------------------------------------------------------ 3. Mesa + patch
say "3. Mesa $MESA_VER + KlimtGpu patch"
SRC=$WORK/mesa-$MESA_VER
if [ ! -f "$SRC/.klimtgpu_patched" ]; then
  rm -rf "$SRC"
  if [ -z "$MESA_TAR" ]; then
    MESA_TAR=$WORK/mesa-$MESA_VER.tar.xz
    [ -f "$MESA_TAR" ] || curl -fL "https://archive.mesa3d.org/mesa-$MESA_VER.tar.xz" -o "$MESA_TAR"
  fi
  tar xf "$MESA_TAR" -C "$WORK"
  [ -d "$SRC" ] || die "tarball did not unpack to $SRC"
  (cd "$SRC" && patch -p1 --forward < "$HERE/patches/mesa-26.3.1-panvk-klimtgpu-win_v0_1.patch") ||
    die "patch did not apply"
  touch "$SRC/.klimtgpu_patched"
fi
# v0.3 add-on (also applied to a tree patched by an earlier build): no user-mode cache ops on Windows
if [ ! -f "$SRC/.klimtgpu_v0_3_cacheops" ]; then
  (cd "$SRC" && patch -p1 --forward < "$HERE/patches/mesa-26.3.1-panvk-klimtgpu-win_v0_3-cacheops.patch") ||
    die "v0.3 cache-ops patch did not apply"
  touch "$SRC/.klimtgpu_v0_3_cacheops"
fi
# v0.7 add-on: WSI on Windows waits for the frame's fence before the CPU (GDI) present copy
if [ ! -f "$SRC/.klimtgpu_v0_7_wsi" ]; then
  (cd "$SRC" && patch -p1 --forward < "$HERE/patches/mesa-26.3.1-panvk-klimtgpu-win_v0_7-wsi.patch") ||
    die "v0.7 wsi patch did not apply"
  touch "$SRC/.klimtgpu_v0_7_wsi"
fi
# v0.12 add-on: advertise fillModeNonSolid (Minecraft's Vulkan backend checks it; LINE/POINT polygons are drawn filled)
if [ ! -f "$SRC/.klimtgpu_v0_12_fillmode" ]; then
  (cd "$SRC" && patch -p1 --forward < "$HERE/patches/mesa-26.3.1-panvk-klimtgpu-win_v0_12-fillmode.patch") ||
    die "v0.12 fillmode patch did not apply"
  touch "$SRC/.klimtgpu_v0_12_fillmode"
fi
# v0.14 add-on: frames are shown by a thread of their own (kgdrm/kgpresent.c); MAILBOX and IMMEDIATE present modes
if [ ! -f "$SRC/.klimtgpu_v0_14_present" ]; then
  (cd "$SRC" && patch -p1 --forward < "$HERE/patches/mesa-26.3.1-panvk-klimtgpu-win_v0_14-present.patch") ||
    die "v0.14 present patch did not apply"
  touch "$SRC/.klimtgpu_v0_14_present"
fi

# v0.16 add-on: indirect draws with a first instance no longer cost the front end hundreds of instructions each
if [ ! -f "$SRC/.klimtgpu_v0_16_terrain" ]; then
  P16=$HERE/patches/mesa-26.3.1-panvk-klimtgpu-win_v0_16-terrain.patch
  (cd "$SRC" && patch -p1 --forward --dry-run < "$P16" > /dev/null) || die "v0.16 terrain patch does not fit this Mesa tree"
  (cd "$SRC" && patch -p1 --forward < "$P16") || die "v0.16 terrain patch did not apply"
  touch "$SRC/.klimtgpu_v0_16_terrain"
fi

# ------------------------------------------------------------------ 4. host tools
say "4. native host tools (mesa_clc, vtn_bindgen2, panfrost_compile)"
HOSTBIN=$WORK/host/bin
if [ ! -x "$HOSTBIN/panfrost_compile" ] || [ ! -x "$HOSTBIN/mesa_clc" ] || [ ! -x "$HOSTBIN/vtn_bindgen2" ]; then
  rm -rf "$WORK/build-host"
  meson setup "$WORK/build-host" "$SRC" -Dbuildtype=release \
    -Dvulkan-drivers=panfrost -Dgallium-drivers= -Dplatforms= -Dglx=disabled -Degl=disabled \
    -Dgbm=disabled -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Dllvm=enabled \
    -Dmesa-clc=enabled -Dprecomp-compiler=enabled -Dvideo-codecs= -Dvulkan-layers= -Dtools= \
    -Dzstd=disabled -Dexpat=disabled -Dvalgrind=disabled -Dlibunwind=disabled -Dlmsensors=disabled \
    -Dbuild-tests=false
  ninja -C "$WORK/build-host" -j "$JOBS" src/compiler/clc/mesa_clc src/compiler/spirv/vtn_bindgen2 \
    src/panfrost/clc/panfrost_compile
  mkdir -p "$HOSTBIN"
  cp "$WORK/build-host/src/compiler/clc/mesa_clc" "$WORK/build-host/src/compiler/spirv/vtn_bindgen2" \
     "$WORK/build-host/src/panfrost/clc/panfrost_compile" "$HOSTBIN/"
fi
export PATH="$HOSTBIN:$PATH"

# ------------------------------------------------------------------ 5. kgdrm
say "5. kgdrm (panthor uAPI over D3DKMT)"
KMT=$WORK/d3dkmt
# Locate d3dkmthk.h anywhere in the EWDK (case-insensitive; layouts differ between WDK versions).
find_khdr() {
  local h=""
  [ -d "$EWDK/Program Files/Windows Kits" ] &&
    h=$(find -L "$EWDK/Program Files/Windows Kits" -iname d3dkmthk.h 2>/dev/null | sort -V | tail -1)
  [ -z "$h" ] && h=$(find -L "$EWDK" -iname d3dkmthk.h 2>/dev/null | sort -V | tail -1)
  echo "$h"
}
ewdk_diag() {
  echo "---- EWDK diagnostics ----"
  echo "EWDK=$EWDK"
  mount | grep -i " $EWDK " || echo "(not a mount point)"
  ls -la "$EWDK" 2>&1 | head -20
  ls "$EWDK/Program Files" 2>&1 | head -20
  ls "$EWDK/Program Files/Windows Kits/10/Include" 2>&1 | head -20
  echo "--------------------------"
}
if [ ! -f "$KMT/d3dkmthk.h" ]; then
  KHDR=$(find_khdr)
  if [ -z "$KHDR" ]; then
    # A mounted ISO is an optical drive; WSL does not auto-mount those under /mnt.
    DRV=${EWDK_DRIVE:-$(basename "$EWDK" | tr a-z A-Z)}
    echo "d3dkmthk.h not visible under $EWDK - (re)mounting ${DRV}: with drvfs (sudo)"
    sudo mkdir -p "$EWDK"
    if mountpoint -q "$EWDK" && [ -z "$(ls -A "$EWDK" 2>/dev/null)" ]; then sudo umount "$EWDK" || true; fi
    mountpoint -q "$EWDK" || sudo mount -t drvfs "${DRV}:" "$EWDK" -o ro || echo "mount ${DRV}: failed"
    KHDR=$(find_khdr)
  fi
  [ -n "$KHDR" ] || { ewdk_diag; die "d3dkmthk.h not found under $EWDK (copy the diagnostics above)"; }
  KINC=$(dirname "$(dirname "$KHDR")")      # .../Include/<ver>
  mkdir -p "$KMT"
  cp "$KHDR" "$KMT/d3dkmthk.h"
  for f in d3dkmdt.h d3dukmdt.h; do
    g=$(find -L "$KINC" -maxdepth 2 -iname "$f" 2>/dev/null | head -1)
    [ -n "$g" ] || { ewdk_diag; die "$f not found under $KINC"; }
    cp "$g" "$KMT/$f"
  done
  echo "D3DKMT headers from $KINC"
fi
KG=$WORK/kgdrm
mkdir -p "$KG/lib" "$WORK/pc"
# The headers Mesa includes, at a path that does not depend on this folder; only changed files are written.
INC=$WORK/kgsrc
(cd "$HERE" && find compat kgdrm -type f -name '*.h') | while read -r f; do
  mkdir -p "$INC/$(dirname "$f")"
  cmp -s "$HERE/$f" "$INC/$f" || cp "$HERE/$f" "$INC/$f"
done
[ -f "$INC/kgdrm/kgdrm.h" ] || die "could not copy the kgdrm headers to $INC"
KGFLAGS="-O2 -std=gnu11 -march=armv8.2-a -mno-ms-bitfields -Wall -Wextra -Wno-unused-parameter -I$HERE/compat -I$HERE/kgdrm \
 -I$SRC/include -I$SRC/src -idirafter $KMT"
for f in kgdrm kgdrm_drm kgperf kgpresent; do
  aarch64-w64-mingw32-clang $KGFLAGS -c "$HERE/kgdrm/$f.c" -o "$KG/$f.o"
done
rm -f "$KG/lib/libkgdrm.a"
llvm-ar rcs "$KG/lib/libkgdrm.a" "$KG/kgdrm.o" "$KG/kgdrm_drm.o" "$KG/kgperf.o" "$KG/kgpresent.o"
cat > "$WORK/pc/libdrm.pc" <<EOF
Name: libdrm
Description: kgdrm - panthor uAPI emulated over D3DKMT for KlimtGpu v0.7 (pIMP)
Version: 2.4.125
Cflags: -I$INC/compat -I$INC/kgdrm -DHAVE_KGDRM -idirafter $KMT
Libs: -L$KG/lib -lkgdrm
EOF

# ------------------------------------------------------------------ 6. Mesa cross build
say "6. Mesa cross build (aarch64-w64-mingw32)"
CROSS=$WORK/cross-aarch64-mingw.ini
cat > "$CROSS" <<EOF
[binaries]
c = 'aarch64-w64-mingw32-clang'
cpp = 'aarch64-w64-mingw32-clang++'
ar = 'llvm-ar'
strip = 'llvm-strip'
windres = 'aarch64-w64-mingw32-windres'
pkg-config = 'pkg-config'

[properties]
needs_exe_wrapper = true
pkg_config_libdir = '$WORK/pc'

[built-in options]
# -mno-ms-bitfields: Mesa's packed bitfield structs need the GCC layout (mingw defaults to the MS one).
# The kgdrm compat headers (sys/mman.h, err.h, poll.h, ...) are needed by targets that do not use libdrm too.
c_args = ['-march=armv8.2-a', '-mno-ms-bitfields', '-DHAVE_KGDRM', '-I$INC/compat', '-I$INC/kgdrm']
cpp_args = ['-march=armv8.2-a', '-mno-ms-bitfields', '-DHAVE_KGDRM', '-I$INC/compat', '-I$INC/kgdrm']
# -lpthread: vk_drm_syncobj.c calls sched_yield(), which mingw provides in winpthreads (linked statically).
# -lgdi32 -luser32: kgpresent.c draws the frames into the window
c_link_args = ['-static', '-Wl,--gc-sections', '-lpthread', '-lgdi32', '-luser32']
cpp_link_args = ['-static', '-Wl,--gc-sections', '-lpthread', '-lgdi32', '-luser32']

[host_machine]
system = 'windows'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'
EOF
BW=$WORK/build-win
if [ ! -f "$BW/build.ninja" ]; then
  PKG_CONFIG_LIBDIR=$WORK/pc meson setup "$BW" "$SRC" --cross-file "$CROSS" -Dbuildtype=release \
    -Dvulkan-drivers=panfrost -Dgallium-drivers= -Dplatforms=windows -Dglx=disabled -Degl=disabled \
    -Dgbm=disabled -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Dllvm=disabled \
    -Dmesa-clc=system -Dprecomp-compiler=system -Dmicrosoft-clc=disabled -Dspirv-tools=disabled \
    -Dshader-cache=disabled -Dzlib=disabled -Dzstd=disabled -Dexpat=disabled -Dvalgrind=disabled \
    -Dlibunwind=disabled -Dlmsensors=disabled -Dvideo-codecs= -Dvulkan-layers= -Dtools= \
    -Dbuild-tests=false -Dperfetto=false \
    || die "meson setup (cross) failed - see $BW/meson-logs/meson-log.txt"
else
  # Existing build dir: the cross file is only read at setup, so push the current options explicitly.
  CA="['-march=armv8.2-a', '-mno-ms-bitfields', '-DHAVE_KGDRM', '-I$INC/compat', '-I$INC/kgdrm']"
  LA="['-static', '-Wl,--gc-sections', '-lpthread', '-lgdi32', '-luser32']"
  meson configure "$BW" "-Dc_args=$CA" "-Dcpp_args=$CA" "-Dc_link_args=$LA" "-Dcpp_link_args=$LA" ||
    die "meson configure failed"
fi
# v0.2: libkgdrm.a comes in through pkg-config -l, which ninja does not track: remove the DLL so it is
# relinked against the kgdrm just rebuilt in step 5 (everything else of an earlier build is reused).
rm -f "$BW/src/panfrost/vulkan/libvulkan_panfrost.dll"
ninja -C "$BW" -j "$JOBS" src/panfrost/vulkan/libvulkan_panfrost.dll || die "cross build failed"
DLL=$BW/src/panfrost/vulkan/libvulkan_panfrost.dll
[ -f "$DLL" ] || die "libvulkan_panfrost.dll not produced"
llvm-readobj --coff-exports "$DLL" | grep -q vk_icdGetInstanceProcAddr || die "vk_icdGetInstanceProcAddr not exported"
echo "imports:"; llvm-readobj --coff-imports "$DLL" | grep "Name:" | sort -u

# ------------------------------------------------------------------ 7. vktest
say "7. vktest_panvk_v0_16.exe"
aarch64-w64-mingw32-clang -O2 -std=gnu11 -static -I"$SRC/include" "$HERE/vktest/vktest_panvk_v0_16.c" \
  -o "$WORK/vktest_panvk_v0_16.exe" -lgdi32 -luser32 || die "vktest build failed"

# ------------------------------------------------------------------ 8. Khronos loader + tools
VK_TAG=${VK_TAG:-v1.4.370}
KH=$WORK/khronos-$VK_TAG
if [ "${WITH_LOADER:-1}" = 1 ]; then
  say "8. Khronos $VK_TAG: Vulkan-Headers, Vulkan-Loader (vulkan-1.dll), Vulkan-Tools (vkcube, vulkaninfo)"
  mkdir -p "$KH"
  for r in Vulkan-Headers Vulkan-Loader Vulkan-Tools; do
    [ -d "$KH/$r/.git" ] || git clone --depth 1 --branch "$VK_TAG" "https://github.com/KhronosGroup/$r" "$KH/$r" ||
      die "git clone $r $VK_TAG failed"
  done
  printf '%s\n' \
    'set(CMAKE_SYSTEM_NAME Windows)' \
    'set(CMAKE_SYSTEM_PROCESSOR ARM64)' \
    'set(CMAKE_C_COMPILER aarch64-w64-mingw32-clang)' \
    'set(CMAKE_CXX_COMPILER aarch64-w64-mingw32-clang++)' \
    'set(CMAKE_RC_COMPILER aarch64-w64-mingw32-windres)' \
    'set(CMAKE_EXE_LINKER_FLAGS_INIT "-static")' \
    'set(CMAKE_SHARED_LINKER_FLAGS_INIT "-static")' > "$KH/tc.cmake"
  if [ ! -f "$KH/headers/share/cmake/VulkanHeaders/VulkanHeadersConfig.cmake" ]; then
    cmake -S "$KH/Vulkan-Headers" -B "$KH/Vulkan-Headers/build" -G Ninja -DCMAKE_INSTALL_PREFIX="$KH/headers" &&
      cmake --install "$KH/Vulkan-Headers/build" || die "Vulkan-Headers install failed"
  fi
  if [ ! -f "$KH/loader-build/loader/vulkan-1.dll" ]; then
    cmake -S "$KH/Vulkan-Loader" -B "$KH/loader-build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_TOOLCHAIN_FILE="$KH/tc.cmake" -DVULKAN_HEADERS_INSTALL_DIR="$KH/headers" \
      -DCMAKE_PREFIX_PATH="$KH/headers" -DUPDATE_DEPS=OFF -DBUILD_TESTS=OFF -DUSE_MASM=OFF -DUSE_GAS=OFF ||
      die "loader configure failed"
    ninja -C "$KH/loader-build" || die "loader build failed"
  fi
  echo "vulkan-1.dll imports:"; llvm-readobj --coff-imports "$KH/loader-build/loader/vulkan-1.dll" | grep "Name:" | sort -u
  # v0.12: Vulkan-Tools loads user32.dll (window functions) only under _MSC_VER; with mingw the pointer table
  # stays NULL and vulkaninfo crashes (0xC0000005 reading 0x28) when it creates its surface window.
  VI=$KH/Vulkan-Tools/vulkaninfo/vulkaninfo.cpp
  if ! grep -q "klimtgpu v0.12" "$VI"; then
    sed -i 's|^    if (ConsoleIsExclusive()) ConsoleEnlarge();$|    if (ConsoleIsExclusive()) ConsoleEnlarge();\n#endif\n#if defined(_WIN32) /* klimtgpu v0.12: mingw builds need user32 too */|' "$VI"
    grep -q "klimtgpu v0.12" "$VI" || die "vulkaninfo.cpp patch did not apply"
    rm -f "$KH/tools-build/vulkaninfo/vulkaninfo.exe"
    echo "vulkaninfo.cpp patched (user32 for mingw)"
  fi
  if [ ! -f "$KH/tools-build/cube/vkcube.exe" ] || [ ! -f "$KH/tools-build/vulkaninfo/vulkaninfo.exe" ]; then
    cmake -S "$KH/Vulkan-Tools" -B "$KH/tools-build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_TOOLCHAIN_FILE="$KH/tc.cmake" -DVULKAN_HEADERS_INSTALL_DIR="$KH/headers" \
      -DCMAKE_PREFIX_PATH="$KH/headers" -DUPDATE_DEPS=OFF -DBUILD_TESTS=OFF -DBUILD_ICD=OFF ||
      echo "WARNING: Vulkan-Tools configure failed (vkcube / vulkaninfo will be missing)"
    # vkcube is C, vulkaninfo is C++: built one by one so one failing does not stop the other
    ninja -C "$KH/tools-build" vkcube || echo "WARNING: vkcube build failed"
    ninja -C "$KH/tools-build" vulkaninfo || echo "WARNING: vulkaninfo build failed"
  fi
  for e in cube/vkcube.exe vulkaninfo/vulkaninfo.exe; do
    if [ -f "$KH/tools-build/$e" ]; then
      echo "$e imports:"; llvm-readobj --coff-imports "$KH/tools-build/$e" | grep "Name:" | sort -u
    fi
  done
fi

# ------------------------------------------------------------------ 9. out/
say "9. package"
OUT=$WORK/out/panvk-klimtgpu-win-v0_16
rm -rf "$OUT"; mkdir -p "$OUT"
cp "$DLL" "$WORK/vktest_panvk_v0_16.exe" "$OUT/"
cp "$HERE/scripts/install_panvk_v0_16.cmd" "$HERE/scripts/uninstall_panvk_v0_16.cmd" "$HERE/scripts/test_panvk_v0_16.cmd" "$OUT/"
[ -f "$KH/loader-build/loader/vulkan-1.dll" ] && cp "$KH/loader-build/loader/vulkan-1.dll" "$OUT/"
[ -f "$KH/tools-build/cube/vkcube.exe" ] && cp "$KH/tools-build/cube/vkcube.exe" "$OUT/"
[ -f "$KH/tools-build/vulkaninfo/vulkaninfo.exe" ] && cp "$KH/tools-build/vulkaninfo/vulkaninfo.exe" "$OUT/"
cat > "$OUT/panfrost_icd.json" <<EOF
{
    "file_format_version": "1.0.1",
    "ICD": {
        "library_path": ".\\\\libvulkan_panfrost.dll",
        "api_version": "1.4.335",
        "library_arch": "64"
    }
}
EOF
(cd "$OUT" && sha256sum * > SHA256SUMS.txt)
cat "$OUT/SHA256SUMS.txt"
say "DONE: $OUT"
# v0.2: also copy the result next to this source folder (on Windows when built from /mnt/c/...)
rm -rf "$HERE/panvk-klimtgpu-win-v0_16" && cp -r "$OUT" "$HERE/" && echo "copied to $HERE/panvk-klimtgpu-win-v0_16"
echo "copy that folder to the phone (e.g. C:\\KlimtGpu\\panvk-klimtgpu-win-v0_16) and run test_panvk_v0_16.cmd"
