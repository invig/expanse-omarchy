#pragma once

// Stand-in for Hyprland's debug logger, used only so tests can compile
// src/Log.cpp. Copy Logs for a Bug Report reads Expanse::Log::recent and the
// detailed-log file, not this logger. The real call is
// ::Log::logger->log(::Log::INFO, "[expanse] {}", text) in src/Log.cpp.

#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace Log {
    enum eLogLevel { INFO };

    class CLogger {
      public:
        template <typename... Args>
        void log(eLogLevel, std::format_string<Args...> fmt, Args&&... args) {
            (void)std::format(fmt, std::forward<Args>(args)...);
        }
    };

    inline std::unique_ptr<CLogger> logger = std::make_unique<CLogger>();
}
