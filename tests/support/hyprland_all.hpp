#pragma once
// Types the canvas translation units touch. Fullscreen acceptance and the
// event are implemented in hyprland_model.cpp from Hyprland 0.56.2, not here.
#include <hyprutils/math/Box.hpp>
#include <hyprutils/memory/SharedPtr.hpp>
#include <hyprutils/memory/WeakPtr.hpp>
#include <hyprutils/memory/Casts.hpp>

#include <wayland-server-core.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

using namespace Hyprutils::Memory;
using namespace Hyprutils::Math;

template <typename T>
using SP = CSharedPointer<T>;
template <typename T>
using WP = CWeakPointer<T>;

using HANDLE = void*;

namespace IPointer {
    struct SAxisEvent {
        double delta = 0;
    };
}

namespace Math {
    enum eDirection : uint8_t { DIRECTION_LEFT, DIRECTION_RIGHT, DIRECTION_UP, DIRECTION_DOWN };
}

namespace Desktop::View {
    enum eViewType : uint8_t { VIEW_TYPE_WINDOW };
    class IView {
      public:
        virtual ~IView() = default;
    };
    class CWindow;
    enum IGeometric : uint8_t { GEOMETRIC_CURRENT, GEOMETRIC_GOAL };
    enum eSuppressEvents : uint8_t {
        SUPPRESS_NONE       = 0,
        SUPPRESS_FULLSCREEN = 1 << 0,
        SUPPRESS_MAXIMIZE   = 1 << 1,
    };
}

namespace Desktop {
    enum eFocusReason : uint8_t { FOCUS_REASON_CLICK, FOCUS_REASON_KEYBIND, FOCUS_REASON_FFM, FOCUS_REASON_DESKTOP_STATE_CHANGE };
    class CFocusState;
    class CWindowState;
}

class CWorkspace;
class CMonitor;
namespace Layout {
    class ITarget;
    class CLayoutManager;
}
namespace Fullscreen {
    class CFullscreenController;
}
namespace Config {
    using INTEGER = int64_t;
    using BOOL    = int64_t;
    namespace Actions {
        // Hop falls back to Hyprland's movefocus. Not on the fullscreen path.
        inline bool moveFocus(Math::eDirection) {
            return false;
        }
    }
}

template <typename T>
class CConfigValue {
  public:
    explicit CConfigValue(const char*) {
    }
    const T& operator*() const {
        return m_value;
    }
    T m_value{};
};

struct CTagKeeper {
    bool isTagged(const std::string&) const {
        return false;
    }
};

namespace Desktop::Types {
    struct COverridableVar {
        bool value = false;
        int  priority = 0;
        COverridableVar(bool v, int p) : value(v), priority(p) {
        }
    };
}

class CWindowRuleApplicator {
  public:
    CTagKeeper m_tagKeeper;
    bool       m_sync = true;
    struct Sync {
        bool on = true;
        bool valueOrDefault() const {
            return on;
        }
    };
    Sync syncFullscreen() const {
        return {m_sync};
    }
    void syncFullscreenOverride(Desktop::Types::COverridableVar) {
    }
};

class CMonitor {
  public:
    Vector2D    m_position;
    Vector2D    m_size;
    std::string m_name;
    bool        m_enabled = true;
    SP<CWorkspace> m_activeWorkspace;
    SP<CWorkspace> m_activeSpecialWorkspace;
    CBox        logicalBoxMinusReserved() const {
        return {m_position, m_size};
    }
    // Hyprland's logicalBox is the same rectangle the fullscreen handler uses.
    CBox logicalBox() const {
        return {m_position, m_size};
    }
};

using PHLMONITOR    = SP<CMonitor>;
using PHLMONITORREF = WP<CMonitor>;

struct SSpace {};

class CWorkspace {
  public:
    std::string    m_name;
    bool           m_isSpecialWorkspace = false;
    WP<CMonitor>   m_monitor;
    // Stand-in for Mode.cpp's dynamic_cast to CExpanseAlgorithm: that class is
    // local to Mode.cpp. Only the expanse layout reports this name.
    bool           m_expanse = false;
    SP<SSpace>     m_space; // non-null when the workspace has a layout
    bool isVisible() const {
        const auto MON = m_monitor.lock();
        return MON && MON->m_activeWorkspace.get() == this;
    }
    bool inert() const {
        return false;
    }
};

using PHLWORKSPACE    = SP<CWorkspace>;
using PHLWORKSPACEREF = WP<CWorkspace>;

namespace Layout {
    class ITarget {
      public:
        virtual ~ITarget() = default;
        bool floating() const {
            return m_floating;
        }
        CBox position() const {
            return m_box;
        }
        void warpPositionSize() {
            m_current = m_box;
        }
        SP<Desktop::View::CWindow> window() const {
            return m_window.lock();
        }
        void setPositionGlobal(const CBox& box) {
            m_box = box;
            m_current = box;
        }
        std::optional<CBox> desiredGeometry() const {
            return m_box;
        }
        SP<SSpace> space() const {
            return {};
        }
        void rememberFloatingSize(const Vector2D& size) {
            m_remembered = size;
        }
        Vector2D lastFloatingSize() const {
            return m_remembered;
        }
        bool        m_floating = true;
        CBox        m_box;
        CBox        m_current;
        CBox        m_beforeFullscreen;
        bool        m_hasBefore = false;
        Vector2D    m_remembered;
        WP<Desktop::View::CWindow> m_window;
    };
}

namespace Desktop::View {
    class CGroup {
      public:
        int size() const {
            return 1;
        }
    };

    struct SX11State {
        std::optional<bool>      requestsFullscreen;
        std::optional<bool>      requestsMaximize;
        std::optional<uint64_t>  requestsFullscreenMonitor;
        bool                     m_fullscreen = false;
        bool                     m_maximized  = false;
    };
    class CXWaylandSurface {
      public:
        SX11State m_state;
        struct {
            std::vector<std::function<void()>> stateChanged;
            void emit() {
                auto fns = stateChanged;
                for (auto& fn : fns)
                    fn();
            }
        } m_events;
    };

    class CXDGToplevelResource {
      public:
        struct {
            std::optional<bool>     requestsFullscreen;
            std::optional<bool>     requestsMaximize;
            std::optional<uint64_t> requestsFullscreenMonitor;
        } m_state;
        struct {
            std::vector<std::function<void()>> stateChanged;
            void emit() {
                auto fns = stateChanged;
                for (auto& fn : fns)
                    fn();
            }
        } m_events;
    };
    class CXDGSurfaceResource {
      public:
        SP<CXDGToplevelResource> m_toplevel;
    };

    class CWindow : public IView {
      public:
        CWindow() = default;
        virtual ~CWindow() = default;

        Vector2D    m_relativeCursorCoordsOnLastWarp;
        bool        m_isMapped = false;
        bool        m_pinned   = false;
        bool        m_isFloating = true;
        bool        m_hidden   = false;
        bool        m_suppressNextMaximize = false;
        uint64_t    m_suppressedEvents = SUPPRESS_NONE;
        std::string m_class;
        std::string m_title;
        std::string m_initialClass;
        std::string m_initialTitle;
        WP<CMonitor>    m_monitor;
        SP<CWorkspace>  m_workspace;
        SP<CGroup>      m_group;
        SP<Layout::ITarget> m_target;
        // The protocol object owns the surface for as long as the window is
        // mapped. The window itself only keeps the weak pointer Hyprland does.
        SP<CXDGSurfaceResource> m_xdgSurfaceOwner;
        WP<CXDGSurfaceResource> m_xdgSurface;
        SP<CXWaylandSurface>    m_xwaylandSurface;
        SP<CWindowRuleApplicator> m_ruleApplicator = makeShared<CWindowRuleApplicator>();
        WP<CWindow> m_self;
        int64_t     m_pid = 1;

        Vector2D position(IGeometric which) const {
            if (!m_target)
                return {};
            return (which == GEOMETRIC_CURRENT ? m_target->m_current : m_target->m_box).pos();
        }
        Vector2D size(IGeometric which) const {
            if (!m_target)
                return {};
            return (which == GEOMETRIC_CURRENT ? m_target->m_current : m_target->m_box).size();
        }
        SP<Layout::ITarget> layoutTarget() const {
            return m_target;
        }
        CBox layoutBox() const {
            return m_target ? m_target->position() : CBox{};
        }
        void warpCursor() {
        }
        SP<CWindow> parent() const {
            return nullptr;
        }
        bool isModal() const {
            return false;
        }
        bool isX11OverrideRedirect() const {
            return false;
        }
        bool isHidden() const {
            return m_hidden;
        }
        void sendClose() {
        }
        int64_t getPID() const {
            return m_pid;
        }
        void onUpdateState();
    };
}

using PHLWINDOW    = SP<Desktop::View::CWindow>;
using PHLWINDOWREF = WP<Desktop::View::CWindow>;

namespace Desktop {
    class CFocusState {
      public:
        PHLMONITOR monitor() {
            return m_monitor;
        }
        PHLWINDOW window() {
            return m_window;
        }
        void fullWindowFocus(PHLWINDOW window, eFocusReason reason) {
            m_window     = window;
            m_lastReason = reason;
            ++m_focusCount;
        }
        void rawMonitorFocus(PHLMONITOR monitor) {
            m_monitor = monitor;
        }
        PHLWINDOW    m_window;
        PHLMONITOR   m_monitor;
        eFocusReason m_lastReason{};
        int          m_focusCount = 0;
    };
    class CWindowState {
      public:
        const std::vector<PHLWINDOW>& windows() const {
            return m_windows;
        }
        std::vector<PHLWINDOW>& windows() {
            return m_windows;
        }
        void raise(PHLWINDOW window) {
            if (!window)
                return;
            std::erase(m_windows, window);
            m_windows.push_back(window);
            ++m_raises;
        }
        std::vector<PHLWINDOW> m_windows;
        int                    m_raises = 0;
    };
    inline CFocusState* focusState() {
        static CFocusState state;
        return &state;
    }
    inline CWindowState* windowState() {
        static CWindowState state;
        return &state;
    }
}

namespace State {
    class CMonitorState {
      public:
        std::vector<PHLMONITOR>& monitors() {
            return m_monitors;
        }
        std::vector<PHLMONITOR> m_monitors;
    };
    class CWorkspaceState {
      public:
        std::vector<PHLWORKSPACEREF>& workspaces() {
            return m_workspaces;
        }
        std::vector<PHLWORKSPACEREF> m_workspaces;
    };
    inline CMonitorState* monitorState() {
        static CMonitorState state;
        return &state;
    }
    inline CWorkspaceState* workspaceState() {
        static CWorkspaceState state;
        return &state;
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
        bool isFullscreen(const PHLWINDOW window, const std::optional<eFullscreenMode> mode = std::nullopt, const std::optional<bool> covering = std::nullopt);
        SFullscreenMode getFullscreenModes(const PHLWINDOW window);
        bool layoutManagedFS(const PHLWINDOW window);
        bool hasFullscreen(const PHLWORKSPACE workspace, const std::optional<bool> covering = true);
        PHLWINDOW getFullscreenWindow(const PHLWORKSPACE workspace, const std::optional<bool> covering = true);
        SFullscreenMode getFullscreenModes(const PHLWORKSPACE, const std::optional<bool> = true);
        void setFullscreenMode(const PHLWINDOW window, std::optional<eFullscreenMode> internal = std::nullopt, std::optional<eFullscreenMode> client = std::nullopt,
                               std::optional<bool> layoutAware = std::nullopt);
    };
    CFullscreenController* controller();
}

struct SDragController {
    SP<Layout::ITarget> target() const {
        return m_target;
    }
    SP<Layout::ITarget> m_target;
};

namespace Layout {
    class CLayoutManager {
      public:
        void setTargetGeom(const CBox& box, SP<ITarget> target) {
            if (target)
                target->m_box = box;
        }
        void bringTargetToTop(SP<ITarget>) {
            ++m_brought;
        }
        void changeFloatingMode(SP<ITarget> target) {
            if (target)
                target->m_floating = !target->m_floating;
        }
        SDragController* dragController() {
            return &m_drag;
        }
        SDragController m_drag;
        int             m_brought = 0;
    };
}
inline Layout::CLayoutManager* g_layoutManager = new Layout::CLayoutManager();

class CCompositor {
  public:
    wl_event_loop* m_wlEventLoop = nullptr;
};
inline CCompositor* g_pCompositor = new CCompositor();

class CHyprRenderer {
  public:
    void damageMonitor(PHLMONITOR) {
    }
    void damageWindow(PHLWINDOW) {
    }
    void damageBox(const CBox&) {
    }
};
inline CHyprRenderer* g_pHyprRenderer = new CHyprRenderer();

class CInputManager {
  public:
    Vector2D getMouseCoordsInternal() const {
        return m_mouse;
    }
    void simulateMouseMovement() {
    }
    PHLWINDOWREF m_forcedFocus;
    Vector2D     m_mouse;
};
inline CInputManager* g_pInputManager = new CInputManager();

class CEventLoopManager {
  public:
    uint64_t doLater(std::function<void()> fn);
    void     removeDoLater(uint64_t seq);
};
inline CEventLoopManager* g_pEventLoopManager = new CEventLoopManager();

namespace Log {
    enum eLevel { INFO, ERR, DEBUG };
    class CLogger {
      public:
        template <typename... Args>
        void log(eLevel, const char*, Args&&...) {
        }
    };
    inline CLogger* logger = new CLogger();
}

namespace Event {
    struct CFullscreenSignal {
        struct Listener {
            std::function<void(PHLWINDOW)> fn;
        };
        std::vector<Listener*> listeners;
        Listener* listen(std::function<void(PHLWINDOW)> fn) {
            auto* listener = new Listener{std::move(fn)};
            listeners.push_back(listener);
            return listener;
        }
        void emit(PHLWINDOW window) {
            auto copy = listeners;
            for (auto* listener : copy)
                if (listener && listener->fn)
                    listener->fn(window);
        }
    };
    struct SEvents {
        CFullscreenSignal fullscreen;
    };
    struct SWindowEvents {
        SEvents window;
    };
    struct CBus {
        SWindowEvents m_events;
    };
    inline CBus* bus() {
        static CBus b;
        return &b;
    }
}
