#!/usr/bin/env bash
# Build and run the fullscreen-exit focus tests.
#
# These link the plugin's canvas sources against a Hyprland 0.56.2 model of
# the client fullscreen path (tests/support). hyprutils is the revision
# Hyprland v0.56.2 pins in flake.lock. The suite exits non-zero while a
# client that does not have the keyboard can still pull the canvas onto
# its window.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
HYPRUTILS_REV="5a7b8cf221914ce4714407950e4ffbdddcd8b66f"
CACHE="${HYPRUTILS_DIR:-/tmp/hyprutils}"
OUT="${FULLSCREEN_FOCUS_TEST_BIN:-/tmp/fullscreen_focus_test}"

if [[ "$(git -C "$CACHE" rev-parse HEAD 2>/dev/null || true)" != "$HYPRUTILS_REV" ]]; then
    rm -rf "$CACHE"
    git clone --filter=blob:none https://github.com/hyprwm/hyprutils.git "$CACHE"
    git -C "$CACHE" checkout "$HYPRUTILS_REV"
fi

if [[ ! -f "$CACHE/libhyprutils-math.a" ]]; then
    g++ -std=c++2b -O1 -g -c "$CACHE/src/math/Vector2D.cpp" -I "$CACHE/include" -o "$CACHE/Vector2D.o"
    g++ -std=c++2b -O1 -g -c "$CACHE/src/math/Box.cpp" -I "$CACHE/include" -o "$CACHE/Box.o"
    ar rcs "$CACHE/libhyprutils-math.a" "$CACHE/Vector2D.o" "$CACHE/Box.o"
fi

FLAGS=(-std=c++2b -O1 -g -ffunction-sections -fdata-sections -I "$ROOT/tests/support" -I "$CACHE/include")
OBJECTS=()
for src in \
    "$ROOT/src/Canvas.cpp" \
    "$ROOT/src/CanvasScreen.cpp" \
    "$ROOT/src/CanvasStore.cpp" \
    "$ROOT/src/Later.cpp" \
    "$ROOT/src/Log.cpp" \
    "$ROOT/src/Arrange.cpp" \
    "$ROOT/src/Json.cpp" \
    "$ROOT/src/Store.cpp" \
    "$ROOT/tests/support/hyprland_model.cpp" \
    "$ROOT/tests/fullscreen_focus_test.cpp"
do
    obj="$(mktemp "${TMPDIR:-/tmp}/expanse-fs-XXXXXX.o")"
    g++ "${FLAGS[@]}" -c "$src" -o "$obj"
    OBJECTS+=("$obj")
done

g++ -std=c++2b -O1 -g -Wl,--gc-sections "${OBJECTS[@]}" "$CACHE/libhyprutils-math.a" -lwayland-server -ldl -o "$OUT"
rm -f "${OBJECTS[@]}"

"$OUT" "$@"
