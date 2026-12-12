#!/bin/sh
# Builds and runs the overview relative-pointer tests. They fail while the leak is present.
set -eu
cd "$(dirname "$0")/.."
ROOT=$(pwd)
INC="$ROOT/tests/stubs"
HYPRUTILS="${HYPRUTILS_INCLUDE:-/tmp/hyprutils/include}"
OBJS="${ROOT}/.build/relative_pointer_objs"
mkdir -p "$OBJS" .build
FLAGS="-std=c++23 -c -O0 -g -fPIC -Wno-changes-meaning -Wno-unused-parameter -I $INC -I $HYPRUTILS -I $ROOT/src"
for f in src/Later.cpp src/Log.cpp src/HotCorner.cpp src/Json.cpp src/Arrange.cpp src/Nearest.cpp src/Store.cpp \
         src/CanvasInput.cpp src/Canvas.cpp src/CanvasScreen.cpp src/CanvasSpaces.cpp src/CanvasStore.cpp \
         src/Mode.cpp src/main.cpp tests/link_stubs.cpp; do
    g++ $FLAGS "$f" -o "$OBJS/$(basename "${f%.cpp}").o"
done
g++ -std=c++23 -c -O0 -g -fno-access-control -Wno-changes-meaning -Wno-unused-parameter \
    -I "$INC" -I "$HYPRUTILS" -I "$ROOT/src" \
    tests/relative_pointer_overview_test.cpp -o "$OBJS/relative_pointer_overview_test.o"
g++ -std=c++23 -O0 -g \
    "$OBJS"/*.o \
    /tmp/hypr-objs/Vector2D.o /tmp/hypr-objs/Box.o /tmp/hypr-objs/Signal.o /tmp/hypr-objs/Listener.o \
    -ldl -lwayland-server -o .build/relative_pointer_overview_test
.build/relative_pointer_overview_test
