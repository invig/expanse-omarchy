#pragma once

/* Types the Expanse sources name. Behaviour that decides the finding
   (parent, modal, focus, the event loop) is implemented in
   tests/support/hyprland_model.cpp from Hyprland v0.56.2, not here. */

#include <hyprland/src/helpers/memory/Memory.hpp>
#include <hyprutils/math/Box.hpp>
#include <wayland-server-core.h>

#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

using namespace Hyprutils::Math;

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

namespace Math {
    enum eDirection {
        DIRECTION_LEFT,
        DIRECTION_RIGHT,
        DIRECTION_UP,
        DIRECTION_DOWN,
    };
}

namespace Config {
    using INTEGER = int64_t;
    using BOOL    = bool;
    using STRING  = std::string;

    namespace Actions {
        void moveFocus(Math::eDirection);
    }
}

template <typename T>
class CConfigValue {
  public:
    explicit CConfigValue(const char* name) : m_value(initial(name)) {}
    const T& operator*() const { return m_value; }

  private:
    static T initial(const char* name) {
        if constexpr (std::is_same_v<T, Config::STRING>) {
            if (name && std::string{name} == "plugin:expanse:hot_corner")
                return T{"bottom"};
        }
        if constexpr (std::is_same_v<T, Config::BOOL>) {
            if (name && std::string{name} == "plugin:expanse:wallpaper")
                return T{true};
        }
        return T{};
    }
    T m_value;
};

class CWindow;
class CWorkspace;
class CMonitor;
class CXDGToplevelResource;
class CXDGSurfaceResource;
class CXDGDialogV1Resource;
class CXWaylandSurface;
class CWLSurfaceResource;

using PHLWINDOW       = SP<CWindow>;
using PHLWINDOWREF    = WP<CWindow>;
using PHLWORKSPACE    = SP<CWorkspace>;
using PHLWORKSPACEREF = WP<CWorkspace>;
using PHLMONITOR      = SP<CMonitor>;
using PHLMONITORREF   = WP<CMonitor>;

namespace Config::Actions {
    bool changeWorkspace(PHLWORKSPACE workspace);
}

namespace Desktop {
    enum eFocusReason : uint8_t {
        FOCUS_REASON_CLICK,
        FOCUS_REASON_KEYBIND,
        FOCUS_REASON_FFM,
        FOCUS_REASON_NEW_WINDOW,
    };
}

namespace Desktop::View {
    class IGeometric {
      public:
        enum {
            GEOMETRIC_CURRENT,
            GEOMETRIC_GOAL,
        };
    };

    enum eViewType : uint8_t {
        VIEW_TYPE_WINDOW,
        VIEW_TYPE_LAYER_SURFACE,
    };

    class CView {
      public:
        eViewType type() const { return m_type; }
        eViewType m_type = VIEW_TYPE_WINDOW;
    };
}

namespace Layout {
    class ITarget {
      public:
        virtual ~ITarget() = default;
        virtual bool      floating() const { return true; }
        virtual CBox      position() const { return {}; }
        virtual void      warpPositionSize() {}
        virtual PHLWINDOW window() const { return nullptr; }
    };
}

class CLayoutManager {
  public:
    void setTargetGeom(const CBox&, SP<Layout::ITarget>) {}
    void changeFloatingMode(SP<Layout::ITarget>) {}
    void bringTargetToTop(SP<Layout::ITarget>) {}
};

class CHyprRenderer {
  public:
    void damageMonitor(PHLMONITOR) {}
    void damageBox(const CBox&) {}
};

class CInputManager {
  public:
    PHLWINDOWREF m_forcedFocus;
    Vector2D     getMouseCoordsInternal() const { return m_mouse; }
    void         simulateMouseMovement() {}
    uint32_t     getModsFromAllKBs() const { return m_mods; }
    Vector2D     m_mouse{};
    uint32_t     m_mods = 0;
};

class CWLSurfaceResource {};

class CSeatManager {
  public:
    struct {
        WP<CWLSurfaceResource> pointerFocus;
        WP<CWLSurfaceResource> keyboardFocus;
    } m_state;
};

namespace Pointer::Cursor {
    inline constexpr const char* CURSOR_OVERRIDE_SPECIAL_ACTION = "special";
    class COverrideController {
      public:
        void unsetOverride(const char*) {}
        void setOverride(const std::string&, const char*) {}
    };
    inline COverrideController* overrideController = nullptr;
}

class CCompositor {
  public:
    wl_event_loop* m_wlEventLoop = nullptr;
};

class CEventLoopManager {
  public:
    uint64_t doLater(const std::function<void()>& fn);
    void     removeDoLater(uint64_t seq);
};

namespace Log {
    enum eLevel { INFO, DEBUG, ERR, TRACE };
    class CLogger {
      public:
        template <typename... Args>
        void log(eLevel, std::format_string<Args...>, Args&&...) {}
    };
    inline CLogger* logger = nullptr;
}

class CGroup {
  public:
    size_t size() const { return m_size; }
    size_t m_size = 0;
};

class CTagKeeper {
  public:
    bool isTagged(const std::string&) const { return false; }
};

namespace Desktop::Rule {
    class CWindowRuleApplicator {
      public:
        CTagKeeper m_tagKeeper;
    };
}

struct SAnim {
    void warp() {}
};

class CXDGDialogV1Resource {
  public:
    bool                 modal = false;
    WP<CXDGToplevelResource> m_toplevel;

    /* xdg_dialog_v1.set_modal. Hyprland v0.56.2 src/protocols/XDGDialog.cpp:14. */
    void setModal();
    void unsetModal();
    void updateWindow();
};

class CXDGToplevelResource {
  public:
    WP<CXDGToplevelResource>              m_self;
    PHLWINDOWREF                          m_window;
    WP<CXDGToplevelResource>              m_parent;
    WP<CXDGDialogV1Resource>              m_dialog;
    std::vector<WP<CXDGToplevelResource>> m_children;
    struct {
        std::string title;
        std::string appid;
    } m_state;

    /* xdg_toplevel.set_parent. Hyprland v0.56.2 src/protocols/XDGShell.cpp:295. */
    void setNewParent(SP<CXDGToplevelResource> newParent);
    /* xdg_toplevel.set_app_id. XDGShell.cpp:188. */
    void setAppId(const char* id) { m_state.appid = id ? id : ""; }
    bool anyChildModal();
};

class CXDGSurfaceResource {
  public:
    SP<CXDGToplevelResource> m_toplevel;
};

class CXWaylandSurface {
  public:
    bool                              m_modal            = false;
    bool                              m_overrideRedirect = false;
    WP<CXWaylandSurface>              m_parent;
    WP<CXWaylandSurface>              m_self;
    std::vector<WP<CXWaylandSurface>> m_children;
    struct {
        std::string title;
        std::string appid;
    } m_state;
    bool wantsFocus() const { return !m_overrideRedirect; }

    /* WM_CLASS. Hyprland v0.56.2 src/xwayland/XWM.cpp:221. */
    void setWmClass(const char* id) { m_state.appid = id ? id : ""; }
    /* _NET_WM_STATE_MODAL. XWM.cpp:250. */
    void setModalState();
    /* WM_TRANSIENT_FOR. XWM.cpp:282. `parent` is what windowForXID returned. */
    void setTransientFor(SP<CXWaylandSurface> parent);
};

class CMonitor {
  public:
    Vector2D      m_position{};
    Vector2D      m_size{1920, 1080};
    std::string   m_name = "eDP-1";
    int           m_id   = 0;
    bool          m_enabled = true;
    PHLWORKSPACE  m_activeWorkspace;
    CBox          logicalBoxMinusReserved() const { return {m_position, m_size}; }
};

class CWorkspace {
  public:
    std::string   m_name;
    int           m_id                  = 1;
    bool          m_isSpecialWorkspace  = false;
    bool          m_expanse             = false; /* stand-in for the expanse layout algorithm */
    PHLMONITORREF m_monitor;
    SP<SAnim>     m_renderOffset = makeShared<SAnim>();
    SP<SAnim>     m_alpha        = makeShared<SAnim>();
    bool          isVisible() const { return m_visible; }
    bool          inert() const { return m_inert; }
    bool          m_visible = true;
    bool          m_inert   = false;
};

class CWindow {
  public:
    PHLWINDOWREF m_self;
    bool         m_isMapped = false;
    bool         m_isFloating = true;
    bool         m_pinned   = false;
    bool         m_hidden   = false;
    bool         m_isX11    = false;
    std::string  m_title;
    std::string  m_class;
    std::string  m_initialTitle;
    std::string  m_initialClass;
    PHLWORKSPACE m_workspace;
    PHLMONITORREF m_monitor;
    int          m_monitorMovedFrom = -1;
    int64_t      m_pid = 0;
    Vector2D     m_relativeCursorCoordsOnLastWarp{-1, -1};
    SP<CGroup>   m_group;
    UP<Desktop::Rule::CWindowRuleApplicator> m_ruleApplicator = makeUnique<Desktop::Rule::CWindowRuleApplicator>();
    WP<CXDGSurfaceResource> m_xdgSurface;
    WP<CXWaylandSurface>    m_xwaylandSurface;
    /* The protocol objects stay alive with the window, as the client's
       resources do until it destroys them. parent() reads the weak pointers. */
    SP<CXDGSurfaceResource> m_keepXdg;
    SP<CXWaylandSurface>    m_keepX11;
    SP<Layout::ITarget>     m_layoutTarget;
    CBox                    m_box{100, 100, 400, 300};

    Vector2D position(int) const { return m_box.pos(); }
    Vector2D size(int) const { return m_box.size(); }
    CBox     layoutBox() const { return m_box; }
    SP<Layout::ITarget> layoutTarget() const { return m_layoutTarget; }
    bool     isHidden() const { return m_hidden; }
    int64_t  getPID() const { return m_pid; }
    void     sendClose() { m_closed = true; }
    void     warpCursor() {}
    bool     m_closed = false;

    /* Hyprland v0.56.2 src/desktop/view/Window.cpp:1677 and :1681 and :1805. */
    bool      isX11OverrideRedirect();
    bool      isModal();
    PHLWINDOW parent();
    PHLWINDOW x11Parent() const;
    std::string fetchClass() const;
    std::string fetchTitle() const;

    /* The part of CWindow::mapWindow (Window.cpp:2052) this finding depends on:
       class/title copied from the client, then keyboard focus, then openLate. */
    void mapWindow();
};

inline bool validMapped(const PHLWINDOW& w) {
    if (!w)
        return false;
    return w->m_isMapped;
}

inline bool validMapped(const PHLWINDOWREF& w) {
    if (!w)
        return false;
    const auto LOCKED = w.lock();
    if (!LOCKED)
        return false;
    return LOCKED->m_isMapped;
}

namespace Desktop::View {
    class CWLSurface {
      public:
        static SP<CWLSurface> fromResource(SP<CWLSurfaceResource>);
        SP<CView>             view();
    };
    class CLayerSurface {
      public:
        static SP<CLayerSurface> fromView(SP<CView>);
        int                       m_layer = 0;
    };

    /* CanvasInput calls Desktop::View::CWindow::fromView. The window object
       itself is ::CWindow (PHLWINDOW). */
    class CWindow {
      public:
        static PHLWINDOW fromView(SP<CView>);
    };
}

namespace Desktop {
    class CFocusState {
      public:
        PHLWINDOW  window() const { return m_window.lock(); }
        PHLMONITOR monitor() const { return m_monitor.lock(); }
        void       fullWindowFocus(PHLWINDOW window, eFocusReason reason);
        PHLWINDOWREF m_window;
        PHLMONITORREF m_monitor;
        /* The window fullWindowFocus replaced. mapWindow focuses the new
           window before openLate, so this is what was focused then. */
        PHLWINDOWREF m_previous;
    };
    class CWindowState {
      public:
        std::vector<PHLWINDOW>& windows() { return m_windows; }
        void                    raise(PHLWINDOW);
        std::vector<PHLWINDOW>  m_windows;
    };
    CFocusState*  focusState();
    CWindowState* windowState();
}

namespace Fullscreen {
    enum eFullscreenMode : uint8_t { FSMODE_NONE = 0, FSMODE_FULLSCREEN = 1, FSMODE_MAXIMIZED = 2 };
    struct SFullscreenMode {
        eFullscreenMode internal = FSMODE_NONE;
        eFullscreenMode client   = FSMODE_NONE;
    };
    class CFullscreenController {
      public:
        bool            isFullscreen(PHLWINDOW, std::optional<eFullscreenMode> = std::nullopt) { return false; }
        PHLWINDOW       getFullscreenWindow(PHLWORKSPACE) { return nullptr; }
        SFullscreenMode getFullscreenModes(PHLWINDOW) { return {}; }
        bool            layoutManagedFS(PHLWINDOW) { return false; }
        bool            hasFullscreen(PHLWORKSPACE) { return false; }
        void            setFullscreenMode(PHLWINDOW, eFullscreenMode, eFullscreenMode, bool) {}
    };
    CFullscreenController* controller();
}

namespace State {
    class CMonitorState {
      public:
        std::vector<PHLMONITOR>& monitors() { return m_monitors; }
        std::vector<PHLMONITOR>  m_monitors;
    };
    class CWorkspaceState {
      public:
        std::vector<PHLWORKSPACEREF>& workspaces() { return m_workspaces; }
        std::vector<PHLWORKSPACEREF>  m_workspaces;
    };
    CMonitorState*   monitorState();
    CWorkspaceState* workspaceState();
}

class IPointer {
  public:
    struct SAxisEvent {
        uint32_t               timeMs = 0;
        wl_pointer_axis_source source = WL_POINTER_AXIS_SOURCE_WHEEL;
        wl_pointer_axis        axis   = WL_POINTER_AXIS_VERTICAL_SCROLL;
        double                 delta  = 0;
        int32_t                deltaDiscrete = 0;
        bool                   mouse  = false;
    };
};

inline CLayoutManager*   g_layoutManager     = nullptr;
inline CHyprRenderer*    g_pHyprRenderer     = nullptr;
inline CInputManager*    g_pInputManager     = nullptr;
inline CSeatManager*     g_pSeatManager      = nullptr;
inline CCompositor*      g_pCompositor       = nullptr;
inline CEventLoopManager* g_pEventLoopManager = nullptr;

namespace ExpanseTest {
    /* One idle-handler generation, matching CEventLoopManager::doLater. */
    bool drainLaters();
    /* Fire every armed timer once. */
    bool fireTimers();
    void settle();
    PHLWINDOW keyboardFocus();
    /* main.cpp key listener plus InputManager::onKeyboardKey's cancel check.
       True when the key is sent to the focused window's client. */
    bool deliverKey(uint32_t keycode);

    void installGlobals();
    PHLMONITOR makeMonitor();
    PHLWORKSPACE makeWorkspace(PHLMONITOR monitor, const std::string& name, bool expanse);
    PHLWINDOW makeWaylandWindow(PHLWORKSPACE workspace, const char* appId);
    PHLWINDOW makeX11Window(PHLWORKSPACE workspace, const char* appId);
    void      place(PHLWINDOW window, double x, double y, double w, double h);
}
