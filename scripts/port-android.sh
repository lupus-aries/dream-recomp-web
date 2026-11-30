#!/usr/bin/env bash
# Alvo Android do Recompendium: scripts/port-android.sh <nome> <disco>
# Roda DEPOIS do scripts/port.sh do mesmo <nome>: reusa games/dc_<nome> (config, IP.BIN, binário extraído).
# Compila o <id>_boot com o NDK (render Vulkan + SDL3 + som, igual ao desktop; o NDK traz Vulkan e glslc)
# e monta o APK com a casca comum. Gera build/android-<nome>/<nome>.apk (disco dentro: só da instância
# do dono). Boot ROM opcional como no port.sh. RC_ANDROID_WORK: outro disco para objetos e staging.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
name="$1"; disc="$(realpath "$2")"
id="dc_$name"; game="$root/games/$id"
out="$root/build/android-$name"
aw="${RC_ANDROID_WORK:-$root/build}/android-work-$name"
NDK="$ANDROID_HOME/ndk/27.1.12297006"
host="$root/build/host"
[ -f "$game/$id.toml" ] || { echo "erro: rode scripts/port.sh $name antes" >&2; exit 1; }
shell="$(bash "$root/scripts/android-shell.sh")"

echo "== [1/3] compilando para ARM64 (libmain.so)"
rm -rf "$aw"; mkdir -p "$aw"
cmake -S "$root" -B "$aw/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DANDROID_STL=c++_shared \
  -DCMAKE_PROJECT_INCLUDE="$shell/cmake/rc-android.cmake" -DRC_ANDROID_TARGET="${id}_boot" \
  -DRC_SDL3_SOURCE="$shell/sdl3" -DSDL3_DIR="$shell/cmake/sdl3" \
  -DDREAM_DEV_INTERPRETER=ON -DDREAM_WERROR=OFF -DDREAM_BUILD_TESTS=OFF -DDREAM_RENDERER=ON \
  -DDREAM_HOST_TRANSLATE="$host/translator/dream-translate" > "$aw/android.log" 2>&1 \
  || { grep -A5 'CMake Error' "$aw/android.log" >&2; exit 1; }
grep -q "Vulkan backend enabled" "$aw/android.log" || { echo "erro: o renderizador Vulkan ficou de fora" >&2; exit 1; }
cmake --build "$aw/build" --target "${id}_boot" SDL3-shared --parallel "${JOBS:-$(nproc)}" >> "$aw/android.log" 2>&1 \
  || { grep -m5 -E 'error:|FAILED' "$aw/android.log" >&2; exit 1; }

echo "== [2/3] arquivos do jogo"
st="$aw/stage"; g="$st/assets/game"; mkdir -p "$st/jni/arm64-v8a" "$g/disc" "$g/extracted"
llvm="$NDK/toolchains/llvm/prebuilt/linux-x86_64"
"$llvm/bin/llvm-strip" -o "$st/jni/arm64-v8a/libmain.so" "$aw/build/games/$id/libmain.so"
"$llvm/bin/llvm-strip" -o "$st/jni/arm64-v8a/libSDL3.so" "$aw/build/rc-sdl3/libSDL3.so"
cp "$llvm/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so" "$st/jni/arm64-v8a/"
ext="${disc##*.}"
sed "s#^image *= *.*#image = \"disc/game.$ext\"#" "$game/$id.toml" > "$g/$id.toml"
binary="$(python3 -c 'import sys, tomllib; print(tomllib.load(open(sys.argv[1], "rb"))["binary"]["path"])' "$game/$id.toml")"
mkdir -p "$g/$(dirname "$binary")"; cp "$game/$binary" "$g/$binary"
cp "$game/extracted/IP.BIN" "$g/extracted/"
[ -f "$game/symbols.tsv" ] && cp "$game/symbols.tsv" "$g/"
cp "$disc" "$g/disc/game.$ext"
args="--config|$id.toml|--window|--vmu|vmu.bin"
for b in "${DC_BIOS:-}" "$(dirname "$disc")/bios/dc_boot.bin" "$root/bios/dc_boot.bin"; do
  if [ -n "$b" ] && [ -f "$b" ]; then mkdir -p "$g/bios"; cp "$b" "$g/bios/dc_boot.bin"; args="$args|--bios|bios/dc_boot.bin"; break; fi
done

echo "== [3/3] APK"
bash "$shell/build-apk.sh" --out "$out/$name.apk" --app-id "dev.recompendium.dc.$name" \
  --title "$(grep -m1 -E '^title *=' "$game/$id.toml" | sed -E 's/^title *= *"([^"]*)".*/\1/' || echo "$name")" \
  --sdl 3 --sdl-java "$shell/sdl3/android-project/app/src/main/java" --libs "SDL3,main" \
  --jni "$st/jni" --assets "$st/assets" --args "$args" --pad dc --log "$aw/gradle.log"
rm -rf "$aw"
echo "== pronto: $out/$name.apk"
