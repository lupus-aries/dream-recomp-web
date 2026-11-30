#!/usr/bin/env bash
# Alvo Linux do Recompendium: scripts/port-linux.sh <nome> <disco>
# Roda DEPOIS do scripts/port.sh do mesmo <nome>: reusa games/dc_<nome> (config, IP.BIN, binário extraído).
# Compila o <id>_boot desktop (render Vulkan + SDL3 + som do sistema) para x86_64.
# Gera build/linux-<nome>/<nome>.tar.gz (disco dentro: só da instância do dono). Boot ROM opcional como no
# port.sh. RC_LINUX_WORK: outro disco para os objetos.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
name="$1"; disc="$(realpath "$2")"
id="dc_$name"; game="$root/games/$id"
out="$root/build/linux-$name"
lw="${RC_LINUX_WORK:-$root/build}/linux-work-$name"
host="$root/build/host"
[ -f "$game/$id.toml" ] || { echo "erro: rode scripts/port.sh $name antes" >&2; exit 1; }

echo "== [1/2] compilando para x86_64"
rm -rf "$lw"; mkdir -p "$lw"
cmake -S "$root" -B "$lw/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DDREAM_DEV_INTERPRETER=ON -DDREAM_WERROR=OFF -DDREAM_BUILD_TESTS=OFF -DDREAM_RENDERER=ON \
  -DDREAM_HOST_TRANSLATE="$host/translator/dream-translate" > "$lw/linux.log" 2>&1 \
  || { grep -A5 'CMake Error' "$lw/linux.log" >&2; exit 1; }
grep -q "Vulkan backend enabled" "$lw/linux.log" || { echo "erro: o renderizador Vulkan ficou de fora (falta Vulkan, SDL3 ou glslc)" >&2; exit 1; }
cmake --build "$lw/build" --target "${id}_boot" --parallel "${JOBS:-$(nproc)}" >> "$lw/linux.log" 2>&1 \
  || { grep -m5 -E 'error:|FAILED' "$lw/linux.log" >&2; exit 1; }

echo "== [2/2] pacote"
g="$out/$name"
rm -rf "$out"; mkdir -p "$g/disc" "$g/extracted"
strip -o "$g/${id}_boot" "$(find "$lw/build/games/$id" -maxdepth 1 -type f -name "${id}_boot" | head -1)"
# shaders compilados ficam ao lado do executável no build desktop
find "$lw/build/games/$id" -maxdepth 1 -name '*.spv' -exec cp {} "$g/" \;
ext="${disc##*.}"
sed "s#^image *= *.*#image = \"disc/game.$ext\"#" "$game/$id.toml" > "$g/$id.toml"
binary="$(python3 -c 'import sys, tomllib; print(tomllib.load(open(sys.argv[1], "rb"))["binary"]["path"])' "$game/$id.toml")"
mkdir -p "$g/$(dirname "$binary")"; cp "$game/$binary" "$g/$binary"
cp "$game/extracted/IP.BIN" "$g/extracted/"
[ -f "$game/symbols.tsv" ] && cp "$game/symbols.tsv" "$g/"
cp "$disc" "$g/disc/game.$ext"
args="--config $id.toml --window --vmu vmu.bin"
for b in "${DC_BIOS:-}" "$(dirname "$disc")/bios/dc_boot.bin" "$root/bios/dc_boot.bin"; do
  if [ -n "$b" ] && [ -f "$b" ]; then mkdir -p "$g/bios"; cp "$b" "$g/bios/dc_boot.bin"; args="$args --bios bios/dc_boot.bin"; break; fi
done
printf '#!/bin/sh\ncd "$(dirname "$0")" && exec ./%s %s "$@"\n' "${id}_boot" "$args" > "$g/$name"
chmod +x "$g/$name"
tar -C "$out" -czf "$out/$name.tar.gz" "$name"
rm -rf "$lw" "$g"
echo "== pronto: $out/$name.tar.gz"
