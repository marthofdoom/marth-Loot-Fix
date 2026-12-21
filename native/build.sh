#!/usr/bin/env bash
# Builds the probe DLL with the local MSVC (msvc-wine) and runs every check that needs no game.
# Nothing is installed anywhere: the result stays in native/build/.
#
# Set before running:
#   MSVC_BIN   folder with cl/link from msvc-wine
#   SF_EXE     Starfield.exe 1.16.244
#   SF_LIB     versionlib-1-16-244-0.bin (Address Library)
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=$HERE/build
MSVC=${MSVC_BIN:?set MSVC_BIN}
SF_EXE=${SF_EXE:?set SF_EXE}
SF_LIB=${SF_LIB:?set SF_LIB}
JOBS=4

mkdir -p "$OUT/tmp"
export TMPDIR=$OUT/tmp WINEDEBUG=-all PATH=$MSVC:$PATH

echo "== offline checks against the exe"
g++ -std=c++20 -O2 -Wall -Wextra -Wno-missing-field-initializers -pthread -I"$HERE/src" -o "$OUT/HostTest" \
	"$HERE/tests/HostTest.cpp" "$HERE/src/AddressLibrary.cpp" "$HERE/src/Seats.cpp" "$HERE/src/PatchBytes.cpp"
"$OUT/HostTest" "$SF_EXE" "$SF_LIB"

echo "== build"
if [ ! -f "$OUT/msvc/build.ninja" ]; then
	nice cmake -S "$HERE" -B "$OUT/msvc" -G Ninja -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_CXX_COMPILER=cl.exe -DCMAKE_ASM_MASM_COMPILER=ml64.exe
fi
nice cmake --build "$OUT/msvc" -j "$JOBS"

echo "== stub test"
wine "$OUT/msvc/StubTest.exe"

echo "== load test (own Wine prefix and home, so its log stays in the build folder)"
RUN=$OUT/loadtest
mkdir -p "$RUN/Data/SFSE/Plugins" "$RUN/home"
cp "$OUT/msvc/LoadTest.exe" "$OUT/msvc/FakeEngineFixes.dll" "$RUN/"
ln -sf "$SF_LIB" "$RUN/Data/SFSE/Plugins/"
(
	export HOME=$RUN/home WINEPREFIX=$RUN/prefix WINEDLLOVERRIDES="winemenubuilder.exe=d;mscoree=d;mshtml=d"
	unset DISPLAY WAYLAND_DISPLAY
	timeout 100 wine "$RUN/LoadTest.exe" "Z:${OUT//\//\\}\\msvc\\StarfieldWornLoot.dll" "Z:${SF_EXE//\//\\}"
)
find "$RUN" -name 'StarfieldWornLoot.log' -exec cp {} "$OUT/loadtest.log" \;
grep 'PROBE READY' "$OUT/loadtest.log"
rm -rf "$OUT/loadtest/prefix"  # over 1 GB, recreated by the next run

echo "== exports and imports"
dumpbin.exe /nologo /exports /dependents "$OUT/msvc/StarfieldWornLoot.dll" | tee "$OUT/dll.txt"
grep -q 'SFSEPlugin_Load' "$OUT/dll.txt" && grep -q 'SFSEPlugin_Version' "$OUT/dll.txt"
if grep -iE '\.dll$' "$OUT/dll.txt" | grep -viE 'KERNEL32|SHELL32|ole32|Dump of file|StarfieldWornLoot'; then
	echo "unexpected import"; exit 1
fi
sha256sum "$OUT/msvc/StarfieldWornLoot.dll"
