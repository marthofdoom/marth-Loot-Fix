#!/usr/bin/env bash
# Builds marthLootFix.dll with the local MSVC (msvc-wine) and runs every check that needs no running game
# (Docs/PLAN-V1.md section 9). Nothing is installed anywhere: the result stays in native/build/.
#
# Set before running:
#   MSVC_BIN   folder with cl/link from msvc-wine
#   SF_EXE     Starfield.exe 1.16.244
#   SF_LIB     versionlib-1-16-244-0.bin (Address Library)
#   SF_ESM     Starfield.esm (default: Data/Starfield.esm next to SF_EXE)
# Optional:
#   LOOTFIX_PROBE=1  also build the log-only probe DLL and run its stub test
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/.." && pwd)
OUT=$HERE/build
MSVC=${MSVC_BIN:?set MSVC_BIN}
SF_EXE=${SF_EXE:?set SF_EXE}
SF_LIB=${SF_LIB:?set SF_LIB}
SF_ESM=${SF_ESM:-$(dirname "$SF_EXE")/Data/Starfield.esm}
PROBE=${LOOTFIX_PROBE:-0}
INI=$ROOT/dist/Data/SFSE/Plugins/marthLootFix.ini
JOBS=4

mkdir -p "$OUT/tmp"
export TMPDIR=$OUT/tmp WINEDEBUG=-all PATH=$MSVC:$PATH

echo "== guards"
# Engine Fixes owns the Actor mask vtable slot. Only Patch.h may name it (to refuse it); the probe may read it.
# (HostTest checks the seat table against it; the plugin's own sources must not name it at all.)
if grep -rniE '4CB9BE8|451614' "$HERE/src" --include='*.cpp' --include='*.h' --include='*.inc' --include='*.asm' \
	| grep -v '^'"$HERE"'/src/probe/' | grep -v '^'"$HERE"'/src/Patch.h:'; then
	echo "FAIL the mask vtable slot is named outside Patch.h"; exit 1
fi
echo "ok   the mask vtable slot 0x4CB9BE8 is named only by its guard"
# MIT only: the one third-party header is SFSE's PluginAPI.h.
if grep -rhoE '#include *[<"][^>"]+[>"]' "$HERE/src" --include='*.cpp' --include='*.h' --exclude-dir=probe | sort -u \
	| grep -vE '"(AddressLibrary|Clothes|Eligible|Engine|Events|Game|IdTable|Log|Loot|LootSearch|MaskFix|MaskRule|Patch|Queue|RetryList|SeatCheck|Seats|SellPerk|Settings|Strip|SuitFamily|SuitFamilies|Version|PluginAPI)\.(h|inc)"' \
	| grep -vE '<[a-z_]+>|<(Windows|ShlObj|intrin)\.h>'; then
	echo "FAIL an include that is not ours, SFSE's PluginAPI.h, Windows or the C++ library"; exit 1
fi
echo "ok   includes: own files, SFSE PluginAPI.h (MIT), Windows and the C++ library only"
if grep -rniE 'commonlib|/home/|/mnt/' "$HERE/src" "$HERE/tests" "$ROOT/README.md" "$INI" | grep -v '/probe/'; then
	echo "FAIL a CommonLib reference or a personal path in the sources"; exit 1
fi
echo "ok   no CommonLib reference and no local path in the sources"

echo "== suit families and shipped INI against Starfield.esm"
python3 -I "$ROOT/tools/suitfamilies/gen_suit_families.py" "$SF_ESM" --check --ini "$INI"

echo "== optional sell-price plugin: generate and verify against Starfield.esm"
python3 -I "$ROOT/tools/sellprice/generate.py" "$SF_ESM" > "$OUT/sellprice-generate.txt" || { cat "$OUT/sellprice-generate.txt"; exit 1; }
python3 -I "$ROOT/tools/sellprice/verify.py" "$SF_ESM" > "$OUT/sellprice-verify.txt" || { grep -E 'FAIL|RESULT' "$OUT/sellprice-verify.txt"; exit 1; }
grep -c '^PASS' "$OUT/sellprice-verify.txt" | sed 's/^/ok   sell-price plugin checks passed: /'
tail -n 1 "$OUT/sellprice-verify.txt"

echo "== offline checks against the exe"
g++ -std=c++20 -O2 -Wall -Wextra -Werror -Wno-missing-field-initializers -pthread -I"$HERE/src" -o "$OUT/HostTest" \
	"$HERE/tests/HostTest.cpp" "$HERE/src/AddressLibrary.cpp" "$HERE/src/SeatCheck.cpp" "$HERE/src/Seats.cpp" "$HERE/src/PatchBytes.cpp" \
	"$HERE/src/Eligible.cpp" "$HERE/src/LootSearch.cpp" "$HERE/src/Settings.cpp" "$HERE/src/SuitFamily.cpp"
"$OUT/HostTest" "$SF_EXE" "$SF_LIB" "$INI" > "$OUT/hosttest.txt" || { cat "$OUT/hosttest.txt"; exit 1; }
grep -c '^ok' "$OUT/hosttest.txt" | sed 's/^/ok   host test checks passed: /'
tail -n 1 "$OUT/hosttest.txt"

echo "== build"
if [ ! -f "$OUT/msvc/build.ninja" ]; then
	nice cmake -S "$HERE" -B "$OUT/msvc" -G Ninja -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_CXX_COMPILER=cl.exe -DCMAKE_ASM_MASM_COMPILER=ml64.exe
fi
nice cmake -S "$HERE" -B "$OUT/msvc" -DLOOTFIX_PROBE=$([ "$PROBE" = 1 ] && echo ON || echo OFF) > /dev/null
nice cmake --build "$OUT/msvc" -j "$JOBS"

if [ "$PROBE" = 1 ]; then
	echo "== probe stub test"
	wine "$OUT/msvc/StubTest.exe"
fi

echo "== load test (own Wine prefix and home, so its log stays in the build folder)"
RUN=$OUT/loadtest
rm -rf "$RUN"
mkdir -p "$RUN/Data/SFSE/Plugins" "$RUN/home"
cp "$OUT/msvc/LoadTest.exe" "$OUT/msvc/FakeEngineFixes.dll" "$RUN/"
ln -sf "$SF_LIB" "$RUN/Data/SFSE/Plugins/"
(
	export HOME=$RUN/home WINEPREFIX=$RUN/prefix WINEDLLOVERRIDES="winemenubuilder.exe=d;mscoree=d;mshtml=d"
	unset DISPLAY WAYLAND_DISPLAY
	timeout 150 wine "$RUN/LoadTest.exe" "Z:${OUT//\//\\}\\msvc\\marthLootFix.dll" "Z:${SF_EXE//\//\\}"
) | tee "$OUT/loadtest.txt"
find "$RUN" -name 'marthLootFix.log' -exec cp {} "$OUT/loadtest.log" \;
rm -rf "$RUN/prefix"  # over 1 GB, recreated by the next run
grep -q 'LoadTest: 0 failure(s)' "$OUT/loadtest.txt" || { echo "FAIL load test"; exit 1; }
grep 'READY' "$OUT/loadtest.log"

echo "== exports and imports"
dumpbin.exe /nologo /exports /dependents "$OUT/msvc/marthLootFix.dll" | tr -d '\r' > "$OUT/dll.txt"
grep -q 'SFSEPlugin_Load' "$OUT/dll.txt" && grep -q 'SFSEPlugin_Version' "$OUT/dll.txt"
if grep -iE '\.dll$' "$OUT/dll.txt" | grep -viE 'KERNEL32|SHELL32|ole32|Dump of file|marthLootFix'; then
	echo "FAIL unexpected import"; exit 1
fi
echo "ok   exports SFSEPlugin_Load and SFSEPlugin_Version; imports KERNEL32, SHELL32 and ole32 only"
sha256sum "$OUT/msvc/marthLootFix.dll"
