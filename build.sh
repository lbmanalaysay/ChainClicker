#!/bin/sh
# Cross-compiles ChainClicker for Windows with MinGW-w64.   Usage: ./build.sh [version]
# Needs: gcc-mingw-w64-x86-64 and g++-mingw-w64-x86-64. Dear ImGui is vendored in third_party/imgui.
set -e
VERSION=${1:-v1.0.0}
OUT=${2:-ChainClicker-$VERSION.exe}
cd "$(dirname "$0")"
P=x86_64-w64-mingw32
OBJ=$(mktemp -d)
trap 'rm -rf "$OBJ"' EXIT
IM=third_party/imgui
$P-windres src/app.rc -I src "$OBJ/app.o"
$P-gcc -O2 -Wall -c src/engine.c -o "$OBJ/engine.o"
$P-gcc -c src/font.S -I assets/font -o "$OBJ/font.o"
$P-g++ -O2 -Wall -Wno-unused-parameter -Wno-missing-field-initializers -municode -mwindows -static -s \
  -DAPP_VERSION="\"$VERSION\"" -Isrc -I$IM -I$IM/backends \
  src/main.cpp "$OBJ/engine.o" "$OBJ/font.o" "$OBJ/app.o" \
  $IM/imgui.cpp $IM/imgui_draw.cpp $IM/imgui_tables.cpp $IM/imgui_widgets.cpp \
  $IM/backends/imgui_impl_win32.cpp $IM/backends/imgui_impl_dx11.cpp \
  -o "$OUT" -ld3d11 -ld3dcompiler -ldwmapi -lgdiplus -lole32 -lgdi32 -luser32 -lwinmm -limm32
echo "built $OUT"
