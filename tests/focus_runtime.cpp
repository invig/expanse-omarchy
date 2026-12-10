#include "Canvas.hpp"

namespace Desktop {
    PHLWINDOW CFocusState::window() {
        return m_window;
    }

    PHLMONITOR CFocusState::monitor() {
        if (m_monitor)
            return m_monitor;
        return m_window ? m_window->m_monitor.lock() : nullptr;
    }

    // Hyprland 0.56.2 src/desktop/state/FocusState.cpp fullWindowFocus (line 73)
    // then rawWindowFocus: a mapped window with a visible workspace becomes
    // m_focusWindow (line 178) and the keyboard surface is given to that
    // window's client (rawSurfaceFocus, line 250), then window.active is
    // emitted (line 212). main.cpp:458 turns that into onFocus. Session lock,
    // an exclusive layer shell, and a modal child are not set in this stand-in;
    // none of them is the default for an ordinary toplevel.
    void CFocusState::fullWindowFocus(PHLWINDOW window, eFocusReason reason) {
        if (window && !window->m_workspace)
            return;
        if (window && window->m_ruleApplicator && window->m_ruleApplicator->noFocus().valueOrDefault())
            return;
        m_window = window;
        if (window && window->m_monitor)
            m_monitor = window->m_monitor.lock();
        g_pSeatManager->keyboardClient = window ? window->clientId : 0;
        Expanse::g_canvas.onFocus(window, reason);
    }
}

namespace Expanse::Mode {
    bool isExpanse(const PHLWORKSPACE& workspace) {
        return workspace && workspace->expanse;
    }
    std::string layoutName(const PHLWORKSPACE&) {
        return "expanse";
    }
}

namespace Expanse::Toast {
    void show(const std::string&) {}
}

wl_event_source* wl_event_loop_add_timer(wl_event_loop*, int (*)(void*), void*) {
    return nullptr;
}
int wl_event_source_timer_update(wl_event_source*, int) {
    return 0;
}
void wl_event_source_remove(wl_event_source*) {}
