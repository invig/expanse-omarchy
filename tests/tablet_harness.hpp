#pragma once

// Stand-in for the Hyprland 0.56.2 tablet dispatch and the plugin hooks it
// calls. The event listeners themselves are not reimplemented here: the test
// compiles the block PLUGIN_INIT registers in src/main.cpp. What follows is
// the compositor path those listeners cancel, from the sources read at
// Hyprland v0.56.2 (efb50993780079460b0cbed1363e2166a2de1d9f) and hyprutils
// 5a7b8cf221914ce4714407950e4ffbdddcd8b66f:
//
//   src/helpers/signal/Signal.hpp emit — every listener runs; cancellation is
//       a flag the emitter inspects afterwards, not something emit() applies.
//   src/managers/input/Tablets.cpp onTabletTip / onTabletButton /
//       onTabletAxis / onTabletProximity — emit the cancellable event, return
//       if cancelled, otherwise warp, refocus, and send the tablet protocol.
//   src/managers/input/InputManager.cpp mouseMoveUnified — a cancelled mouse
//       move returns before hit-testing or moving keyboard focus.
//   src/managers/input/Tablets.cpp refocusTablet — the tip is sent to the
//       surface that already has pointer focus, not to a fresh hit test.
//   src/protocols/Tablet.cpp down / motion / buttonTool / pressure /
//       proximityIn — those sends reach only the client the tool is current on.
//
// v0.57.2's onTabletTip (11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947) keeps that
// emit-then-deliver order after an extra "tablet disabled" return.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

struct Vector2D {
    double x = 0;
    double y = 0;

    Vector2D operator+(Vector2D o) const { return {x + o.x, y + o.y}; }
    Vector2D operator-(Vector2D o) const { return {x - o.x, y - o.y}; }
    Vector2D operator*(double s) const { return {x * s, y * s}; }
    Vector2D operator*(Vector2D o) const { return {x * o.x, y * o.y}; }
    Vector2D operator/(double s) const { return {x / s, y / s}; }
};

inline Vector2D operator*(double s, Vector2D v) {
    return v * s;
}

struct CBox {
    double x = 0, y = 0, w = 0, h = 0;

    bool     empty() const { return w <= 0 || h <= 0; }
    Vector2D pos() const { return {x, y}; }
    Vector2D size() const { return {w, h}; }
    bool     containsPoint(Vector2D p) const { return p.x >= x && p.y >= y && p.x < x + w && p.y < y + h; }
};

struct Monitor {
    Vector2D m_position;
    Vector2D m_size;
    bool     m_enabled = true;

    CBox logicalBox() const { return {m_position.x, m_position.y, m_size.x, m_size.y}; }
};

using PHLMONITOR = std::shared_ptr<Monitor>;

namespace State {
    struct CMonitorState {
        std::vector<PHLMONITOR> m_monitors;
        const std::vector<PHLMONITOR>& monitors() const { return m_monitors; }
    };

    // Hyprland spells this State::monitorState()->monitors().
    inline CMonitorState* monitorState() {
        static CMonitorState state;
        return &state;
    }
}

struct CHyprSignalListener {
    std::shared_ptr<void> retain;
};

template <typename... Args>
struct Signal {
    struct Fn {
        std::function<void(Args...)> fn;
    };

    std::vector<std::weak_ptr<Fn>> listeners;

    CHyprSignalListener listen(std::function<void(Args...)> fn) {
        auto held = std::make_shared<Fn>(Fn{std::move(fn)});
        listeners.push_back(held);
        return CHyprSignalListener{held};
    }

    void emit(Args... args) {
        for (auto& weak : listeners)
            if (auto held = weak.lock())
                held->fn(args...);
    }

    void clear() { listeners.clear(); }
};

namespace Event {
    struct SCallbackInfo {
        bool cancelled = false;
    };
}

namespace Desktop {
    enum eFocusReason : uint8_t { FOCUS_REASON_CLICK = 1 };
}

struct Win {
    std::string name;
    CBox        real;
    bool        pinned = false;
    bool        mapped = true;
};

using PHLWINDOW = Win*;

struct PHLWINDOWREF {
    PHLWINDOW window = nullptr;
    PHLWINDOW lock() const { return window; }
};

struct Workspace {};
using PHLWORKSPACE = Workspace*;

enum eRenderStage { RENDER_PRE, RENDER_POST };

namespace IPointer {
    struct SButtonEvent {
        uint32_t button = 0;
        int      state  = 0;
    };
    struct SAxisEvent {
        double delta = 0;
    };
    struct SPinchBeginEvent {};
    struct SPinchEndEvent {};
    struct SPinchUpdateEvent {
        double scale = 1;
    };
}

namespace IKeyboard {
    struct SKeyEvent {
        uint32_t keycode = 0;
        int      state   = 0;
    };
}

inline constexpr int WL_POINTER_BUTTON_STATE_PRESSED = 1;
inline constexpr int WL_KEYBOARD_KEY_STATE_PRESSED   = 1;

class CTablet {
  public:
    bool        m_relativeInput = false;
    bool        m_absolutePos   = false;
    std::string m_boundOutput;
    CBox        m_activeArea;
    CBox        m_boundBox;

    enum eTabletToolAxes : uint16_t {
        HID_TABLET_TOOL_AXIS_X        = 1 << 0,
        HID_TABLET_TOOL_AXIS_Y        = 1 << 1,
        HID_TABLET_TOOL_AXIS_PRESSURE = 1 << 5,
    };

    struct SAxisEvent {
        std::shared_ptr<CTablet> tablet;
        Vector2D                 axis;
        uint32_t                 updatedAxes = 0;
        double                   pressure    = 0;
    };
    struct SButtonEvent {
        std::shared_ptr<CTablet> tablet;
        uint32_t                 button = 0;
        bool                     down   = false;
    };
    struct SProximityEvent {
        std::shared_ptr<CTablet> tablet;
        Vector2D                 proximity;
        bool                     in = false;
    };
    struct STipEvent {
        std::shared_ptr<CTablet> tablet;
        Vector2D                 tip;
        bool                     in = false;
    };
};

struct CEventBus {
    struct {
        struct {
            Signal<PHLMONITOR>  pre;
            Signal<eRenderStage> stage;
        } render;
        struct {
            struct {
                Signal<Vector2D, Event::SCallbackInfo&>               move;
                Signal<IPointer::SButtonEvent, Event::SCallbackInfo&> button;
                Signal<IPointer::SAxisEvent, Event::SCallbackInfo&>   axis;
            } mouse;
            struct {
                Signal<IKeyboard::SKeyEvent, Event::SCallbackInfo&> key;
            } keyboard;
            struct {
                Signal<CTablet::SAxisEvent, Event::SCallbackInfo&>      axis;
                Signal<CTablet::SButtonEvent, Event::SCallbackInfo&>    button;
                Signal<CTablet::SProximityEvent, Event::SCallbackInfo&> proximity;
                Signal<CTablet::STipEvent, Event::SCallbackInfo&>       tip;
            } tablet;
        } input;
        struct {
            Signal<PHLWINDOW, Desktop::eFocusReason> active;
            Signal<PHLWINDOW>                        openLate;
            Signal<PHLWINDOW, PHLWORKSPACE>          moveToWorkspace;
            Signal<PHLWINDOW>                        close;
            Signal<PHLWINDOW>                        fullscreen;
        } window;
        struct {
            Signal<>           layoutChanged;
            Signal<PHLMONITOR> preAdded, added, preRemoved, removed;
        } monitor;
        struct {
            Signal<PHLWORKSPACE> active;
        } workspace;
        struct {
            struct {
                Signal<IPointer::SPinchBeginEvent, Event::SCallbackInfo&>  begin;
                Signal<IPointer::SPinchUpdateEvent, Event::SCallbackInfo&> update;
                Signal<IPointer::SPinchEndEvent, Event::SCallbackInfo&>    end;
            } pinch;
        } gesture;
    } m_events;

    static CEventBus& bus() {
        static CEventBus instance;
        return instance;
    }
};

namespace Event {
    // PLUGIN_INIT uses Event::bus()->m_events, the same shape as Hyprland.
    inline CEventBus* bus() { return &CEventBus::bus(); }
}

struct Delivery {
    std::string window;
    std::string event;
};

struct Seat {
    std::deque<Win>       windows;
    Vector2D              pointer;
    Win*                  pointerFocus  = nullptr;
    Win*                  keyboardFocus = nullptr;
    std::shared_ptr<CTablet> tablet     = std::make_shared<CTablet>();
    bool                  toolActive    = false;
    bool                  toolDown      = false;
    bool                  toolCurrent   = false;
    Win*                  toolSurface   = nullptr;
    std::vector<uint32_t> toolButtons;
    std::vector<Delivery> protocol;

    void reset() {
        windows.clear();
        pointer         = {};
        pointerFocus    = nullptr;
        keyboardFocus   = nullptr;
        tablet          = std::make_shared<CTablet>();
        toolActive      = false;
        toolDown        = false;
        toolCurrent     = false;
        toolSurface     = nullptr;
        toolButtons.clear();
        protocol.clear();
    }

    Win* add(std::string name, CBox real, bool pinned = false) {
        windows.push_back(Win{std::move(name), real, pinned, true});
        return &windows.back();
    }

    // ViewHitTester::windowAt checks pinned windows before other floating ones
    // (Hyprland src/desktop/state/ViewHitTester.cpp). Boxes are the real
    // geometry: Expanse only substitutes the drawn box for the duration of the
    // frame and restores it in RENDER_POST (src/Render.cpp restoreGeometry).
    Win* hitReal(Vector2D pos) const {
        for (auto it = windows.rbegin(); it != windows.rend(); ++it)
            if (it->pinned && it->mapped && it->real.containsPoint(pos))
                return const_cast<Win*>(&*it);
        for (auto it = windows.rbegin(); it != windows.rend(); ++it)
            if (!it->pinned && it->mapped && it->real.containsPoint(pos))
                return const_cast<Win*>(&*it);
        return nullptr;
    }

    bool pinnedAt(Vector2D pos) const {
        for (const auto& window : windows)
            if (window.pinned && window.mapped && window.real.containsPoint(pos))
                return true;
        return false;
    }

    bool onMonitor(Vector2D pos) const {
        for (const auto& monitor : State::monitorState()->monitors())
            if (monitor && monitor->m_enabled && monitor->logicalBox().containsPoint(pos))
                return true;
        return false;
    }

    // transformToActiveRegion then warpAbsolute for one unbound monitor
    // (Tablets.cpp transformToActiveRegion, PointerManager.cpp warpAbsolute).
    Vector2D mapAbsolute(Vector2D abs) const {
        if (!tablet->m_activeArea.empty()) {
            const CBox area = tablet->m_activeArea;
            if (!std::isnan(abs.x))
                abs.x = (abs.x - area.x) / (area.w - area.x);
            if (!std::isnan(abs.y))
                abs.y = (abs.y - area.y) / (area.h - area.y);
        }
        if (!std::isnan(abs.x))
            abs.x = std::clamp(abs.x, 0.0, 1.0);
        if (!std::isnan(abs.y))
            abs.y = std::clamp(abs.y, 0.0, 1.0);

        const auto& monitors = State::monitorState()->monitors();
        Vector2D    topLeft  = monitors.at(0)->m_position;
        Vector2D    bottomRight = monitors.at(0)->m_position + monitors.at(0)->m_size;
        for (size_t i = 1; i < monitors.size(); ++i) {
            const Vector2D extent = monitors[i]->logicalBox().pos() + monitors[i]->logicalBox().size();
            const Vector2D pos    = monitors[i]->logicalBox().pos();
            if (extent.x > bottomRight.x)
                bottomRight.x = extent.x;
            if (extent.y > bottomRight.y)
                bottomRight.y = extent.y;
            if (pos.x < topLeft.x)
                topLeft.x = pos.x;
            if (pos.y < topLeft.y)
                topLeft.y = pos.y;
        }
        CBox mapped{topLeft.x, topLeft.y, bottomRight.x - topLeft.x, bottomRight.y - topLeft.y};
        if (!tablet->m_boundOutput.empty()) {
            // A tablet bound to one output is a different mapping. Untested.
        } else if (tablet->m_absolutePos) {
            mapped.x = tablet->m_boundBox.x;
            mapped.y = tablet->m_boundBox.y;
        } else {
            mapped.x += tablet->m_boundBox.x;
            mapped.y += tablet->m_boundBox.y;
        }
        if (!tablet->m_boundBox.empty()) {
            mapped.w = tablet->m_boundBox.w;
            mapped.h = tablet->m_boundBox.h;
        }
        if (std::isnan(abs.x) || std::isnan(abs.y)) {
            Vector2D kept = pointer;
            if (!std::isnan(abs.x))
                kept.x = mapped.x + mapped.w * abs.x;
            if (!std::isnan(abs.y))
                kept.y = mapped.y + mapped.h * abs.y;
            return kept;
        }
        return {mapped.x + mapped.w * abs.x, mapped.y + mapped.h * abs.y};
    }

    void log(Win* window, const char* event) {
        if (window)
            protocol.push_back({window->name, event});
    }

    void unfocusTool() {
        if (!toolSurface)
            return;
        if (toolDown)
            log(toolSurface, "tip-up");
        for (uint32_t button : toolButtons)
            log(toolSurface, button ? "button-up" : "button-up");
        log(toolSurface, "proximity-out");
        toolSurface = nullptr;
        toolCurrent = false;
    }

    void focusTool(Win* window) {
        if (toolSurface == window || !window)
            return;
        if (toolSurface && toolSurface != window)
            unfocusTool();
        toolSurface = window;
        toolCurrent = true;
        log(window, "proximity-in");
        if (toolDown)
            log(window, "tip-down");
        for (uint32_t button : toolButtons)
            (void)button, log(window, "button-down");
    }

    void refocusTablet(bool motion) {
        if (!pointerFocus || !toolActive) {
            if (toolSurface)
                unfocusTool();
            return;
        }
        focusTool(pointerFocus);
        if (!motion)
            return;
        if (toolCurrent && toolSurface)
            log(toolSurface, "motion");
    }

    void mouseMoveUnified(bool refocusing) {
        Event::SCallbackInfo info;
        CEventBus::bus().m_events.input.mouse.move.emit(pointer, info);
        if (info.cancelled)
            return;
        if (Win* window = hitReal(pointer)) {
            pointerFocus = window;
            if (refocusing)
                keyboardFocus = window;
        }
    }

    void refocus() { mouseMoveUnified(true); }
    void simulateMouseMovement() { mouseMoveUnified(false); }

    void sendDown() {
        if (toolCurrent && toolSurface)
            log(toolSurface, "tip-down");
    }
    void sendUp() {
        if (toolCurrent && toolSurface)
            log(toolSurface, "tip-up");
    }
    void sendButton(bool down) {
        if (toolCurrent && toolSurface)
            log(toolSurface, down ? "button-down" : "button-up");
    }
    void sendPressure() {
        if (toolCurrent && toolSurface)
            log(toolSurface, "pressure");
    }

    void onTabletTip(Vector2D absolute, bool down) {
        CTablet::STipEvent event;
        event.tablet = tablet;
        event.tip    = absolute;
        event.in     = down;
        Event::SCallbackInfo info;
        CEventBus::bus().m_events.input.tablet.tip.emit(event, info);
        if (info.cancelled)
            return;
        if (tablet->m_relativeInput)
            pointer = pointer + Vector2D{0, 0};
        else
            pointer = mapAbsolute(absolute);
        if (down)
            refocus();
        refocusTablet(true);
        if (down)
            sendDown();
        else
            sendUp();
        toolDown = down;
    }

    void onTabletButton(uint32_t button, bool down) {
        CTablet::SButtonEvent event;
        event.tablet = tablet;
        event.button = button;
        event.down   = down;
        Event::SCallbackInfo info;
        CEventBus::bus().m_events.input.tablet.button.emit(event, info);
        if (info.cancelled)
            return;
        if (down)
            refocus();
        sendButton(down);
        if (down)
            toolButtons.push_back(button);
        else
            std::erase(toolButtons, button);
    }

    void onTabletAxis(Vector2D absolute, bool withPressure, double pressure) {
        CTablet::SAxisEvent event;
        event.tablet      = tablet;
        event.axis        = absolute;
        event.updatedAxes = CTablet::HID_TABLET_TOOL_AXIS_X | CTablet::HID_TABLET_TOOL_AXIS_Y;
        if (withPressure) {
            event.updatedAxes |= CTablet::HID_TABLET_TOOL_AXIS_PRESSURE;
            event.pressure = pressure;
        }
        Event::SCallbackInfo info;
        CEventBus::bus().m_events.input.tablet.axis.emit(event, info);
        if (info.cancelled)
            return;
        if (toolActive) {
            if (tablet->m_relativeInput)
                pointer = pointer + Vector2D{0, 0};
            else
                pointer = mapAbsolute(absolute);
            if (!toolDown)
                simulateMouseMovement();
            refocusTablet(true);
        }
        if (withPressure)
            sendPressure();
    }

    void onTabletProximity(Vector2D absolute, bool in) {
        CTablet::SProximityEvent event;
        event.tablet    = tablet;
        event.proximity = absolute;
        event.in        = in;
        Event::SCallbackInfo info;
        CEventBus::bus().m_events.input.tablet.proximity.emit(event, info);
        if (info.cancelled)
            return;
        toolActive = in;
        if (!in) {
            if (toolSurface)
                unfocusTool();
        } else {
            simulateMouseMovement();
            refocusTablet(false);
        }
        (void)absolute;
    }

    void onMouseButton(uint32_t button, bool pressed) {
        IPointer::SButtonEvent event;
        event.button = button;
        event.state  = pressed ? WL_POINTER_BUTTON_STATE_PRESSED : 0;
        Event::SCallbackInfo info;
        CEventBus::bus().m_events.input.mouse.button.emit(event, info);
        if (info.cancelled)
            return;
        if (pointerFocus)
            log(pointerFocus, "mouse-button");
        (void)button;
    }
};

inline Seat g_seat;

struct InputManager {
    Vector2D getMouseCoordsInternal() const { return g_seat.pointer; }
};

inline InputManager  g_inputManager;
inline InputManager* g_pInputManager = &g_inputManager;

inline std::vector<CHyprSignalListener> g_listeners;

namespace Expanse {
    struct CHotCorner {
        std::function<void()> onTrigger;
        void                  onMouseMove(Vector2D) {}
        void                  onButton(bool) {}
        void                  disarm() {}
    };

    inline CHotCorner g_hotCorner;

    // Return values of the live path in src/CanvasInput.cpp: a move or click
    // is swallowed on the canvas monitor unless it lands on a pinned window.
    class CCanvas {
      public:
        bool liveFlag   = false;
        bool pausedFlag = false;

        bool live() const { return liveFlag; }
        bool paused() const { return pausedFlag; }

        bool onMouseMove(Vector2D pos) const {
            if (!liveFlag)
                return false;
            if (!g_seat.onMonitor(pos) || g_seat.pinnedAt(pos))
                return false;
            return true;
        }

        bool onMouseButton(uint32_t, bool) const {
            if (pausedFlag || !liveFlag)
                return false;
            const Vector2D pos = g_pInputManager->getMouseCoordsInternal();
            if (g_seat.pinnedAt(pos) || !g_seat.onMonitor(pos))
                return false;
            return true;
        }

        bool onAxis(const IPointer::SAxisEvent&) const { return onMouseMove(g_pInputManager->getMouseCoordsInternal()); }
        bool onPinchBegin() const { return onMouseMove(g_pInputManager->getMouseCoordsInternal()); }
        bool onPinchUpdate(double) const { return onPinchBegin(); }
        bool onPinchEnd() const { return onPinchBegin(); }
        bool onKey(uint32_t, bool) const { return liveFlag; }

        void onPreRender(PHLMONITOR) {}
        void onFocus(PHLWINDOW, Desktop::eFocusReason) {}
        void onWindowOpen(PHLWINDOW) {}
        void damageDesktopMaps() {}
        void onWindowMoved(PHLWINDOW) {}
        void onWindowClose(PHLWINDOW) {}
        void onFullscreen(PHLWINDOW) {}
        void onScreenChanged() {}
        void onWorkspaceChanged(PHLWORKSPACE) {}
        void toggle() {}
    };

    inline CCanvas g_canvas;

    namespace Render {
        inline void updateParking(bool, Vector2D) {}
        inline void beforeFrame(PHLMONITOR) {}
        inline void onStage(eRenderStage) {}
        inline void prepareLabels() {}
    }
}

namespace Perf {
    inline void frameStart(PHLMONITOR) {}
    struct CPluginTime {};
}

inline void later(std::function<void()>) {}

// The screen position warpAbsolute would produce. Listeners compiled from
// src/main.cpp can call this; it is the same mapping the dispatch uses.
inline Vector2D screenForTabletAbsolute(Vector2D absolute) {
    return g_seat.mapAbsolute(absolute);
}

inline Vector2D absoluteForScreen(Vector2D screen) {
    const auto& monitors = State::monitorState()->monitors();
    const CBox  box      = monitors.at(0)->logicalBox();
    return {(screen.x - box.x) / box.w, (screen.y - box.y) / box.h};
}
