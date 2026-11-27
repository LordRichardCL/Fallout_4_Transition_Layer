#!/usr/bin/env bash
# Runs the aSWMultiplexer test suites on Linux (g++ + zlib), with
# AddressSanitizer/UBSan, against synthetic plugins and MO2 instances.
# With MinGW installed (x86_64-w64-mingw32-g++-posix) it also builds the
# Windows DLL, the CSV Builder GUI and a Fallout4.exe stand-in (win_host.cpp)
# that exercises the import-table redirection on Windows.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
CORE="$HERE/../Plugin/aSWMultiplexer"
GUI="$HERE/../Tools/CSVBuilderGUI"
OUT="${OUT:-$(mktemp -d)}"
STUB="$HERE/linux_stub"
mkdir -p "$OUT"
CORE_SRC=$(ls "$CORE"/*.cpp | grep -v -E "/(Plugin|iat)\.cpp$")
CXX="g++ -std=c++17 -g -fsanitize=address,undefined -I$STUB -I$CORE"
export ASAN_OPTIONS=detect_leaks=0

run() { # name exe
  local dir="$OUT/$1"; rm -rf "$dir"; mkdir -p "$dir"
  TEST_GAME_EXE="$dir/Fallout4.exe" TEST_LOCALAPPDATA="$dir/AppData" "$2" "$dir" | tail -1
}

$CXX -o "$OUT/t_pipeline" "$HERE/test_pipeline.cpp" $CORE_SRC -lz && run pipeline "$OUT/t_pipeline"
$CXX -o "$OUT/t_compiler" "$HERE/test_compiler.cpp" $CORE_SRC -lz && run compiler "$OUT/t_compiler"
$CXX -o "$OUT/t_setup" "$HERE/test_setup.cpp" $CORE_SRC -lz && run setup "$OUT/t_setup"
$CXX -I"$GUI" -o "$OUT/t_builder" "$HERE/test_builder.cpp" "$GUI/mo2.cpp" "$GUI/builder.cpp" $CORE_SRC -lz && run builder "$OUT/t_builder"

if command -v x86_64-w64-mingw32-g++-posix >/dev/null; then
  MW="x86_64-w64-mingw32-g++-posix -std=c++17 -O2 -static -D_WIN32_WINNT=0x0A00 -DWIN32_LEAN_AND_MEAN -DNOMINMAX"
  $MW -shared -I"$CORE" -o "$OUT/aSWMultiplexer.dll" "$CORE"/*.cpp -lz -lshell32 -lole32
  $MW -I"$CORE" -o "$OUT/Fallout4.exe" "$HERE/win_host.cpp"
  x86_64-w64-mingw32-windres "$GUI/app.rc" -O coff -o "$OUT/app.res"
  GUI_CORE="autoroute compiler config csv csv_loader diagnostics identity loadorder log mapping recorddefs scanner setup utils"
  $MW -mwindows -DUNICODE -D_UNICODE -I"$GUI" -I"$CORE" -o "$OUT/csvbuilder_gui.exe" \
      "$GUI"/main.cpp "$GUI"/builder.cpp "$GUI"/mo2.cpp "$GUI"/gui_globals.cpp \
      $(for f in $GUI_CORE; do echo "$CORE/$f.cpp"; done) "$OUT/app.res" \
      -lz -lcomctl32 -lshell32 -lole32 -luuid -ladvapi32
  echo "Windows builds OK: $OUT/aSWMultiplexer.dll $OUT/csvbuilder_gui.exe $OUT/Fallout4.exe"
fi
