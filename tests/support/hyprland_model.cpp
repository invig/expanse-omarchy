#include "hyprland_all.hpp"

#include <unordered_map>
#include <utility>
#include <vector>

using namespace Desktop::View;

namespace {

    struct SFs {
        Fullscreen::SFullscreenMode mode;
    };

    // Keyed by the window object. Entries live as long as the test keeps the SP.
    std::unordered_map<CWindow*, SFs> g_fs;
    std::vector<PHLWINDOW>            g_restoreMaximized;

    SFs& record(const PHLWINDOW& window) {
        return g_fs[window.get()];
    }

    bool wasMaximized(const PHLWINDOW& window) {
        for (const auto& ref : g_restoreMaximized)
            if (ref.get() == window.get())
                return true;
        return false;
    }

    void rememberMaximized(const PHLWINDOW& window) {
        if (!wasMaximized(window))
            g_restoreMaximized.push_back(window);
    }

    void forgetMaximized(const PHLWINDOW& window) {
        std::erase_if(g_restoreMaximized, [&](const PHLWINDOW& ref) { return ref.get() == window.get(); });
    }

    // FullscreenController.cpp setWindowFullscreenModeInternal, the part that
    // publishes a new internal mode and emits events.window.fullscreen.
    void applyInternal(const PHLWINDOW& window, Fullscreen::eFullscreenMode mode, bool layoutAware) {
        if (!window || !window->m_isMapped || !window->m_monitor || !window->m_workspace)
            return;

        if (record(window).mode.internal == mode)
            return;

        // A second default-handled fullscreen replaces the one already up.
        // FullscreenController.cpp:451-456. Floating windows use the default
        // handler, so layoutManagedFS is false and layoutAware from a client
        // request is false.
        if (Fullscreen::controller()->hasFullscreen(window->m_workspace) && !Fullscreen::controller()->isFullscreen(window) && !layoutAware) {
            if (const auto COVERING = Fullscreen::controller()->getFullscreenWindow(window->m_workspace); COVERING && !Fullscreen::controller()->layoutManagedFS(COVERING))
                Fullscreen::controller()->setFullscreenMode(COVERING, Fullscreen::FSMODE_NONE);
        }

        if (window->m_isFloating && mode != Fullscreen::FSMODE_NONE && !Fullscreen::controller()->isFullscreen(window) && window->m_target) {
            window->m_target->m_beforeFullscreen = window->m_target->m_box;
            window->m_target->m_hasBefore        = true;
            window->m_target->rememberFloatingSize(window->m_target->m_box.size());
        }

        record(window).mode.internal = mode;

        if (window->m_target && window->m_monitor) {
            if (mode == Fullscreen::FSMODE_NONE && window->m_target->m_hasBefore) {
                window->m_target->setPositionGlobal(window->m_target->m_beforeFullscreen);
                window->m_target->m_hasBefore = false;
            } else if (mode != Fullscreen::FSMODE_NONE) {
                const auto MON = window->m_monitor.lock();
                if (MON)
                    window->m_target->setPositionGlobal(MON->logicalBox());
            }
        }

        // FullscreenController.cpp:485-486. Synchronous: listeners run before
        // the client request that caused this returns.
        Event::bus()->m_events.window.fullscreen.emit(window);
    }

} // namespace

namespace Fullscreen {

    static CFullscreenController g_controller;

    CFullscreenController* controller() {
        return &g_controller;
    }

    bool CFullscreenController::isFullscreen(const PHLWINDOW window, const std::optional<eFullscreenMode> mode, const std::optional<bool>) {
        if (!window)
            return false;
        const auto INTERNAL = record(window).mode.internal;
        if (INTERNAL == FSMODE_NONE)
            return false;
        return !mode || INTERNAL == *mode;
    }

    SFullscreenMode CFullscreenController::getFullscreenModes(const PHLWINDOW window) {
        if (!window)
            return {};
        return record(window).mode;
    }

    // Floating windows use IFullscreenHandler's FULLSCREEN_HANDLER_DEFAULT,
    // which does not include FULLSCREEN_HANDLER_LAYOUT. FullscreenController.cpp:100.
    bool CFullscreenController::layoutManagedFS(const PHLWINDOW) {
        return false;
    }

    bool CFullscreenController::hasFullscreen(const PHLWORKSPACE workspace, const std::optional<bool>) {
        if (!workspace)
            return false;
        for (const auto& window : Desktop::windowState()->windows())
            if (window && window->m_workspace == workspace && isFullscreen(window))
                return true;
        return false;
    }

    PHLWINDOW CFullscreenController::getFullscreenWindow(const PHLWORKSPACE workspace, const std::optional<bool>) {
        if (!workspace)
            return nullptr;
        for (const auto& window : Desktop::windowState()->windows())
            if (window && window->m_workspace == workspace && isFullscreen(window))
                return window;
        return nullptr;
    }

    SFullscreenMode CFullscreenController::getFullscreenModes(const PHLWORKSPACE workspace, const std::optional<bool> covering) {
        return getFullscreenModes(getFullscreenWindow(workspace, covering));
    }

    // FullscreenController.cpp:284-425, the branches a client request and a
    // keybind hit. syncFullscreen defaults to true (WindowRuleApplicator.hpp
    // DEFINE_PROP syncFullscreen true), so the client mode is copied onto the
    // internal mode and the internal change emits the event.
    void CFullscreenController::setFullscreenMode(const PHLWINDOW window, std::optional<eFullscreenMode> internal, std::optional<eFullscreenMode> client,
                                                  std::optional<bool> layoutAware) {
        if (!window)
            return;

        const bool WANT_SYNC = window->m_ruleApplicator->syncFullscreen().valueOrDefault();
        if (internal && (*internal < FSMODE_NONE || *internal > FSMODE_FULLSCREEN))
            internal = FSMODE_FULLSCREEN;
        if (client && (*client < FSMODE_NONE || *client > FSMODE_FULLSCREEN))
            client = FSMODE_FULLSCREEN;

        const auto OLD = record(window).mode;
        eFullscreenMode targetInternal = internal.value_or(FSMODE_NONE);
        eFullscreenMode targetClient   = client.value_or(FSMODE_NONE);

        // FullscreenController.cpp:316-326. A fullscreen entered from maximized
        // is restored to maximized when the client clears fullscreen.
        if (client.value_or(FSMODE_NONE) == FSMODE_FULLSCREEN && OLD.internal == FSMODE_MAXIMIZED)
            rememberMaximized(window);
        else if (client.value_or(FSMODE_MAXIMIZED) == FSMODE_NONE && wasMaximized(window)) {
            targetClient = FSMODE_MAXIMIZED;
            forgetMaximized(window);
        } else {
            targetInternal = internal.value_or(OLD.internal);
            targetClient   = client.value_or(OLD.client);
        }

        if (WANT_SYNC) {
            if (internal.has_value() && !client.has_value())
                targetClient = targetInternal;
            else
                targetInternal = targetClient;
        }

        const bool stateChanged = OLD.internal != targetInternal || OLD.client != targetClient;
        if (!stateChanged)
            return;

        record(window).mode.client = targetClient;
        applyInternal(window, targetInternal, layoutAware.value_or(false));
    }

} // namespace Fullscreen

void Desktop::View::CWindow::onUpdateState() {
    // Window.cpp:1390-1443.
    const std::optional<bool> requestsFS = m_xdgSurface ? m_xdgSurface->m_toplevel->m_state.requestsFullscreen :
                                                          (m_xwaylandSurface ? m_xwaylandSurface->m_state.requestsFullscreen : std::optional<bool>{});
    const std::optional<bool> requestsMX = m_xdgSurface ? m_xdgSurface->m_toplevel->m_state.requestsMaximize :
                                                          (m_xwaylandSurface ? m_xwaylandSurface->m_state.requestsMaximize : std::optional<bool>{});

    const auto DRAGTARGET         = g_layoutManager->dragController()->target();
    const bool DRAGGINGTHISWINDOW = DRAGTARGET && DRAGTARGET->window().get() == this;

    if (requestsFS.has_value() && !(m_suppressedEvents & SUPPRESS_FULLSCREEN) && !DRAGGINGTHISWINDOW) {
        if (m_isMapped) {
            if (*requestsFS)
                Fullscreen::controller()->setFullscreenMode(m_self.lock(), std::nullopt, Fullscreen::FSMODE_FULLSCREEN);
            else if (Fullscreen::controller()->getFullscreenModes(m_self.lock()).client == Fullscreen::FSMODE_FULLSCREEN)
                Fullscreen::controller()->setFullscreenMode(m_self.lock(), std::nullopt, Fullscreen::FSMODE_NONE);
        }
    }

    if (requestsMX.has_value() && !(m_suppressedEvents & SUPPRESS_MAXIMIZE)) {
        if (m_isMapped) {
            auto window = m_self.lock();
            if (window->m_suppressNextMaximize) {
                window->m_suppressNextMaximize = false;
                return;
            }
            const auto CLIENT_STATE = Fullscreen::controller()->getFullscreenModes(window).client;
            if (CLIENT_STATE == Fullscreen::FSMODE_MAXIMIZED)
                Fullscreen::controller()->setFullscreenMode(window, std::nullopt, Fullscreen::FSMODE_NONE);
            else if (CLIENT_STATE == Fullscreen::FSMODE_NONE)
                Fullscreen::controller()->setFullscreenMode(window, std::nullopt, Fullscreen::FSMODE_MAXIMIZED);
        }
    }
}

namespace {

    struct SLater {
        uint64_t             id = 0;
        wl_event_source*     source = nullptr;
        std::function<void()> fn;
        bool                 alive = true;
    };

    std::unordered_map<uint64_t, SLater*> g_laters;
    uint64_t                              g_nextLater = 1;

} // namespace

uint64_t CEventLoopManager::doLater(std::function<void()> fn) {
    auto* later = new SLater;
    later->id   = g_nextLater++;
    later->fn   = std::move(fn);
    later->source = wl_event_loop_add_timer(
        g_pCompositor->m_wlEventLoop,
        [](void* data) {
            auto* later = static_cast<SLater*>(data);
            g_laters.erase(later->id);
            if (later->alive && later->fn)
                later->fn();
            delete later;
            return 0;
        },
        later);
    // A zero timeout disarms a wl timer. Hyprland's doLater runs once the
    // current event has returned; one millisecond is the same ordering here.
    wl_event_source_timer_update(later->source, 1);
    g_laters[later->id] = later;
    return later->id;
}

void CEventLoopManager::removeDoLater(uint64_t seq) {
    const auto IT = g_laters.find(seq);
    if (IT == g_laters.end())
        return;
    IT->second->alive = false;
    wl_event_source_remove(IT->second->source);
    delete IT->second;
    g_laters.erase(IT);
}
