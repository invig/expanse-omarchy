#!/bin/sh
# Builds and runs the end-of-scroll alignment bound test.
# The test fails while the cubic search is still in the plugin.
set -eu
cd "$(dirname "$0")/.."

ROOT=$PWD
BUILD=$ROOT/.build/scroll-snap
mkdir -p "$BUILD"

if pkg-config --exists hyprutils; then
    HYPR_CFLAGS=$(pkg-config --cflags hyprutils)
    HYPR_LIBS=$(pkg-config --libs hyprutils)
else
    UTILS=$BUILD/hyprutils
    if [ ! -f "$UTILS/include/hyprutils/math/Box.hpp" ]; then
        rm -rf "$UTILS"
        git clone --depth 1 --branch v0.14.5 https://github.com/hyprwm/hyprutils.git "$UTILS"
    fi
    if [ ! -f "$BUILD/libhyprutils-math.a" ]; then
        g++ -std=c++2b -O1 -g -I"$UTILS/include" -c "$UTILS/src/math/Box.cpp" -o "$BUILD/Box.o"
        g++ -std=c++2b -O1 -g -I"$UTILS/include" -c "$UTILS/src/math/Vector2D.cpp" -o "$BUILD/Vector2D.o"
        ar rcs "$BUILD/libhyprutils-math.a" "$BUILD/Box.o" "$BUILD/Vector2D.o"
    fi
    HYPR_CFLAGS="-I$UTILS/include"
    HYPR_LIBS="$BUILD/libhyprutils-math.a"
fi

python3 - "$ROOT" "$BUILD/snap_extracted.inc" <<'PY'
import pathlib, sys
root, dest = sys.argv[1:]
sources = list(pathlib.Path(root, "src").glob("*.cpp"))

def scan_strings(text):
    spans = []
    i, n = 0, len(text)
    while i < n:
        if text.startswith("//", i):
            j = text.find("\n", i)
            spans.append((i, n if j < 0 else j))
            i = n if j < 0 else j
            continue
        if text.startswith("/*", i):
            j = text.find("*/", i + 2)
            spans.append((i, n if j < 0 else j + 2))
            i = n if j < 0 else j + 2
            continue
        if text[i] in "\"'":
            q = text[i]
            j = i + 1
            while j < n:
                if text[j] == "\\":
                    j += 2
                    continue
                if text[j] == q:
                    j += 1
                    break
                j += 1
            spans.append((i, j))
            i = j
            continue
        i += 1
    return spans

def in_span(spans, index):
    for a, b in spans:
        if a <= index < b:
            return True
        if a > index:
            return False
    return False

def extract_function(text, signature):
    at = text.find(signature)
    if at < 0:
        return None
    brace = text.find("{", at)
    if brace < 0:
        return None
    spans = scan_strings(text)
    depth = 0
    for i in range(brace, len(text)):
        if in_span(spans, i):
            continue
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[at:i + 1]
    return None

import re
seeds = ["scrollEnded", "snappedCamera"]
# Provided by the harness. A helper the search calls is compiled from the plugin.
harness = {"live", "usableArea", "canvasWindows", "screenBox", "animateTo"}
defs = {}
for path in sources:
    text = path.read_text()
    offset = 0
    for line in text.splitlines(True):
        match = re.match(r"[ \t]*[\w:<>,\*&][\w:<>,\*& \t]*CCanvas::(\w+)\s*\(", line)
        if match and "{" in line:
            body = extract_function(text, line.split("{", 1)[0].strip())
            if body and match.group(1) not in defs:
                defs[match.group(1)] = body
        offset += len(line)

missing = [name for name in seeds if name not in defs]
if missing:
    sys.stderr.write("could not find: " + ", ".join(missing) + "\n")
    sys.exit(1)

needed = []
seen = set()
stack = list(seeds)
while stack:
    name = stack.pop()
    if name in seen or name not in defs:
        continue
    seen.add(name)
    needed.append(name)
    for call in re.findall(r"\b([A-Za-z_]\w*)\s*\(", defs[name]):
        if call in defs and call not in harness and call not in seen:
            stack.append(call)

order = [name for name in seeds if name in needed] + [name for name in needed if name not in seeds]
pathlib.Path(dest).write_text("namespace Expanse {\n" + "\n".join(defs[name] for name in order) + "\n}\n")
PY

g++ -std=c++2b -O1 -g \
    -I"$BUILD" \
    $HYPR_CFLAGS \
    "$ROOT/tests/scroll_snap_stall_test.cpp" \
    "$ROOT/src/Arrange.cpp" \
    -o "$BUILD/scroll_snap_stall_test" \
    $HYPR_LIBS

"$BUILD/scroll_snap_stall_test"
