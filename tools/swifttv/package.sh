#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SwiftTV: build the IPK and verify what is in it. From the repository root (Linux or WSL), with the webOS NDK
# (WEBOS_NDK, or ~/webos-ndk/arm-webos-linux-gnueabi_sdk-buildroot) and, for a complete package, a staged engine
# (tools/bootstrap-engine.sh; build/engine-stage-jit/engine).
#   bash tools/swifttv/package.sh             complete package: fails when no engine is staged
#   bash tools/swifttv/package.sh --ui-only   UI without an engine (shows "engine not found" on the TV; for UI work)
# Output: browser/build/webos-release/dist/<app id>_<version>_arm.ipk, and next to it <ipk>.manifest.txt (contents,
# sizes, modes) and <ipk>.sha256. Installs nothing.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
appid=${SWIFTTV_APPID:-org.swifttv.c3}
require=ON
[ "${1:-}" = "--ui-only" ] && require=OFF
source "$root/third_party/webos-native-app-kit/tools/common.sh"
export WNK_KIT_DIR="$KIT_ROOT"
resolve_ndk
cd "$root/browser"
cmake --preset webos-release -DSWIFTTV_REQUIRE_ENGINE=$require -DSWIFTTV_APPID="$appid" \
    ${WPEB_ENGINE_STAGE:+-DWPEB_ENGINE_STAGE="$WPEB_ENGINE_STAGE"} > build/package-configure.log 2>&1 ||
    { tail -n 20 build/package-configure.log; exit 1; }
grep -E 'wpebrowser: ' build/package-configure.log || true
cmake --build --preset webos-release -j"$(nproc)" > build/package-build.log 2>&1 || { tail -n 40 build/package-build.log; exit 1; }
cmake --build --preset webos-release --target wnk-ipks >> build/package-build.log 2>&1 || { tail -n 60 build/package-build.log; exit 1; }
grep -E 'check-package: ' build/package-build.log || true
ipk=$(ls -t "build/webos-release/dist/${appid}"_*_arm.ipk | head -n 1)
python3 "$root/tools/swifttv/verify-ipk.py" "$ipk" --appid "$appid" $([ $require = ON ] && echo --engine)
sha256sum "$ipk" | tee "$ipk.sha256"
echo "package: $ipk"
