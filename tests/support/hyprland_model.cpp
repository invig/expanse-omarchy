#include "hyprland/src/desktop/DesktopTypes.hpp"
#include "Canvas.hpp"

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

using Expanse::g_canvas;

using namespace Hyprutils::Memory;

namespace {

    struct STimer {
        wl_event_loop_timer_func_t func = nullptr;
        void*                      data = nullptr;
        bool                       armed = false;
    };

    struct SLater {
        uint64_t              seq = 0;
        std::function<void()> fn;
    };

    std::vector<std::unique_ptr<STimer>> g_timers;
    std::vector<SLater>                  g_laters;
    uint64_t                             g_laterSeq = 0;
    PHLWINDOW                            g_keyboardFocus;

    CLayoutManager                    g_layout;
    CHyprRenderer                     g_renderer;
    CInputManager                     g_input;
    CSeatManager                      g_seat;
    CCompositor                       g_compositor;
    CEventLoopManager                 g_loop;
    wl_event_loop                     g_wlLoop{};
    Log::CLogger                      g_logger;
    Pointer::Cursor::COverrideController g_cursor;
    Desktop::CFocusState              g_focus;
    Desktop::CWindowState             g_windows;
    Fullscreen::CFullscreenController g_fullscreen;
    State::CMonitorState              g_monitors;
    State::CWorkspaceState            g_workspaces;

    /* Hyprland v0.56.2 src/xwayland/XWM.cpp:175. True when `prospectiveChild`
       is already an ancestor, which is the condition that denies the transient. */
    bool lookupParentExists(SP<CXWaylandSurface> surface, SP<CXWaylandSurface> prospectiveChild) {
        std::vector<SP<CXWaylandSurface>> visited;
        while (surface && surface->m_parent) {
            if (surface->m_parent == prospectiveChild)
                return true;
            visited.emplace_back(surface);
            surface = surface->m_parent.lock();
            if (std::ranges::find(visited, surface) != visited.end())
                return false;
        }
        return false;
    }
}

namespace Expanse::Mode {
    bool isExpanse(const PHLWORKSPACE& workspace) {
        /* The real check (Mode.cpp) is dynamic_cast to the expanse layout
           algorithm. The harness marks that workspace with m_expanse. */
        return workspace && !workspace->m_isSpecialWorkspace && workspace->m_expanse;
    }

    std::string layoutName(const PHLWORKSPACE& workspace) {
        if (!workspace)
            return "?";
        return isExpanse(workspace) ? "expanse" : "tiling";
    }
}

namespace Expanse::Toast {
    void show(const std::string&) {}
}

uint64_t CEventLoopManager::doLater(const std::function<void()>& fn) {
    /* Hyprland v0.56.2 src/managers/eventLoop/EventLoopManager.cpp:215.
       The callback runs on a later idle turn, not inside doLater. */
    const uint64_t SEQ = ++g_laterSeq;
    g_laters.push_back({SEQ, fn});
    return SEQ;
}

void CEventLoopManager::removeDoLater(uint64_t seq) {
    std::erase_if(g_laters, [&](const SLater& entry) { return entry.seq == seq; });
}

wl_event_source* wl_event_loop_add_timer(wl_event_loop*, wl_event_loop_timer_func_t func, void* data) {
    auto timer = std::make_unique<STimer>();
    timer->func = func;
    timer->data = data;
    const auto SOURCE = rc<wl_event_source*>(timer.get());
    g_timers.push_back(std::move(timer));
    return SOURCE;
}

int wl_event_source_timer_update(wl_event_source* source, int) {
    rc<STimer*>(source)->armed = true;
    return 0;
}

int wl_event_source_remove(wl_event_source* source) {
    auto* timer = rc<STimer*>(source);
    timer->armed = false;
    timer->func  = nullptr;
    return 0;
}

namespace Config::Actions {
    void moveFocus(Math::eDirection) {}
    bool changeWorkspace(SP<CWorkspace>) { return true; }
}

void CXDGDialogV1Resource::setModal() {
    /* XDGDialog.cpp:14 */
    modal = true;
    updateWindow();
}

void CXDGDialogV1Resource::unsetModal() {
    /* XDGDialog.cpp:19 */
    modal = false;
    updateWindow();
}

void CXDGDialogV1Resource::updateWindow() {
    /* XDGDialog.cpp:25. This notifies rules on the parent window. It does not
       set CWindow::isModal (that reads only the X11 modal flag). */
    if (!m_toplevel || !m_toplevel->m_parent)
        return;
    const auto PARENT = m_toplevel->m_parent->m_window.lock();
    if (!PARENT)
        return;
    (void)PARENT;
}

void CXDGToplevelResource::setNewParent(SP<CXDGToplevelResource> newParent) {
    /* XDGShell.cpp:295. A client may name any toplevel it holds. The only
       refusals are a self-parent and a parent cycle. */
    if (m_parent)
        std::erase(m_parent->m_children, m_self);

    if (newParent) {
        if (m_self == newParent)
            return;

        std::function<bool(WP<CXDGToplevelResource>, WP<CXDGToplevelResource>)> exploreChildren =
            [&](WP<CXDGToplevelResource> toplevel, WP<CXDGToplevelResource> target) -> bool {
            bool any = false;
            for (const auto& child : toplevel->m_children) {
                if (child == target)
                    return true;
                any = any || exploreChildren(child, target);
                if (any)
                    break;
            }
            return any;
        };
        if (m_self && exploreChildren(m_self, newParent))
            return;
    }

    m_parent = newParent;
    if (m_parent) {
        m_parent->m_children.emplace_back(m_self);
        if (m_parent->m_window && m_parent->m_window->m_pinned && m_self && m_self->m_window)
            m_self->m_window->m_pinned = true;
    }
}

bool CXDGToplevelResource::anyChildModal() {
    /* XDGShell.cpp:350 */
    return std::ranges::any_of(m_children, [](const auto& child) { return child && child->m_dialog && child->m_dialog->modal; });
}

void CXWaylandSurface::setModalState() {
    /* XWM.cpp:253, the _NET_WM_STATE_MODAL atom. */
    m_modal = true;
}

void CXWaylandSurface::setTransientFor(SP<CXWaylandSurface> parent) {
    /* XWM.cpp:282. `parent` stands in for windowForXID of the client's XID. */
    if (!parent)
        return;
    if (lookupParentExists(m_self.lock(), parent))
        return;
    m_parent = parent;
    parent->m_children.emplace_back(m_self);
}

bool CWindow::isX11OverrideRedirect() {
    /* Window.cpp:1677 */
    return m_xwaylandSurface && m_xwaylandSurface->m_overrideRedirect;
}

bool CWindow::isModal() {
    /* Window.cpp:1681. Wayland xdg-dialog modal is not consulted. */
    return m_xwaylandSurface && m_xwaylandSurface->m_modal;
}

PHLWINDOW CWindow::x11Parent() const {
    /* Window.cpp:597 */
    if (!m_isX11 || !m_xwaylandSurface || !m_xwaylandSurface->m_parent)
        return nullptr;
    for (const auto& window : Desktop::windowState()->windows()) {
        if (!window->m_isX11)
            continue;
        if (window->m_xwaylandSurface == m_xwaylandSurface->m_parent)
            return window;
    }
    return nullptr;
}

PHLWINDOW CWindow::parent() {
    /* Window.cpp:1805 */
    if (m_isX11) {
        auto parent = x11Parent();
        if (!validMapped(parent))
            return nullptr;
        return parent;
    }
    if (!m_xdgSurface || !m_xdgSurface->m_toplevel || !m_xdgSurface->m_toplevel->m_parent)
        return nullptr;
    if (!m_xdgSurface->m_toplevel->m_parent->m_window || !validMapped(m_xdgSurface->m_toplevel->m_parent->m_window))
        return nullptr;
    return m_xdgSurface->m_toplevel->m_parent->m_window.lock();
}

std::string CWindow::fetchClass() const {
    /* Window.cpp:1502 */
    if (!m_isX11) {
        if (m_xdgSurface && m_xdgSurface->m_toplevel)
            return m_xdgSurface->m_toplevel->m_state.appid;
    } else if (m_xwaylandSurface)
        return m_xwaylandSurface->m_state.appid;
    return "";
}

std::string CWindow::fetchTitle() const {
    /* Window.cpp:1490 */
    if (!m_isX11) {
        if (m_xdgSurface && m_xdgSurface->m_toplevel)
            return m_xdgSurface->m_toplevel->m_state.title;
    } else if (m_xwaylandSurface)
        return m_xwaylandSurface->m_state.title;
    return "";
}

void CWindow::mapWindow() {
    /* Window.cpp:2078-2081 copies the client class, then :2444 focuses the new
       window, then :2555 emits openLate. The plugin's listener is main.cpp:459. */
    m_isMapped     = true;
    m_title        = fetchTitle();
    m_initialTitle = m_title;
    m_initialClass = fetchClass();
    m_class        = m_initialClass;

    const bool TAKE_FOCUS = !m_ruleApplicator || true;
    if (TAKE_FOCUS && (!isX11OverrideRedirect() || (m_isX11 && m_xwaylandSurface && m_xwaylandSurface->wantsFocus())))
        Desktop::focusState()->fullWindowFocus(m_self.lock(), Desktop::FOCUS_REASON_NEW_WINDOW);

    g_canvas.onWindowOpen(m_self.lock());
    g_canvas.damageDesktopMaps();
}

namespace Desktop::View {
    SP<CWLSurface> CWLSurface::fromResource(SP<CWLSurfaceResource>) { return nullptr; }
    SP<CView>      CWLSurface::view() { return nullptr; }
    SP<CLayerSurface> CLayerSurface::fromView(SP<CView>) { return nullptr; }
    PHLWINDOW CWindow::fromView(SP<CView>) { return nullptr; }
}

namespace Desktop {
    CFocusState*  focusState() { return &g_focus; }
    CWindowState* windowState() { return &g_windows; }

    void CWindowState::raise(PHLWINDOW window) {
        auto& list = m_windows;
        std::erase(list, window);
        if (window)
            list.push_back(window);
    }

    void CFocusState::fullWindowFocus(PHLWINDOW pWindow, eFocusReason reason) {
        /* FocusState.cpp:73. modal_parent_blocking defaults to true
           (src/config/values/ConfigValues.cpp:193) and only refuses focus to a
           window that already has a modal child, not to the dialog itself. */
        m_previous = m_window;
        if (pWindow && pWindow->m_xdgSurface && pWindow->m_xdgSurface->m_toplevel && pWindow->m_xdgSurface->m_toplevel->anyChildModal())
            return;

        /* FocusState.cpp:115 and :162, the checks that apply to these windows. */
        if (pWindow && pWindow->m_isX11 && pWindow->isX11OverrideRedirect() && pWindow->m_xwaylandSurface && !pWindow->m_xwaylandSurface->wantsFocus())
            return;
        if (!pWindow || !validMapped(pWindow)) {
            m_window.reset();
            g_keyboardFocus.reset();
            g_canvas.onFocus(nullptr, reason);
            return;
        }
        if (!pWindow->m_workspace || !pWindow->m_workspace->isVisible())
            return;

        m_window = pWindow;
        /* FocusState.cpp:251 setKeyboardFocus to the window's surface.
           SeatManager::sendKeyboardKey delivers to that surface's client. */
        g_keyboardFocus = pWindow;
        g_canvas.onFocus(pWindow, reason);
    }
}

namespace Fullscreen {
    CFullscreenController* controller() { return &g_fullscreen; }
}

namespace State {
    CMonitorState*   monitorState() { return &g_monitors; }
    CWorkspaceState* workspaceState() { return &g_workspaces; }
}

namespace ExpanseTest {
    bool drainLaters() {
        auto pending = std::move(g_laters);
        g_laters.clear();
        for (auto& entry : pending) {
            if (entry.fn)
                entry.fn();
        }
        return !pending.empty();
    }

    bool fireTimers() {
        std::vector<STimer*> due;
        for (auto& timer : g_timers)
            if (timer->armed && timer->func)
                due.push_back(timer.get());
        for (auto* timer : due)
            timer->armed = false;
        for (auto* timer : due)
            if (timer->func)
                timer->func(timer->data);
        return !due.empty();
    }

    void settle() {
        for (int turn = 0; turn < 16; ++turn) {
            const bool LATERS = drainLaters();
            const bool TIMERS = fireTimers();
            if (!LATERS && !TIMERS)
                return;
        }
    }

    PHLWINDOW keyboardFocus() { return g_keyboardFocus; }

    bool deliverKey(uint32_t keycode) {
        /* main.cpp:411 cancels the key when onKey swallows it.
           InputManager.cpp:1629 emits the key, and :1631 returns before
           SeatManager::sendKeyboardKey (SeatManager.cpp:255) when cancelled. */
        const bool SWALLOWED = g_canvas.onKey(keycode, true);
        if (SWALLOWED)
            return false;
        return g_keyboardFocus != nullptr;
    }

    void installGlobals() {
        g_layoutManager      = &g_layout;
        g_pHyprRenderer      = &g_renderer;
        g_pInputManager      = &g_input;
        g_pSeatManager       = &g_seat;
        g_pCompositor        = &g_compositor;
        g_pEventLoopManager  = &g_loop;
        g_compositor.m_wlEventLoop = &g_wlLoop;
        Log::logger          = &g_logger;
        Pointer::Cursor::overrideController = &g_cursor;
    }

    PHLMONITOR makeMonitor() {
        auto monitor = makeShared<CMonitor>();
        monitor->m_position = {0, 0};
        monitor->m_size     = {1920, 1080};
        g_monitors.m_monitors.push_back(monitor);
        g_focus.m_monitor = monitor;
        return monitor;
    }

    PHLWORKSPACE makeWorkspace(PHLMONITOR monitor, const std::string& name, bool expanse) {
        auto workspace = makeShared<CWorkspace>();
        workspace->m_name    = name;
        workspace->m_expanse = expanse;
        workspace->m_monitor = monitor;
        workspace->m_visible = true;
        monitor->m_activeWorkspace = workspace;
        g_workspaces.m_workspaces.push_back(workspace);
        return workspace;
    }

    static void track(const PHLWINDOW& window) {
        g_windows.m_windows.push_back(window);
    }

    PHLWINDOW makeWaylandWindow(PHLWORKSPACE workspace, const char* appId) {
        /* CWindow::create(SP<CXDGSurfaceResource>), Window.cpp:141, which
           stores the window on the toplevel before map. */
        auto surface  = makeShared<CXDGSurfaceResource>();
        auto toplevel = makeShared<CXDGToplevelResource>();
        toplevel->m_self     = toplevel;
        surface->m_toplevel  = toplevel;
        if (appId)
            toplevel->setAppId(appId);
        auto window = makeShared<CWindow>();
        window->m_self        = window;
        window->m_keepXdg     = surface;
        window->m_xdgSurface  = surface;
        toplevel->m_window    = window;
        window->m_workspace   = workspace;
        window->m_monitor     = workspace ? workspace->m_monitor : PHLMONITORREF{};
        window->m_isFloating  = true;
        window->m_box         = {200, 160, 640, 480};
        track(window);
        return window;
    }

    PHLWINDOW makeX11Window(PHLWORKSPACE workspace, const char* appId) {
        /* CWindow::create(SP<CXWaylandSurface>), Window.cpp:103. */
        auto surface = makeShared<CXWaylandSurface>();
        surface->m_self = surface;
        if (appId)
            surface->setWmClass(appId);
        auto window = makeShared<CWindow>();
        window->m_self            = window;
        window->m_isX11           = true;
        window->m_keepX11         = surface;
        window->m_xwaylandSurface = surface;
        window->m_workspace       = workspace;
        window->m_monitor         = workspace ? workspace->m_monitor : PHLMONITORREF{};
        window->m_isFloating      = true;
        window->m_box             = {220, 180, 640, 480};
        track(window);
        return window;
    }

    void place(PHLWINDOW window, double x, double y, double w, double h) {
        window->m_box = {x, y, w, h};
    }
}
