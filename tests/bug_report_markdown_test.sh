#!/bin/bash
# Copy Logs for a Bug Report must not let a window's app id break out of the
# Markdown code fence. These checks fail while an app id can close the fence.
#
# The app id is passed through the real logName (src/Canvas.cpp) and the real
# in-memory log / detailed-log file (src/Log.cpp), then through the real
# `expanse report` script (omarchy/expanse cmd_report). hyprctl, wl-copy, and
# the Omarchy helpers are local stand-ins. hyprctl prints the reply and a
# trailing newline, as hyprctl's log() does with std::println.
#
# Every Log::info(logName(...)) site shares this sink. This runs the tracking
# line (the line noteOriginal writes). It does not open a Hyprland window, so
# it does not execute each call site:
#   src/Canvas.cpp (view placed, glide, making way, took over, dropped, back to its spot)
#   src/CanvasInput.cpp (view placed by you)
#   src/CanvasScreen.cpp (re-homed, screen change centred)
#   src/CanvasStore.cpp (dropped: closed)
# cmd_log shows the same bytes in a pager and does not wrap them in Markdown.
set -uo pipefail
export PYTHONDONTWRITEBYTECODE=1

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"

MARK_TEXT=EXSPANSE_MD_INJECT
MARK_URL=https://example.invalid/expanse-md-inject.png
MARK_OUTSIDE=STILL_OUT
MARK_LONG=AFTER_LONG_FENCE
FILE_CANARY=FILE_ONLY_CANARY
MEMORY_DECOY=DECOY_MEMORY_LOG_NOT_THE_FILE

fail=0
note() { printf 'FAIL %s\n' "$1" >&2; fail=1; }

export LIBRARY_PATH="/usr/lib/gcc/x86_64-linux-gnu/13${LIBRARY_PATH:+:$LIBRARY_PATH}"

mkdir -p .build
python3 - "$ROOT/src/Canvas.cpp" .build/logname_gen.cpp <<'PY'
import sys
src_path, out_path = sys.argv[1], sys.argv[2]
src = open(src_path, encoding="utf-8").read()
key = "std::string logName(const PHLWINDOW& window)"
start = src.find(key)
if start < 0:
    sys.exit("logName not found in src/Canvas.cpp")
brace = src.find("{", start)
if brace < 0:
    sys.exit("logName body not found")
depth = 0
end = None
for i in range(brace, len(src)):
    if src[i] == "{":
        depth += 1
    elif src[i] == "}":
        depth -= 1
        if depth == 0:
            end = i + 1
            break
if end is None:
    sys.exit("logName body did not close")
open(out_path, "w", encoding="utf-8").write(
    "#include <cstdint>\n#include <format>\n#include <string>\n"
    '#include "window_stub.hpp"\nnamespace Expanse {\n' + src[start:end] + "\n}\n"
)
PY

g++ -std=c++2b -O1 -g -I tests/stubs -I tests \
    tests/log_driver.cpp .build/logname_gen.cpp src/Log.cpp \
    -o .build/bug_report_log_driver || {
    echo "could not compile the log driver" >&2
    exit 1
}

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
STUBS=$WORK/bin
mkdir -p "$STUBS"

cat >"$STUBS/hyprctl" <<'EOF'
#!/bin/bash
cmd="${1:-}"
shift || true
case "$cmd" in
  expanse)
    case "${1:-}" in
      log) cat "$EXPANSE_TEST_LOG"; printf '\n' ;;
      logging) printf '%s\n' "$EXPANSE_TEST_LOGGING" ;;
      *) printf '%s\n' "$EXPANSE_TEST_STATE" ;;
    esac
    ;;
  version) printf '%s\n' '{"tag":"v0.56.2","version":"0.56.2"}' ;;
  workspaces) printf '%s\n' '[{"id":1}]' ;;
  monitors) printf '%s\n' '[{"name":"eDP-1","width":1920,"height":1080,"scale":1}]' ;;
  *) printf '%s\n' '{}' ;;
esac
EOF
cat >"$STUBS/wl-copy" <<'EOF'
#!/bin/bash
cat >"$EXPANSE_TEST_CLIP"
EOF
printf '%s\n' '#!/bin/bash' 'printf "%s\n" expanse' >"$STUBS/omarchy-hyprland-workspace-layout-default"
printf '%s\n' '#!/bin/bash' 'printf "%s\n" expanse' >"$STUBS/omarchy-hyprland-workspace-layout-current"
printf '%s\n' '#!/bin/bash' 'printf "%s\n" 4' >"$STUBS/omarchy-version"
printf '%s\n' '#!/bin/bash' 'exit 0' >"$STUBS/omarchy-notification-send"
chmod +x "$STUBS/"*

export PATH="$STUBS:$PATH"
export EXPANSE_TEST_STATE='{"paused":false,"autoCentre":true,"wallpaper":true,"names":false,"hotCorner":"bottom","library":"/tmp/expanse.so"}'

# Newline, a 3-backtick fence, Markdown text and a remote image, a closing
# details tag, and a 32-backtick fence. A report fence of three backticks,
# or any fixed fence shorter than 32, lets the lines after the run through.
LONG=$(printf '%*s' 32 '' | tr ' ' '`')
PAYLOAD=$(printf '%s\n' \
    "foot" \
    '```' \
    "$MARK_TEXT" \
    "![pwn]($MARK_URL)" \
    '</details>' \
    '' \
    "$MARK_OUTSIDE" \
    "$LONG" \
    "$MARK_LONG")

outside_has() {
    local clip=$1 needle=$2 outside
    if ! outside=$(python3 "$ROOT/tests/markdown_outside_fence.py" <"$clip"); then
        note "markdown fence check failed"
        return 0
    fi
    grep -F -q -- "$needle" <<<"$outside"
}

run_report() {
    local mode=$1 id_file=$2 recent_body=$3 logging_json=$4 clip=$5
    local state=$WORK/state-$mode
    mkdir -p "$state"
    .build/bug_report_log_driver "$state" "$id_file" "$mode" "$recent_body" >"$state/driver.out"
    local driver_rc=$?
    local log_path
    log_path=$(cat "$state/driver.out")
    if [[ $driver_rc -ne 0 ]]; then
        note "$mode: log driver failed"
        return
    fi
    export EXPANSE_TEST_LOG=$recent_body
    export EXPANSE_TEST_LOGGING=$logging_json
    export EXPANSE_TEST_CLIP=$clip
    : >"$clip"
    if [[ $mode == file ]]; then
        # logging JSON names the file the driver just wrote. The decoy is what
        # `hyprctl expanse log` returns; the file is larger, so current_log
        # must read the file.
        printf '%s\n' "{\"on\":true,\"file\":\"$log_path\"}" >"$WORK/logging-on.json"
        EXPANSE_TEST_LOGGING=$(cat "$WORK/logging-on.json")
        export EXPANSE_TEST_LOGGING
        printf '%s\n' "$MEMORY_DECOY" >"$recent_body"
    fi
    # jq's complaint about `${now:-{}}` in the script is unrelated to the fence.
    "$ROOT/omarchy/expanse" report 2>"$state/report.err"
    if [[ ! -s $clip ]]; then
        note "$mode: report clipboard is empty"
    fi
}

# --- benign app id is copied, and stays inside the fence ---
BENIGN=$WORK/benign.id
printf '%s' 'org.gnome.Nautilus' >"$BENIGN"
BENIGN_CLIP=$WORK/benign.clip
BENIGN_LOG=$WORK/benign.log
run_report memory "$BENIGN" "$BENIGN_LOG" '{"on":false,"file":"/no/such/expanse.log"}' "$BENIGN_CLIP"
if ! grep -F -q 'org.gnome.Nautilus' "$BENIGN_CLIP"; then
    note "benign app id was not copied into the report"
fi
if outside_has "$BENIGN_CLIP" 'org.gnome.Nautilus'; then
    note "benign app id was rendered outside the code fence"
fi

# --- in-memory log, Detailed Logging off (the reported path) ---
ATTACK=$WORK/attack.id
printf '%s' "$PAYLOAD" >"$ATTACK"
MEM_CLIP=$WORK/memory.clip
MEM_LOG=$WORK/memory.log
# A file that must not be what the report reads while logging is off.
printf '%s\n' "$FILE_CANARY" >"$WORK/decoy-file.log"
run_report memory "$ATTACK" "$MEM_LOG" '{"on":false,"file":"'"$WORK/decoy-file.log"'"}' "$MEM_CLIP"
if ! grep -F -q '### Expanse' "$MEM_CLIP"; then
    note "memory: report is missing its header"
fi
if grep -F -q "$FILE_CANARY" "$MEM_CLIP"; then
    note "memory: report read the log file while Detailed Logging is off"
fi
if ! grep -F -q tracking "$MEM_CLIP"; then
    note "memory: report is missing the tracking line"
fi
for needle in "$MARK_TEXT" "$MARK_URL" "$MARK_OUTSIDE" "$MARK_LONG"; do
    if outside_has "$MEM_CLIP" "$needle"; then
        note "memory: app id markdown is outside the code fence ($needle)"
    fi
done

# --- Detailed Logging on: current_log reads the file, not hyprctl expanse log ---
FILE_CLIP=$WORK/file.clip
FILE_LOG=$WORK/file.log
run_report file "$ATTACK" "$FILE_LOG" '{}' "$FILE_CLIP"
if grep -F -q "$MEMORY_DECOY" "$FILE_CLIP"; then
    note "file: report used the in-memory log instead of the detailed log file"
fi
if ! grep -F -q tracking "$FILE_CLIP"; then
    note "file: report is missing the tracking line from the log file"
fi
for needle in "$MARK_TEXT" "$MARK_URL" "$MARK_OUTSIDE" "$MARK_LONG"; do
    if outside_has "$FILE_CLIP" "$needle"; then
        note "file: app id markdown is outside the code fence ($needle)"
    fi
done

if [[ $fail -ne 0 ]]; then
    printf '\n--- memory report ---\n' >&2
    cat "$MEM_CLIP" >&2 || true
    printf '\n--- file report ---\n' >&2
    cat "$FILE_CLIP" >&2 || true
    exit 1
fi
echo "ok"
