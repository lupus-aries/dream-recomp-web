#!/usr/bin/env bash
# Recompendium "web-recomp" contract: prepares a fresh checkout (submodule, the host translator and
# libchdr, the Emscripten SDK). Safe to run again.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
EMSDK="${EMSDK:-$root/tools/emsdk}"
EMSDK_VERSION="7.0.1"
git -C "$root" submodule update --init --recursive
if [ ! -f "$EMSDK/emsdk_env.sh" ]; then
  echo "== installing Emscripten SDK $EMSDK_VERSION in $EMSDK"
  git clone -q https://github.com/emscripten-core/emsdk.git "$EMSDK"
  "$EMSDK/emsdk" install "$EMSDK_VERSION"
  "$EMSDK/emsdk" activate "$EMSDK_VERSION"
fi
# Host build: dream-translate (run at build time by the web build) and libchdr (for dcdisc).
cmake -S "$root" -B "$root/build/host" -DCMAKE_BUILD_TYPE=Release -DDREAM_BUILD_TESTS=OFF \
  -DDREAM_RENDERER=OFF -DDREAM_WERROR=OFF -DCMAKE_DISABLE_FIND_PACKAGE_SDL3=ON > /dev/null
cmake --build "$root/build/host" --parallel --target dream-translate chdr > /dev/null
echo "== ready"
