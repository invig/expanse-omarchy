#include "Perf.hpp"
#include "Render.hpp"
#include "Toast.hpp"

namespace Expanse::Render {
    void onStage(eRenderStage) {}
    void beforeFrame(const PHLMONITOR&) {}
    void updateParking(bool, const Vector2D&) {}
    void prepareLabels() {}
    void shutdown() {}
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
    CPluginTime::CPluginTime() {}
    CPluginTime::~CPluginTime() {}
    CTextTime::CTextTime() {}
    CTextTime::~CTextTime() {}
}
