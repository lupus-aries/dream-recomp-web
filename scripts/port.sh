#!/usr/bin/env bash
# Recompendium "web-recomp" contract: scripts/port.sh <name> <disc> -> build/web-<name>/ (index.html,
# dcweb.js, <name>_boot.js/.wasm). The disc (.chd, .cdi or .gdi) is not copied: the page reads it by
# HTTP range from ?disc=, or from disc/game.chd next to it when opened on its own.
#
# A title with a config in games/ (matched by the product number in IP.BIN) uses it. Any other disc
# gets the config `dcdisc new-game` writes, and the development interpreter covers whatever static
# discovery did not reach: that is the generic path, slower where it interprets, never a stop.
#
# The boot ROM is optional (titles draw system text with its font): $DC_BIOS, else
# <disc folder>/bios/dc_boot.bin, else bios/dc_boot.bin.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
name="$1"; disc="$(realpath "$2")"
[[ "$name" =~ ^[A-Za-z0-9_]+$ ]] || { echo "name must be [A-Za-z0-9_]: $name" >&2; exit 1; }
EMSDK="${EMSDK:-$root/tools/emsdk}"
host="$root/build/host"
# The id names C++ units and a CMake target, so it cannot start with a digit (the hub's ids can).
id="dc_$name"
game="$root/games/$id"
out="$root/build/web-$name"
dcdisc() { DCDISC_LIBCHDR="$host/third_party/libchdr/libchdr.so" PYTHONPATH="$root/tools/dcdisc" python3 -m dcdisc "$@"; }

echo "== reading the disc"
rm -rf "$game"
mkdir -p "$game"
dcdisc extract "$disc" "$game/extracted"
product="$(python3 - "$game/extracted/IP.BIN" <<'PY'
import sys
ip = open(sys.argv[1], 'rb').read()
print(ip[0x40:0x4A].decode('ascii', 'replace').strip())
PY
)"
echo "== product $product"

known=""
for t in "$root"/games/*/*.toml; do
  [ "$(dirname "$t")" = "$game" ] && continue
  if grep -Eq "^product *= *\"$product\"" "$t"; then known="$(dirname "$t")"; break; fi
done
if [ -n "$known" ]; then
  echo "== config from games/$(basename "$known")"
  sed "s/^id *= *\".*\"/id = \"$id\"/" "$known/$(basename "$known").toml" > "$game/$id.toml"
  [ -f "$known/symbols.tsv" ] && cp "$known/symbols.tsv" "$game/"
else
  echo "== no config for $product: generating one (generic path, interpreter fills the gaps)"
  dcdisc new-game "$disc" "$id" --dir "$root/games" --no-extract --force --brief
fi
# The web build reads the disc through /dcdisc (render/web, mount_web_disc in boot_main.cpp).
sed -i 's#^image *= *.*#image = "/dcdisc/game.chd"#' "$game/$id.toml"
printf 'dream_add_game(%s TITLE "%s")\n' "$id" "$name" > "$game/CMakeLists.txt"

bios=""
for b in "${DC_BIOS:-}" "$(dirname "$disc")/bios/dc_boot.bin" "$root/bios/dc_boot.bin"; do
  if [ -n "$b" ] && [ -f "$b" ]; then bios="$b"; break; fi
done
binary="$(python3 -c 'import sys, tomllib; print(tomllib.load(open(sys.argv[1], "rb"))["binary"]["path"])' "$game/$id.toml")"
embed=(--embed-file="$game/$id.toml@/game/$id.toml"
       --embed-file="$game/$binary@/game/$binary"
       --embed-file="$game/extracted/IP.BIN@/game/extracted/IP.BIN")
[ -f "$game/symbols.tsv" ] && embed+=(--embed-file="$game/symbols.tsv@/game/symbols.tsv")
[ -n "$bios" ] && embed+=(--embed-file="$bios@/bios/dc_boot.bin")

echo "== building"
# shellcheck disable=SC1091
source "$EMSDK/emsdk_env.sh" > /dev/null 2>&1
flags="-pthread -fwasm-exceptions -sWASM_LEGACY_EXCEPTIONS=0"
link="$flags -sWASMFS -sPROXY_TO_PTHREAD -sINITIAL_MEMORY=768MB -sSTACK_SIZE=8MB \
-sDEFAULT_PTHREAD_STACK_SIZE=8MB -sENVIRONMENT=web,worker -sEXIT_RUNTIME=1 \
-sEXPORTED_FUNCTIONS=_main,_dcweb_input,_dcweb_frame,_dcweb_audio \
-sEXPORTED_RUNTIME_METHODS=ENV,HEAPU8,HEAPU32,HEAPF32 ${embed[*]}"
bdir="$root/build/wasm-$name"
emcmake cmake -S "$root" -B "$bdir" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DDREAM_DEV_INTERPRETER=ON -DDREAM_WERROR=OFF -DDREAM_BUILD_TESTS=OFF -DDREAM_RENDERER=ON \
  -DDREAM_HOST_TRANSLATE="$host/translator/dream-translate" \
  "-DCMAKE_C_FLAGS=$flags" "-DCMAKE_CXX_FLAGS=$flags" "-DCMAKE_EXE_LINKER_FLAGS=$link" > /dev/null
cmake --build "$bdir" --target "${id}_boot" --parallel "${JOBS:-$(nproc)}"

rm -rf "$out"; mkdir -p "$out"
cp "$bdir/games/$id/${id}_boot."{js,wasm} "$root/render/web/shell/dcweb.js" "$out/"
title="$(python3 - "$game/extracted/IP.BIN" <<'PY'
import sys, html
ip = open(sys.argv[1], 'rb').read()
print(html.escape(ip[0x80:0x100].decode('ascii', 'replace').strip()))
PY
)"
sed -e "s|@TITLE@|$title|; s|@ID@|$id|g; s|@BIOS@|${bios:+1}|" "$root/render/web/shell/index.html" > "$out/index.html"
echo "== done: $out"
