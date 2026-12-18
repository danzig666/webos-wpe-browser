#!/bin/sh
# Run a command in the build container as the host user.
# /src = project folder (this checkout, or $WPE_SRC), /build = ~/webos-browser-build or $WPE_BUILD_ROOT
# (toolchain, tarballs, buildroot output).
src=${WPE_SRC:-$(cd "$(dirname "$0")/.." && pwd)}
exec docker run --rm -i -u "$(id -u):$(id -g)" -e HOME=/build -e MAKEFLAGS \
  -v "$src":/src -v "${WPE_BUILD_ROOT:-$HOME/webos-browser-build}":/build -w /build \
  webos-browser-build:1 sh -c "$*"
