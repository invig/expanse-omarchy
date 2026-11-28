#include "hyprland_all.hpp"

#include "HotCorner.hpp"
#include "Log.hpp"
#include "Mode.hpp"
#include "Perf.hpp"
#include "Render.hpp"
#include "Toast.hpp"

extern "C" {
wl_event_source* wl_event_loop_add_timer(struct wl_event_loop*, wl_event_loop_timer_func_t func, void* data) {
    auto* source = reinterpret_cast<wl_event_source*>(static_cast<uintptr_t>(g_timerCallbacks.size() + 1));
    g_timerCallbacks.emplace_back(source, STimerCallback{func, data});
    g_armedTimer = source;
    return source;
}

int wl_event_source_timer_update(struct wl_event_source* source, int) {
    g_armedTimer = source;
    return 0;
}

int wl_event_source_remove(struct wl_event_source*) {
    return 0;
}
}

namespace Expanse::Log {
    void        line(const std::string&) {}
    std::string recent(size_t) { return {}; }
    void        setFile(bool) {}
    bool        fileOn() { return false; }
    std::string filePath() { return {}; }
}

namespace Expanse::Mode {
    bool add(HANDLE) { return true; }
    void remove(HANDLE) {}
    bool isExpanse(const PHLWORKSPACE& workspace) {
        // The real check is that the workspace's tiled algorithm is Expanse
        // (src/Mode.cpp). The harness marks that on the workspace.
        return workspace && workspace->m_layoutExpanse;
    }
    std::string layoutName(const PHLWORKSPACE&) { return "expanse"; }
}

namespace Expanse {
    std::string CHotCorner::corner() const { return choice.value_or("bottom"); }
    std::string CHotCorner::describe() const { return corner(); }
    void        CHotCorner::onMouseMove(const Hyprutils::Math::Vector2D&) {}
    void        CHotCorner::onButton(bool) {}
    void        CHotCorner::disarm() {}
    void        CHotCorner::stop() {}
}

namespace Expanse::Toast {
    void show(const std::string&) {}
    void draw(const PHLMONITOR&) {}
    void afterFrame(const PHLMONITOR&) {}
    void shutdown() {}
}

namespace Expanse::Perf {
    void        start(bool) {}
    std::string stop() { return {}; }
    bool        recording() { return false; }
    void        frameStart(const PHLMONITOR&) {}
    void        frameEnd() {}
    CPluginTime::CPluginTime() = default;
    CPluginTime::~CPluginTime() = default;
}

namespace Expanse::Render {
    void onStage(eRenderStage) {}
    void beforeFrame(const PHLMONITOR&) {}
    void updateParking(bool, const Vector2D&) {}
    void prepareLabels() {}
    void shutdown() {}
}
