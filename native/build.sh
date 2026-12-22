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
#   LOOTFIX_DEV_SELFTEST=0  skip the dev-build self-test DLL (built by default into build/msvc-dev, never shipped)
#   LOOTFIX_RELEASE_BASE=<commit>  also prove the release translation units token-identical to that commit's
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/.." && pwd)
OUT=$HERE/build
MSVC=${MSVC_BIN:?set MSVC_BIN}
SF_EXE=${SF_EXE:?set SF_EXE}
SF_LIB=${SF_LIB:?set SF_LIB}
SF_ESM=${SF_ESM:-$(dirname "$SF_EXE")/Data/Starfield.esm}
PROBE=${LOOTFIX_PROBE:-0}
DEV=${LOOTFIX_DEV_SELFTEST:-1}
RELEASE_BASE=${LOOTFIX_RELEASE_BASE:-}
INI=$ROOT/dist/Data/SFSE/Plugins/marthLootFix.ini
JOBS=4

mkdir -p "$OUT/tmp"
export TMPDIR=$OUT/tmp WINEDEBUG=-all PATH=$MSVC:$PATH

echo "== guards"
# Engine Fixes owns the Actor mask vtable slot. Only Patch.h may name it (to refuse it); the probe may read it.
# (HostTest checks the seat table against it; the plugin's own sources must not name it at all.)
if grep -rniE '4CB9BE8|451614' "$HERE/src" "$HERE/selftest" --include='*.cpp' --include='*.h' --include='*.inc' --include='*.asm' \
	| grep -v '^'"$HERE"'/src/probe/' | grep -v '^'"$HERE"'/src/Patch.h:'; then
	echo "FAIL the mask vtable slot is named outside Patch.h"; exit 1
fi
echo "ok   the mask vtable slot 0x4CB9BE8 is named only by its guard"
# MIT only: the one third-party header is SFSE's PluginAPI.h.
if grep -rhoE '#include *[<"][^>"]+[>"]' "$HERE/src" "$HERE/selftest" --include='*.cpp' --include='*.h' --exclude-dir=probe | sort -u \
	| grep -vE '"(AddressLibrary|Clothes|ClothesWatch|Eligible|Engine|Events|FrameGate|Game|IdTable|LoadEpoch|LoadWatch|Log|Loot|LootSearch|MaskFix|MaskRule|Patch|Queue|RetryList|SeatCheck|Seats|SellPerk|Settings|Strip|SuitFamily|SuitFamilies|Version|PluginAPI|SelfTest|SelfTest_internal|StTable)\.(h|inc)"' \
	| grep -vE '<[a-z_]+>|<(Windows|ShlObj|TlHelp32|intrin)\.h>'; then
	echo "FAIL an include that is not ours, SFSE's PluginAPI.h, Windows or the C++ library"; exit 1
fi
echo "ok   includes: own files, SFSE PluginAPI.h (MIT), Windows and the C++ library only"
if grep -rniE 'commonlib|/home/|/mnt/' "$HERE/src" "$HERE/selftest" "$HERE/tests" "$ROOT/README.md" "$INI" | grep -v '/probe/'; then
	echo "FAIL a CommonLib reference or a personal path in the sources"; exit 1
fi
echo "ok   no CommonLib reference and no local path in the sources"
# The self-test is reached from the plugin sources only through `#ifdef LOOTFIX_DEV_SELFTEST` blocks (no #else, no
# #ifndef, no `#if defined`), and nothing outside those blocks names it (Docs/PLAN-SELFTEST.md 1, 11 item 6).
if grep -rn 'LOOTFIX_DEV_SELFTEST' "$HERE/src" --exclude-dir=probe | grep -vE ':[0-9]+:#ifdef LOOTFIX_DEV_SELFTEST$'; then
	echo "FAIL the self-test macro is used other than as a plain #ifdef in the plugin sources"; exit 1
fi
STRIP=$OUT/pp/strip
rm -rf "$OUT/pp"
mkdir -p "$STRIP"
cp -r "$HERE/src" "$STRIP/src"
rm -rf "$STRIP/src/probe"
ln -s "$HERE/third_party" "$STRIP/third_party"
for f in "$STRIP"/src/*; do
	awk '
		/^[ \t]*#[ \t]*ifdef[ \t]+LOOTFIX_DEV_SELFTEST[ \t]*$/ { if (depth) bad = 1; depth = 1; nest = 0; next }
		depth && /^[ \t]*#[ \t]*if/ { nest++; next }
		depth && /^[ \t]*#[ \t]*(else|elif)/ { if (!nest) bad = 1; next }
		depth && /^[ \t]*#[ \t]*endif/ { if (nest) { nest--; next } depth = 0; next }
		depth { next }
		{ print }
		END { if (bad || depth) exit 1 }' "$f" > "$f.tmp" || { echo "FAIL unbalanced or #else self-test block in ${f##*/}"; exit 1; }
	mv "$f.tmp" "$f"
done
if grep -rniE 'selftest' "$STRIP/src"; then
	echo "FAIL a plugin source names the self-test outside an #ifdef LOOTFIX_DEV_SELFTEST block"; exit 1
fi
echo "ok   plugin sources reach the self-test only inside #ifdef LOOTFIX_DEV_SELFTEST blocks"
# The release runs its jobs in the frame seat S10, not in an SFSE task (Docs/PLAN-THREADING.md 7.3 item 2).
if grep -rnE 'AddTaskPermanent|kInterface_Task|SFSETaskInterface' "$STRIP/src"; then
	echo "FAIL a release source uses the SFSE task interface outside an #ifdef LOOTFIX_DEV_SELFTEST block"; exit 1
fi
echo "ok   release sources name no SFSE task outside the self-test blocks (the jobs run in the frame seat S10)"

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
	"$HERE/src/Eligible.cpp" "$HERE/src/LootSearch.cpp" "$HERE/src/Settings.cpp" "$HERE/src/SuitFamily.cpp" \
	-I"$HERE/selftest" "$HERE/selftest/Seats.cpp"
"$OUT/HostTest" "$SF_EXE" "$SF_LIB" "$INI" > "$OUT/hosttest.txt" || { cat "$OUT/hosttest.txt"; exit 1; }
grep -c '^ok' "$OUT/hosttest.txt" | sed 's/^/ok   host test checks passed: /'
tail -n 1 "$OUT/hosttest.txt"

echo "== build (release)"
if [ ! -f "$OUT/msvc/build.ninja" ]; then
	nice cmake -S "$HERE" -B "$OUT/msvc" -G Ninja -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_CXX_COMPILER=cl.exe -DCMAKE_ASM_MASM_COMPILER=ml64.exe
fi
# The release configure never turns the self-test on.
nice cmake -S "$HERE" -B "$OUT/msvc" -DLOOTFIX_PROBE=$([ "$PROBE" = 1 ] && echo ON || echo OFF) -DLOOTFIX_DEV_SELFTEST=OFF > /dev/null
nice cmake --build "$OUT/msvc" -j "$JOBS"

if [ "$PROBE" = 1 ]; then
	echo "== probe stub test"
	wine "$OUT/msvc/StubTest.exe"
fi

# Loads a DLL into the stand-in for the game. $1 = build folder, $2 = log name.
load_test() {
	local RUN=$OUT/loadtest
	rm -rf "$RUN"
	mkdir -p "$RUN/Data/SFSE/Plugins" "$RUN/home"
	cp "$1/LoadTest.exe" "$1/FakeEngineFixes.dll" "$RUN/"
	ln -sf "$SF_LIB" "$RUN/Data/SFSE/Plugins/"
	(
		export HOME=$RUN/home WINEPREFIX=$RUN/prefix WINEDLLOVERRIDES="winemenubuilder.exe=d;mscoree=d;mshtml=d"
		unset DISPLAY WAYLAND_DISPLAY
		timeout 150 wine "$RUN/LoadTest.exe" "Z:${1//\//\\}\\marthLootFix.dll" "Z:${SF_EXE//\//\\}"
	) | tee "$OUT/$2.txt"
	WINEPREFIX=$RUN/prefix wineserver -w 2> /dev/null || true  # the prefix is written until its wineserver exits
	find "$RUN" -name 'marthLootFix.log' -exec cp {} "$OUT/$2.log" \;
	rm -rf "$RUN/prefix"  # over 1 GB, recreated by the next run
	grep -q 'LoadTest: 0 failure(s)' "$OUT/$2.txt" || { echo "FAIL load test"; exit 1; }
	grep 'READY' "$OUT/$2.log"
	grep -q 'marth Loot Fix READY: all 7 seats installed, 12 engine ranges vanilla' "$OUT/$2.log" \
		&& grep -q 'checks: 41 seats and 12 ranges, 0 refused' "$OUT/$2.log" \
		&& grep -q 'seat verified S10 main-loop pass: command-queue run call: id 99406, 0x1888504' "$OUT/$2.log" \
		&& grep -q 'installed S10 main-loop pass: command-queue run call at 0x1888504' "$OUT/$2.log" \
		|| { echo "FAIL the load log does not show S10 verified and installed with 7 seats, 41 table rows and 12 ranges"; exit 1; }
}

# Exports and imports of a DLL. $1 = DLL, $2 = output file.
dll_check() {
	dumpbin.exe /nologo /exports /dependents "$1" | tr -d '\r' > "$2"
	grep -q 'SFSEPlugin_Load' "$2" && grep -q 'SFSEPlugin_Version' "$2"
	if grep -iE '\.dll$' "$2" | grep -viE 'KERNEL32|SHELL32|ole32|Dump of file|marthLootFix'; then
		echo "FAIL unexpected import in $1"; exit 1
	fi
	echo "ok   $(basename "$(dirname "$1")")/marthLootFix.dll exports SFSEPlugin_Load and SFSEPlugin_Version; imports KERNEL32, SHELL32 and ole32 only"
}

# Occurrences of "selftest" (any case, ASCII or UTF-16) in a file.
selftest_strings() {
	python3 -I -c 'import sys; d = open(sys.argv[1], "rb").read().lower(); print(d.count(b"selftest") + d.count("selftest".encode("utf-16-le")))' "$1"
}

echo "== load test (own Wine prefix and home, so its log stays in the build folder)"
load_test "$OUT/msvc" loadtest

echo "== exports and imports"
dll_check "$OUT/msvc/marthLootFix.dll" "$OUT/dll.txt"

echo "== the release DLL holds nothing of the self-test (Docs/PLAN-SELFTEST.md 1)"
# 1. The release target's source list.
RELEASE_SOURCES="AddressLibrary Clothes Eligible Engine Events Log Loot LootSearch Main MaskFix PatchBytes PatchMemory SeatCheck Seats SellPerk Settings Strip SuitFamily"
want=$(for n in $RELEASE_SOURCES; do echo "src/$n.cpp.obj"; done | sort)
got=$(grep -oE 'CMakeFiles/marthLootFix\.dir/[^ :|]+\.obj' "$OUT/msvc/build.ninja" | sed 's,CMakeFiles/marthLootFix\.dir/,,' | sort -u)
if [ "$want" != "$got" ] || grep -q 'LOOTFIX_DEV_SELFTEST=1' "$OUT/msvc/build.ninja" || ! grep -q '^LOOTFIX_DEV_SELFTEST:BOOL=OFF$' "$OUT/msvc/CMakeCache.txt"; then
	echo "FAIL the release target's sources or definitions changed:"; diff <(echo "$want") <(echo "$got") || true; exit 1
fi
echo "ok   release target: option OFF, the same $(echo "$want" | wc -l) sources, no self-test definition"
# 2. Every release translation unit, preprocessed without the define (line markers and blank lines dropped), equals
#    the same sources with the self-test blocks removed: the blocks add nothing to a release build.
preprocess() {  # $1 = folder holding src/ and third_party/, rest = source names; output on stdout
	local dir=$1; shift
	(cd "$dir" && for n in "$@"; do echo "src/$n.cpp"; done | xargs cl.exe /nologo /EP /std:c++20 /utf-8 /EHsc \
		/DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /Isrc /Ithird_party/sfse 2> /dev/null) | tr -d '\r' | grep -v '^[[:space:]]*$'
}
# shellcheck disable=SC2086
preprocess "$HERE" $RELEASE_SOURCES > "$OUT/pp/release.i"
# shellcheck disable=SC2086
preprocess "$STRIP" $RELEASE_SOURCES > "$OUT/pp/stripped.i"
if [ ! -s "$OUT/pp/release.i" ] || ! cmp -s "$OUT/pp/release.i" "$OUT/pp/stripped.i"; then
	echo "FAIL release translation units change when the self-test blocks are removed"; diff "$OUT/pp/release.i" "$OUT/pp/stripped.i" | head -20; exit 1
fi
echo "ok   release translation units token-identical with and without the self-test blocks ($(wc -l < "$OUT/pp/release.i") lines)"
if [ -n "$RELEASE_BASE" ]; then
	BASEDIR=$OUT/pp/base
	mkdir -p "$BASEDIR"
	git -C "$ROOT" archive "$RELEASE_BASE" native/src | tar -x -C "$BASEDIR"
	ln -s "$HERE/third_party" "$BASEDIR/native/third_party"
	# shellcheck disable=SC2086
	preprocess "$BASEDIR/native" $RELEASE_SOURCES > "$OUT/pp/base.i"
	if [ ! -s "$OUT/pp/base.i" ] || ! cmp -s "$OUT/pp/release.i" "$OUT/pp/base.i"; then
		echo "FAIL release translation units differ from commit $RELEASE_BASE"; diff "$OUT/pp/base.i" "$OUT/pp/release.i" | head -20; exit 1
	fi
	echo "ok   release translation units token-identical to commit $RELEASE_BASE ($(sha256sum < "$OUT/pp/release.i" | cut -c1-16))"
else
	echo "     (set LOOTFIX_RELEASE_BASE=<commit> to compare them with a commit as well)"
fi
# 3. No self-test string in the release DLL.
if [ "$(selftest_strings "$OUT/msvc/marthLootFix.dll")" != 0 ]; then
	echo "FAIL the release DLL holds the string selftest"; exit 1
fi
echo "ok   the release DLL holds no \"selftest\" string (any case, ASCII or UTF-16)"
# 4. Imports: dll_check above.

if [ "$DEV" = 1 ]; then
	echo "== build (dev self-test DLL, build/msvc-dev: never ship it)"
	if [ ! -f "$OUT/msvc-dev/build.ninja" ]; then
		nice cmake -S "$HERE" -B "$OUT/msvc-dev" -G Ninja -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_BUILD_TYPE=Release \
			-DCMAKE_CXX_COMPILER=cl.exe > /dev/null
	fi
	nice cmake -S "$HERE" -B "$OUT/msvc-dev" -DLOOTFIX_PROBE=OFF -DLOOTFIX_DEV_SELFTEST=ON > /dev/null
	nice cmake --build "$OUT/msvc-dev" -j "$JOBS"
	if [ "$(selftest_strings "$OUT/msvc-dev/marthLootFix.dll")" = 0 ]; then
		echo "FAIL the dev DLL holds no self-test (wrong configure?)"; exit 1
	fi
	echo "== load test of the dev DLL (no trigger file: behaves as the release DLL)"
	load_test "$OUT/msvc-dev" loadtest-dev
	grep -q '\[selftest\] table: 17 functions and globals and 19 ranges verified' "$OUT/loadtest-dev.log" \
		|| { echo "FAIL the dev DLL did not verify its self-test table at load"; grep selftest "$OUT/loadtest-dev.log" | head; exit 1; }
	grep -q '\[selftest\] ini: .* not found: no run' "$OUT/loadtest-dev.log" || { echo "FAIL the dev DLL did not report its trigger file"; exit 1; }
	grep -q '\[selftest\] table: checked again after data load, functions and 19 ranges unchanged' "$OUT/loadtest-dev.log" \
		|| { echo "FAIL the dev DLL did not check its self-test table again after data load"; exit 1; }
	grep -q '!!!! DEV BUILD — never ship' "$OUT/loadtest-dev.log" || { echo "FAIL the dev DLL's log does not say DEV BUILD"; exit 1; }
	echo "ok   dev DLL: self-test table verified against the loaded exe, no trigger file, no run"
	dll_check "$OUT/msvc-dev/marthLootFix.dll" "$OUT/dll-dev.txt"
fi

echo "build.sh: every check passed (release build$([ "$DEV" = 1 ] && echo " and dev self-test build"))"
sha256sum "$OUT/msvc/marthLootFix.dll"
if [ "$DEV" = 1 ]; then
	sha256sum "$OUT/msvc-dev/marthLootFix.dll"
fi
