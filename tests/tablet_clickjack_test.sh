#!/bin/sh
# Compiles the tablet listeners PLUGIN_INIT registers and runs the clickjack cases.
# The cases that expect the pen to be swallowed fail until that is fixed.
set -eu
cd "$(dirname "$0")/.."
mkdir -p .build
python3 - <<'PY'
from pathlib import Path
source = Path("src/main.cpp").read_text()
start = source.index("    auto& events = Event::bus()->m_events;\n")
end = source.index("\n    HyprlandAPI::addLuaFunction", start)
block = source[start:end]
if "events.input.mouse.button.listen" not in block:
    raise SystemExit("listener block in src/main.cpp was not found")
text = """// Generated from src/main.cpp. Do not edit.
void registerPluginListeners() {
    using namespace Expanse;
    const auto CANCEL = [](bool swallow, Event::SCallbackInfo& info) {
        if (swallow)
            info.cancelled = true;
    };
%s
}
""" % block
Path(".build/tablet_listeners_gen.inc").write_text(text)
PY
g++ -std=c++2b -O1 -g -I.build -Itests tests/tablet_clickjack_test.cpp -o .build/tablet_clickjack_test
.build/tablet_clickjack_test
