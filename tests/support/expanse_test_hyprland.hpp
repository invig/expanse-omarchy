#pragma once
// Stand-in for the Hyprland 0.56.2 headers this plugin includes.
// Types and methods are the ones Expanse calls. Behaviour that decides the
// finding (how an app id becomes m_initialClass, and that focus does not raise)
// is not reimplemented here: the test applies those steps from the Hyprland
// sources it read, then calls Expanse.

#include <hyprutils/math/Box.hpp>
#include <hyprutils/math/Vector2D.hpp>
#include <hyprutils/memory/Casts.hpp>
#include <hyprutils/memory/SharedPtr.hpp>
#include <hyprutils/memory/UniquePtr.hpp>
#include <hyprutils/memory/WeakPtr.hpp>

#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <wayland-server-core.h>
#include <wayland-server-protocol.h>

using namespace Hyprutils::Math;
using namespace Hyprutils::Memory;

template <typename T>
using SP = CSharedPointer<T>;
template <typename T>
using WP = CWeakPointer<T>;
template <typename T>
using UP = CUniquePointer<T>;

using HANDLE = void*;

namespace Math {
    enum eDirection : int8_t { DIRECTION_DEFAULT = -1, DIRECTION_UP, DIRECTION_RIGHT, DIRECTION_DOWN, DIRECTION_LEFT };
}

namespace Config {
    using BOOL    = bool;
    using INTEGER = int64_t;
    using STRING  = std::string;
}

template <typename T>
class CConfigValue {
  public:
    explicit CConfigValue(const std::string&) {}
    T operator*() const { return T{}; }
};

template <>
inline std::string CConfigValue<std::string>::operator*() const {
    return "bottom";
}

namespace Desktop::View {
    class IView;
    class CWindow;
    class CLayerSurface;
    class IGeometric {
      public:
        enum eGeometricValueType : uint8_t { GEOMETRIC_CURRENT = 0, GEOMETRIC_GOAL };
        virtual ~IGeometric()                                          = default;
        virtual Vector2D position(eGeometricValueType) const           = 0;
        virtual Vector2D size(eGeometricValueType) const               = 0;
    };
    enum eViewType : uint8_t { VIEW_TYPE_WINDOW = 0, VIEW_TYPE_LAYER_SURFACE };
}

namespace Layout {
    class ITarget;
}

class CWorkspace;
class CWLSurfaceResource;

using PHLWORKSPACE    = SP<CWorkspace>;
using PHLWORKSPACEREF = WP<CWorkspace>;
using PHLWINDOW       = SP<Desktop::View::CWindow>;
using PHLWINDOWREF    = WP<Desktop::View::CWindow>;

namespace Monitor {
    class CMonitor;
}
using PHLMONITOR    = SP<Monitor::CMonitor>;
using PHLMONITORREF = WP<Monitor::CMonitor>;

namespace Desktop::Rule {
    struct CTagKeeper {
        bool isTagged(const std::string&) const { return false; }
    };
    class CWindowRuleApplicator {
      public:
        CTagKeeper m_tagKeeper;
    };
}

namespace Layout {
    class ITarget {
      public:
        virtual ~ITarget()                    = default;
        virtual bool floating() const         = 0;
        virtual void warpPositionSize()       = 0;
        virtual CBox position() const         = 0;
        CBox                       geom{};
        bool                       isFloating = true;
        WP<Desktop::View::CWindow> self;
        PHLWINDOW                  window() { return self.lock(); }
    };

    class CWindowTarget : public ITarget {
      public:
        bool floating() const override { return isFloating; }
        void warpPositionSize() override {}
        CBox position() const override { return geom; }
    };
}

namespace Desktop::View {
    class CGroup {
      public:
        size_t size() const { return m_size; }
        size_t m_size = 1;
    };

    class IView {
      public:
        virtual ~IView()           = default;
        virtual eViewType type() const = 0;
    };

    class CWLSurface {
      public:
        static SP<CWLSurface> fromResource(const SP<CWLSurfaceResource>&) { return nullptr; }
        SP<IView>             view() { return nullptr; }
    };

    class CLayerSurface : public IView {
      public:
        eViewType type() const override { return VIEW_TYPE_LAYER_SURFACE; }
        static SP<CLayerSurface> fromView(const SP<IView>&) { return nullptr; }
        int m_layer = 0;
    };

    class CWindow : public IView, public IGeometric {
      public:
        CWindow() { target = makeShared<Layout::CWindowTarget>(); }

        eViewType type() const override { return VIEW_TYPE_WINDOW; }
        Vector2D  position(eGeometricValueType) const override { return target->geom.pos(); }
        Vector2D  size(eGeometricValueType) const override { return target->geom.size(); }
        CBox      layoutBox() const { return target->geom; }
        SP<Layout::ITarget> layoutTarget() { return target; }

        bool        isHidden() const { return m_hidden; }
        bool        isModal() { return m_modal; }
        bool        isX11OverrideRedirect() { return m_overrideRedirect; }
        PHLWINDOW   parent() { return m_parent; }
        pid_t       getPID() { return m_pid; }
        void        warpCursor() {}
        void        sendClose() {}

        static PHLWINDOW fromView(const SP<IView>& view) {
            return view && view->type() == VIEW_TYPE_WINDOW ? dynamicPointerCast<CWindow>(view) : nullptr;
        }

        void setGeom(const CBox& box) { target->geom = box; target->isFloating = true; }

        std::string m_title;
        std::string m_class;
        std::string m_initialTitle;
        std::string m_initialClass;
        PHLWORKSPACE m_workspace;
        PHLMONITORREF m_monitor;
        bool        m_isMapped = false;
        bool        m_pinned   = false;
        bool        m_isFloating = true;
        bool        m_hidden   = false;
        bool        m_modal    = false;
        bool        m_overrideRedirect = false;
        bool        m_isX11    = false;
        pid_t       m_pid      = -1;
        PHLWINDOW   m_parent;
        SP<CGroup>  m_group;
        Vector2D    m_relativeCursorCoordsOnLastWarp{-1, -1};
        SP<Layout::CWindowTarget> target;
        UP<Desktop::Rule::CWindowRuleApplicator> m_ruleApplicator;
    };
}

class CWLSurfaceResource {};

struct SWarp {
    void warp() {}
};

class CWorkspace {
  public:
    bool isVisible() { return m_visible; }
    bool inert() const { return false; }

    std::string   m_name;
    int           m_id                 = 1;
    bool          m_isSpecialWorkspace = false;
    bool          m_visible            = true;
    bool          m_expanse            = true;
    PHLMONITORREF m_monitor;
    PHLWINDOWREF  m_lastFocusedWindow;
    SWarp         m_renderOffsetValue;
    SWarp         m_alphaValue;
    SWarp*        m_renderOffset = &m_renderOffsetValue;
    SWarp*        m_alpha        = &m_alphaValue;
};

namespace Monitor {
    class CMonitor {
      public:
        CBox logicalBoxMinusReserved() const { return {m_position, m_size}; }

        Vector2D     m_position{};
        Vector2D     m_size{};
        bool         m_enabled = true;
        std::string  m_name    = "eDP-1";
        PHLWORKSPACE m_activeWorkspace;
        PHLWORKSPACE m_activeSpecialWorkspace;
    };
}

namespace Desktop {
    enum eFocusReason : uint8_t {
        FOCUS_REASON_UNKNOWN = 0,
        FOCUS_REASON_FFM,
        FOCUS_REASON_KEYBIND,
        FOCUS_REASON_DISPATCH_FOCUSWINDOW,
        FOCUS_REASON_DISPATCH_MOVEWINDOWINTOGROUP,
        FOCUS_REASON_CLICK,
        FOCUS_REASON_OTHER,
        FOCUS_REASON_DESKTOP_STATE_CHANGE,
        FOCUS_REASON_SWITCH_TO_WINDOW_SOFT,
        FOCUS_REASON_SWITCH_TO_WINDOW_HARD,
        FOCUS_REASON_GROUP_CURRENT_WINDOW_CHANGE,
        FOCUS_REASON_WORKSPACE_CHANGE,
        FOCUS_REASON_TOGGLE_SPECIAL_WORKSPACE,
        FOCUS_REASON_UNMAP_WINDOW_TILING,
        FOCUS_REASON_UNMAP_WINDOW_FLOATING,
        FOCUS_REASON_UNMAP_GROUPED_WINDOW,
        FOCUS_REASON_NEW_WINDOW,
        FOCUS_REASON_GHOSTS,
    };

    class CFocusState {
      public:
        void fullWindowFocus(PHLWINDOW window, eFocusReason, SP<CWLSurfaceResource> = nullptr, bool = false) { m_window = std::move(window); }
        PHLWINDOW  window() { return m_window; }
        PHLMONITOR monitor() { return m_monitor; }
        PHLWINDOW  m_window;
        PHLMONITOR m_monitor;
    };

    inline SP<CFocusState> focusState() {
        static SP<CFocusState> state = makeShared<CFocusState>();
        return state;
    }

    class CWindowState {
      public:
        const std::vector<PHLWINDOW>& windows() const { return m_windows; }
        // Hyprland 0.56.2 moves the window to the top of this list. Focus does not.
        void raise(PHLWINDOW window) {
            if (!window)
                return;
            std::erase(m_windows, window);
            m_windows.push_back(std::move(window));
        }
        std::vector<PHLWINDOW> m_windows;
    };

    inline UP<CWindowState>& windowState() {
        static UP<CWindowState> state = makeUnique<CWindowState>();
        return state;
    }
}

namespace State {
    class CMonitorStateTracker {
      public:
        const std::vector<PHLMONITOR>& monitors() const { return m_monitors; }
        std::vector<PHLMONITOR>        m_monitors;
    };
    inline UP<CMonitorStateTracker>& monitorState() {
        static UP<CMonitorStateTracker> state = makeUnique<CMonitorStateTracker>();
        return state;
    }

    class CWorkspaceStateTracker {
      public:
        const std::vector<PHLWORKSPACEREF>& workspaces() const { return m_refs; }
        void                                add(PHLWORKSPACE workspace) {
            m_all.push_back(workspace);
            m_refs.emplace_back(workspace);
        }
        std::vector<PHLWORKSPACE>    m_all;
        std::vector<PHLWORKSPACEREF> m_refs;
    };
    inline UP<CWorkspaceStateTracker>& workspaceState() {
        static UP<CWorkspaceStateTracker> state = makeUnique<CWorkspaceStateTracker>();
        return state;
    }
}

namespace Fullscreen {
    enum eFullscreenMode : int8_t { FSMODE_NONE = 0, FSMODE_MAXIMIZED, FSMODE_FULLSCREEN };
    struct SFullscreenMode {
        eFullscreenMode internal = FSMODE_NONE;
        eFullscreenMode client   = FSMODE_NONE;
    };
    class CFullscreenController {
      public:
        bool isFullscreen(const PHLWINDOW&, const std::optional<eFullscreenMode> = std::nullopt, const std::optional<bool> = std::nullopt) { return false; }
        SFullscreenMode getFullscreenModes(const PHLWINDOW&) { return {}; }
        SFullscreenMode getFullscreenModes(const PHLWORKSPACE&, const std::optional<bool> = std::nullopt) { return {}; }
        bool layoutManagedFS(const PHLWINDOW&) { return false; }
        PHLWINDOW getFullscreenWindow(const PHLWORKSPACE&, bool = false) { return nullptr; }
        bool hasFullscreen(const PHLWORKSPACE&) { return false; }
        void setFullscreenMode(const PHLWINDOW&, std::optional<eFullscreenMode> = std::nullopt, std::optional<eFullscreenMode> = std::nullopt, bool = false) {}
    };
    inline UP<CFullscreenController>& controller() {
        static UP<CFullscreenController> controller = makeUnique<CFullscreenController>();
        return controller;
    }
}

namespace Layout {
    class CLayoutManager {
      public:
        void changeFloatingMode(SP<ITarget> target) {
            if (target)
                target->isFloating = !target->isFloating;
        }
        void setTargetGeom(const CBox& box, SP<ITarget> target) {
            if (target)
                target->geom = box;
        }
        // Hyprland 0.56.2 bringTargetToTop does not change window-list order.
        void bringTargetToTop(SP<ITarget>) {}
    };
}

inline UP<Layout::CLayoutManager> g_layoutManager = makeUnique<Layout::CLayoutManager>();

class CInputManager {
  public:
    uint32_t getModsFromAllKBs() { return 0; }
    Vector2D getMouseCoordsInternal() { return {}; }
    void     simulateMouseMovement() {}
    PHLWINDOWREF m_forcedFocus;
};
inline UP<CInputManager> g_pInputManager = makeUnique<CInputManager>();

namespace Render {
    class IHyprRenderer {
      public:
        void damageMonitor(const PHLMONITOR&) {}
        void damageBox(const CBox&) {}
    };
}
inline UP<Render::IHyprRenderer> g_pHyprRenderer = makeUnique<Render::IHyprRenderer>();

class CSeatManager {
  public:
    struct {
        WP<CWLSurfaceResource> pointerFocus;
    } m_state;
};
inline UP<CSeatManager> g_pSeatManager = makeUnique<CSeatManager>();

class CCompositor {
  public:
    wl_event_loop* m_wlEventLoop = nullptr;
};
inline UP<CCompositor> g_pCompositor = makeUnique<CCompositor>();

class CEventLoopManager {
  public:
    uint64_t doLater(const std::function<void()>& fn) {
        if (!g_pCompositor || !g_pCompositor->m_wlEventLoop)
            return 0;
        auto* held = new std::function<void()>(fn);
        wl_event_loop_add_idle(
            g_pCompositor->m_wlEventLoop,
            [](void* data) {
                auto* call = static_cast<std::function<void()>*>(data);
                auto  fn   = std::move(*call);
                delete call;
                fn();
            },
            held);
        return ++m_seq;
    }
    void removeDoLater(uint64_t) {}

  private:
    uint64_t m_seq = 0;
};
inline UP<CEventLoopManager> g_pEventLoopManager = makeUnique<CEventLoopManager>();

namespace Pointer::Cursor {
    inline constexpr int CURSOR_OVERRIDE_SPECIAL_ACTION = 1;
    class CCursorShapeOverrideController {
      public:
        void unsetOverride(int) {}
        void setOverride(const std::string&, int) {}
    };
    inline UP<CCursorShapeOverrideController> overrideController = makeUnique<CCursorShapeOverrideController>();
}

namespace Config::Actions {
    struct ActionResult {};
    inline ActionResult moveFocus(Math::eDirection) { return {}; }
    inline ActionResult changeWorkspace(const PHLWORKSPACE&) { return {}; }
}

enum eKeyboardModifiers {
    HL_MODIFIER_SHIFT = (1 << 0),
    HL_MODIFIER_CAPS  = (1 << 1),
    HL_MODIFIER_CTRL  = (1 << 2),
    HL_MODIFIER_ALT   = (1 << 3),
    HL_MODIFIER_MOD2  = (1 << 4),
    HL_MODIFIER_MOD3  = (1 << 5),
    HL_MODIFIER_META  = (1 << 6),
    HL_MODIFIER_MOD5  = (1 << 7),
};

class IPointer {
  public:
    struct SAxisEvent {
        uint32_t timeMs = 0;
        uint32_t source = 0;
        uint32_t axis   = 0;
        double   delta  = 0;
    };
};

namespace Log {
    enum eLogLevel { TRACE, DEBUG, INFO, WARN, ERR, LOG_TRACE };
    class CLogger {
      public:
        void log(eLogLevel, const std::string_view&) {}
        template <typename... Args>
        void log(eLogLevel, std::format_string<Args...>, Args&&...) {}
    };
    inline CLogger* logger = new CLogger;
}
