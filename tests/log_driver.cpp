// Builds the log line Copy Logs for a Bug Report publishes.
//
// logName is the function in src/Canvas.cpp (compiled in from that file).
// The line is the one noteOriginal writes when a window starts being
// tracked (src/CanvasStore.cpp): Log::info("tracking {} on {}{}", logName(...), ...).
// `hyprctl expanse log` returns Log::recent(1 << 20) with no further filtering
// (src/main.cpp). Detailed Logging appends the same line to the log file.

#include "window_stub.hpp"

#include "../src/Log.hpp"

#include <fstream>
#include <iostream>
#include <string>

namespace Expanse {
    std::string logName(const PHLWINDOW& window);
}

static std::string readAll(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

int main(int argc, char** argv) {
    if (argc != 5) {
        std::cerr << "usage: log_driver <state-dir> <app-id-file> <memory|file> <recent-out>\n";
        return 2;
    }
    const std::string stateDir = argv[1];
    const std::string appId    = readAll(argv[2]);
    const std::string mode     = argv[3];
    const std::string recentOut = argv[4];

    ::setenv("XDG_STATE_HOME", stateDir.c_str(), 1);

    auto window            = std::make_shared<CWindowStub>();
    window->m_initialClass = appId;
    const std::string name = Expanse::logName(window);

    if (mode == "file")
        Expanse::Log::setFile(true);
    else if (mode != "memory") {
        std::cerr << "mode must be memory or file\n";
        return 2;
    }

    // Same format string as CCanvas::noteOriginal.
    Expanse::Log::info("tracking {} on {}{}", name, std::string{"1"}, std::string{});

    std::ofstream(recentOut, std::ios::binary) << Expanse::Log::recent(1 << 20);
    if (mode == "file")
        std::cout << Expanse::Log::filePath() << '\n';
    return 0;
}
