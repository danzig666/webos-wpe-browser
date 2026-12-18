#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SwiftTV: first engine build on a clean machine. tools/build-softfp-jit.sh assumes ~/webos-browser-build already
# holds the cross toolchain (x-tools) and a Buildroot checkout; this script makes both (NOTES.md, 2026-11-09/10)
# and then runs the softfp JIT build. Local only: no device commands.
#   bash tools/bootstrap-engine.sh start     detached container: toolchain -> Buildroot checkout -> WebKit -> stage
#   bash tools/bootstrap-engine.sh status
#   WPEB_NO_LLVM=1 bash tools/bootstrap-engine.sh start    the same without LLVM and Mesa's llvmpipe driver
# The softfp engine draws with the TV's GPU and ships no Mesa (tools/stage-engine.sh); Mesa is in the tree only for
# EGL/GLES headers and link targets, which its softpipe driver provides just as well. Leaving LLVM out saves two
# LLVM builds (host and target, hours on four cores) and changes nothing in the default package. It does rule out
# STAGE_MESA=1 (the software-rendering package): build with the full configuration for that.
# Needs the image first: docker build -t webos-browser-build:1 docker/
# Log: $WPE_BUILD_ROOT/br-jit.log, status: $WPE_BUILD_ROOT/br-jit.status (shared with build-softfp-jit.sh).
set -euo pipefail
project=$(cd "$(dirname "$0")/.." && pwd)
build_root=${WPE_BUILD_ROOT:-$HOME/webos-browser-build}
container=webos-wpe-softfp-jit-build
tuple=arm-webos-linux-gnueabi
# Buildroot master as upstream used it (NOTES.md: wpewebkit 2.50.5, libwpe 1.16.3, libsoup3 3.7.3, ICU 78.2).
buildroot_rev=${BUILDROOT_REV:-cdd3776b}
buildroot_url=${BUILDROOT_URL:-https://gitlab.com/buildroot.org/buildroot.git}
case "${1:-status}" in
  start)
    if docker ps --format '{{.Names}}' | grep -qx "$container"; then echo "already running" >&2; exit 1; fi
    mkdir -p "$build_root"
    printf 'starting\n' > "$build_root/br-jit.status"
    docker run --detach --rm --name "$container" --user "$(id -u):$(id -g)" -e HOME=/build \
      -e BUILDROOT_REV="$buildroot_rev" -e BUILDROOT_URL="$buildroot_url" -e WPEB_NO_LLVM="${WPEB_NO_LLVM:-}" \
      -v "$project:/src" -v "$build_root:/build" -w /build webos-browser-build:1 \
      bash /src/tools/bootstrap-engine.sh inside ;;
  inside)
    exec >> /build/br-jit.log 2>&1
    trap 'result=$?; [ "$result" = 0 ] || printf "exit=%d\n" "$result" > /build/br-jit.status' EXIT
    echo "== $(date) bootstrap start"
    if [ ! -x "/build/x-tools/$tuple/bin/$tuple-gcc" ]; then
      printf 'toolchain\n' > /build/br-jit.status
      mkdir -p /build/ctng /build/tarballs
      cp /src/toolchain/ct-ng.defconfig /build/ctng/defconfig
      (cd /build/ctng && ct-ng defconfig && ct-ng build.4)
      # crosstool-ng's scratch tree is ~17 GB and not needed again.
      rm -rf /build/ctng-work
    fi
    # linux/dma-buf.h appeared in Linux 4.6; WebKit's GBM code includes it (NOTES.md). The sysroot is read-only.
    inc="/build/x-tools/$tuple/$tuple/sysroot/usr/include/linux"
    if [ ! -f "$inc/dma-buf.h" ]; then
      chmod u+w "$inc"
      cp /src/toolchain/extra-headers/linux/dma-buf.h "$inc/"
      chmod u-w "$inc"
    fi
    if [ ! -f /build/buildroot/Makefile ]; then
      printf 'buildroot-clone\n' > /build/br-jit.status
      git clone "$BUILDROOT_URL" /build/buildroot
      git -C /build/buildroot checkout --detach "$BUILDROOT_REV"
    fi
    echo "== buildroot $(git -C /build/buildroot rev-parse HEAD)"
    if [ -n "${WPEB_NO_LLVM:-}" ]; then
      grep -v -E '^BR2_PACKAGE_MESA3D_LLVM=|^BR2_PACKAGE_MESA3D_GALLIUM_DRIVER_LLVMPIPE=' \
        /src/buildroot-external/configs/webos_browser_defconfig > /build/webos_browser_nollvm_defconfig
      export WPEB_DEFCONFIG=/build/webos_browser_nollvm_defconfig
      echo "== configuration without LLVM: $WPEB_DEFCONFIG"
    fi
    # From here on build-softfp-jit.sh writes the status and the log.
    trap - EXIT
    exec bash /src/tools/build-softfp-jit.sh inside ;;
  status)
    cat "$build_root/br-jit.status" 2>/dev/null || true
    tr '\r' '\n' < "$build_root/br-jit.log" 2>/dev/null | grep -a -E '^>>>|^\[[0-9]+/[0-9]+\]|^\[(INFO|EXTRA|ERROR)|PASS|rror' | tail -n 3 | cut -c1-200 || true ;;
  *) echo 'usage: bash tools/bootstrap-engine.sh start|status' >&2; exit 2 ;;
esac
