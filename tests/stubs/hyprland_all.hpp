#pragma once
// Types the plugin names, enough to compile the overview input path and run it
// against a Hyprland 0.56.2 pointer-event model. Not a second compositor.

#include <hyprutils/math/Box.hpp>
#include <hyprutils/math/Vector2D.hpp>
#include <hyprutils/memory/SharedPtr.hpp>
#include <hyprutils/memory/UniquePtr.hpp>
#include <hyprutils/memory/WeakPtr.hpp>
#include <hyprutils/signal/Signal.hpp>

#include <wayland-server-core.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <typeinfo>
#include <utility>
#include <vector>

using namespace Hyprutils::Math;
using namespace Hyprutils::Memory;

template <typename T>
using SP = CSharedPointer<T>;
template <typename T>
using WP = CWeakPointer<T>;
template <typename T>
using UP = CUniquePointer<T>;

using HANDLE = void*;

namespace Desktop::View {
    class CWindow;
    class CLayerSurface;
    class IView;
    class CWLSurface;
}
namespace Monitor {
    class CMonitor;
}
class CWorkspace;
class CSpace;

struct CHyprColor {
    float r = 0, g = 0, b = 0, a = 0;
};

#define APICALL
#define EXPORT
#define HYPRLAND_API_VERSION "0.56.2"

struct PLUGIN_DESCRIPTION_INFO {
    std::string name;
    std::string description;
    std::string author;
    std::string version;
};

struct lua_State;
using lua_CFunction = int (*)(lua_State*);
inline void          lua_pushcfunction(lua_State*, lua_CFunction) {}
inline long          lua_tointeger(lua_State*, int) {
    return 0;
}
using lua_Integer = long;
inline void lua_pushinteger(lua_State*, lua_Integer) {}
inline long luaL_optinteger(lua_State*, int, long def) {
    return def;
}
inline void lua_pushcclosure(lua_State*, lua_CFunction, int) {}
inline const char* luaL_checkstring(lua_State*, int) {
    return "";
}
inline int luaL_error(lua_State*, const char*, ...) {
    return 0;
}
#define lua_upvalueindex(i) (i)

using Hyprutils::Signal::CHyprSignalListener;

inline const char* __hyprland_api_get_hash() {
    return "expanse-pointer-test";
}
inline const char* __hyprland_api_get_client_hash() {
    return "expanse-pointer-test";
}

struct wl_client;

namespace Log {
    enum eLevel { INFO, ERR, DEBUG, CRIT };
    struct CLogger {
        template <typename... Args>
        void log(eLevel, std::format_string<Args...>, Args&&...) {}
    };
    inline CLogger* logger = new CLogger;
}

namespace Config {
    using BOOL    = bool;
    using INTEGER = int64_t;
    using STRING  = std::string;

    template <typename T>
    class CConfigValue {
      public:
        explicit CConfigValue(const char*) {}
        T&       operator*() { return m_value; }
        const T& operator*() const { return m_value; }

      private:
        T m_value{};
    };
    // Hot corner stays off in this harness so a test move cannot toggle the canvas.
    template <>
    class CConfigValue<std::string> {
      public:
        explicit CConfigValue(const char*) {}
        std::string&       operator*() { return m_value; }
        const std::string& operator*() const { return m_value; }

      private:
        std::string m_value = "off";
    };

    namespace Values {
        struct CBoolValue {
            CBoolValue(const char*, const char*, bool) {}
        };
        struct CStringValue {
            CStringValue(const char*, const char*, const std::string&) {}
        };
    }
    namespace Actions {
        inline void changeWorkspace(SP<CWorkspace>) {}
    }
}

using Config::CConfigValue;

struct SDispatchResult {};
enum eHyprCtlOutputFormat { HYPRCTL_FORMAT_NORMAL };

struct SHyprCtlCommand {
    const char*                                                          name = "";
    bool                                                                 exact = false;
    std::function<std::string(eHyprCtlOutputFormat, std::string)>       fn;
};

namespace Math {
    enum eDirection { DIRECTION_LEFT, DIRECTION_RIGHT, DIRECTION_UP, DIRECTION_DOWN, DIRECTION_DEFAULT };
}

namespace Config::Actions {
    inline void moveFocus(Math::eDirection) {}
}

namespace Layout {
    enum eRectCorner { CORNER_NONE };
    enum eRecalculateReason { RECALCULATE_NONE };

    struct SDesired {
        Vector2D                size;
        std::optional<Vector2D> pos;
    };

    class ITarget {
      public:
        virtual ~ITarget() = default;
        virtual SP<Desktop::View::CWindow> window() { return nullptr; }
        virtual CBox                             position() { return {}; }
        virtual bool                             floating() { return true; }
        virtual void                             setPositionGlobal(const CBox&) {}
        virtual void                             warpPositionSize() {}
        virtual SP<::CSpace>                    space();
        virtual std::optional<SDesired>         desiredGeometry() { return std::nullopt; }
    };

    struct CLayoutParent {
        SP<::CSpace> space();
    };

    // Returned to Expanse::Mode::isExpanse. Points at the real CExpanseAlgorithm
    // the plugin's factory built; it does not own that object.
    struct STiledPtr {
        class ITiledAlgorithm* p = nullptr;
        explicit               operator bool() const { return p != nullptr; }
        ITiledAlgorithm*       get() const { return p; }
        ITiledAlgorithm*       operator->() const { return p; }
    };

    class ITiledAlgorithm {
      public:
        virtual ~ITiledAlgorithm() = default;
        virtual void                       newTarget(SP<ITarget>) {}
        virtual void                       movedTarget(SP<ITarget>, std::optional<Vector2D>) {}
        virtual void                       removeTarget(SP<ITarget>) {}
        virtual void                       resizeTarget(const Vector2D&, SP<ITarget>, eRectCorner) {}
        virtual void                       recalculate(eRecalculateReason) {}
        virtual void                       swapTargets(SP<ITarget>, SP<ITarget>) {}
        virtual void                       moveTargetInDirection(SP<ITarget>, Math::eDirection, bool) {}
        virtual SP<ITarget>                getNextCandidate(SP<ITarget>) { return nullptr; }
        virtual std::optional<std::string> layoutName() const { return std::nullopt; }

      protected:
        WP<CLayoutParent> m_parent;
    };
}

struct CWLSurfaceResource {
    wl_client* m_client = nullptr;
    wl_client* client() const { return m_client; }
};

struct CWLSeatResource {
    wl_client* m_client = nullptr;
    wl_client* client() const { return m_client; }
};

namespace Desktop::View {
    enum eViewType : uint8_t { VIEW_TYPE_WINDOW = 0, VIEW_TYPE_LAYER_SURFACE = 1 };
    struct IGeometric {
        enum { GEOMETRIC_CURRENT, GEOMETRIC_GOAL };
    };

    class IView {
      public:
        virtual ~IView() = default;
        virtual eViewType type() const { return VIEW_TYPE_WINDOW; }
    };

    class CGroup {
      public:
        size_t size() const { return 1; }
    };

    class CTagKeeper {
      public:
        bool isTagged(const std::string&) const { return false; }
    };

    class CRuleApplicator {
      public:
        CTagKeeper m_tagKeeper;
        struct SOpt {
            bool valueOrDefault() const { return false; }
        };
        SOpt confinePointer() { return {}; }
        SOpt noFollowMouse() { return {}; }
    };

    class CWindow : public IView {
      public:
        bool        m_isMapped      = false;
        bool        m_pinned        = false;
        bool        m_isFloating    = true;
        bool        m_isX11         = false;
        double      m_X11SurfaceScaledBy = 1;
        std::string m_title;
        std::string m_class;
        std::string m_initialClass;
        std::string m_initialTitle;
        Vector2D    m_relativeCursorCoordsOnLastWarp;
        SP<class CWorkspace> m_workspace;
        WP<Monitor::CMonitor> m_monitor;
        SP<CGroup>           m_group;
        SP<CRuleApplicator>  m_ruleApplicator = makeShared<CRuleApplicator>();
        SP<Layout::ITarget>  m_target;

        eViewType type() const override { return VIEW_TYPE_WINDOW; }
        Vector2D  position(int) const { return {0, 0}; }
        Vector2D  size(int) const { return {100, 100}; }
        CBox      layoutBox() const { return {position(IGeometric::GEOMETRIC_GOAL), size(IGeometric::GEOMETRIC_GOAL)}; }
        bool      isHidden() const { return false; }
        bool      isModal() const { return false; }
        bool      isX11OverrideRedirect() const { return false; }
        SP<CWindow> parent() { return nullptr; }
        SP<Layout::ITarget> layoutTarget() { return m_target; }
        double    rounding() const { return 0; }
        int       getPID() const { return 0; }
        void      warpCursor() {}
        void      sendClose() {}
        bool      acceptsInput() const { return true; }

        static SP<CWindow> fromView(IView* view);
    };

    class CLayerSurface : public IView {
      public:
        int m_layer = 0;
        eViewType type() const override { return VIEW_TYPE_LAYER_SURFACE; }
        static SP<CLayerSurface> fromView(IView*) { return nullptr; }
    };

    class CWLSurface {
      public:
        IView* view() { return m_view; }
        IView* m_view = nullptr;
        static SP<CWLSurface> fromResource(SP<CWLSurfaceResource> resource);
    };
}

class CWorkspace {
  public:
    std::string                 m_name;
    int64_t                     m_id = 1;
    bool                        m_isSpecialWorkspace = false;
    WP<Monitor::CMonitor> m_monitor;
    SP<class CSpace>            m_space;
    bool                        inert() const { return false; }
    bool                        isVisible() const { return true; }
    struct CAnimVar {
        void warp() {}
    };
    SP<CAnimVar> m_renderOffset = makeShared<CAnimVar>();
    SP<CAnimVar> m_alpha        = makeShared<CAnimVar>();
};

class CAlgorithm {
  public:
    Layout::STiledPtr tiledAlgo();
};

class CSpace {
  public:
    CAlgorithm*    algorithm() { return &m_algorithm; }
    CBox           workArea() const { return {0, 0, 1920, 1080}; }
    SP<CWorkspace> workspace() { return m_workspace.lock(); }
    WP<CWorkspace> m_workspace;
    CAlgorithm     m_algorithm;
};

namespace Monitor {
    class CMonitor {
      public:
        Vector2D       m_position;
        Vector2D       m_size{1920, 1080};
        bool           m_enabled = true;
        double         m_scale   = 1;
        std::string    m_name    = "TEST";
        SP<CWorkspace> m_activeWorkspace;
        SP<CWorkspace> m_activeSpecialWorkspace;
        CBox           logicalBoxMinusReserved() const { return {m_position, m_size}; }
    };
}

using PHLWORKSPACE    = SP<CWorkspace>;
using PHLWORKSPACEREF = WP<CWorkspace>;
using PHLWINDOW       = SP<Desktop::View::CWindow>;
using PHLWINDOWREF    = WP<Desktop::View::CWindow>;
using PHLMONITOR      = SP<Monitor::CMonitor>;
using PHLMONITORREF   = WP<Monitor::CMonitor>;
using PHLLS           = SP<Desktop::View::CLayerSurface>;
using PHLLSREF        = WP<Desktop::View::CLayerSurface>;
using PHLVIEW         = SP<Desktop::View::IView>;
using PHLVIEWREF      = WP<Desktop::View::IView>;

namespace Desktop {
    enum eFocusReason : uint8_t { FOCUS_REASON_CLICK = 0, FOCUS_REASON_FFM = 1, FOCUS_REASON_KEYBIND = 2 };

    class CFocusState {
      public:
        PHLMONITOR monitor() { return m_monitor.lock(); }
        PHLWINDOW  window() { return m_window.lock(); }
        void       fullWindowFocus(PHLWINDOW window, eFocusReason) { m_window = window; }
        void       rawWindowFocus(PHLWINDOW window, eFocusReason) { m_window = window; }
        void       rawMonitorFocus(PHLMONITOR monitor) { m_monitor = monitor; }
        void       rawSurfaceFocus(SP<CWLSurfaceResource>, PHLWINDOW window = nullptr) { m_window = window; }

        PHLMONITORREF m_monitor;
        PHLWINDOWREF  m_window;
    };

    class CWindowState {
      public:
        std::vector<PHLWINDOW>& windows() { return m_windows; }
        std::vector<PHLWINDOW>  m_windows;
        void                    raise(const PHLWINDOW&) {}
    };

    inline CFocusState* focusState() {
        static auto* state = new CFocusState;
        return state;
    }
    inline CWindowState* windowState() {
        static auto* state = new CWindowState;
        return state;
    }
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
    inline CMonitorState* monitorState() {
        static auto* state = new CMonitorState;
        return state;
    }
    inline CWorkspaceState* workspaceState() {
        static auto* state = new CWorkspaceState;
        return state;
    }
}

namespace Fullscreen {
    enum eMode { FSMODE_NONE = 0, FSMODE_FULLSCREEN = 1, FSMODE_MAXIMIZED = 2 };
    struct SFullscreenMode {
        eMode internal = FSMODE_NONE;
        eMode client   = FSMODE_NONE;
    };
    class CController {
      public:
        bool            isFullscreen(const PHLWINDOW&) { return false; }
        PHLWINDOW       getFullscreenWindow(const PHLWORKSPACE&) { return nullptr; }
        PHLWINDOW       getFullscreenWindow(const PHLMONITOR&) { return nullptr; }
        SFullscreenMode getFullscreenModes(const PHLWINDOW&) { return {}; }
        SFullscreenMode getFullscreenModes(const PHLWORKSPACE&) { return {}; }
        SFullscreenMode getFullscreenModes(const PHLMONITOR&) { return {}; }
        bool            layoutManagedFS(const PHLWINDOW&) { return false; }
        bool            hasFullscreen(const PHLWORKSPACE&) { return false; }
        bool            hasFullscreen(const PHLMONITOR&) { return false; }
        void            setFullscreenMode(const PHLWINDOW&, eMode, eMode, bool) {}
    };
    inline CController* controller() {
        static auto* controller = new CController;
        return controller;
    }
}

struct CCompositor {
    wl_event_loop* m_wlEventLoop   = nullptr;
    bool           m_isShuttingDown = false;
};
inline CCompositor* g_pCompositor = nullptr;

struct CHyprRenderer {
    void damageMonitor(const PHLMONITOR&) {}
    void damageBox(const CBox&) {}
    void setCursorFromName(const std::string&) {}
    bool shouldRenderCursor() { return false; }
};
inline CHyprRenderer* g_pHyprRenderer = new CHyprRenderer;

struct IPinchBegin {
    uint32_t timeMs  = 0;
    int      fingers = 0;
};
struct IPinchUpdate {
    uint32_t timeMs  = 0;
    int      fingers = 0;
    double   scale   = 1;
};
struct IPinchEnd {
    uint32_t timeMs = 0;
};

struct CInputManager {
    uint32_t      mods = 0;
    Vector2D      mouse{};
    PHLWINDOWREF  m_forcedFocus;
    uint32_t      getModsFromAllKBs() const { return mods; }
    Vector2D      getMouseCoordsInternal() const { return mouse; }
    void          simulateMouseMovement() {}
    void          onPinchBegin(IPinchBegin) {}
    void          onPinchUpdate(IPinchUpdate) {}
    void          onPinchEnd(IPinchEnd) {}
};
inline CInputManager* g_pInputManager = new CInputManager;

struct CEventLoopManager {
    uint64_t seq = 0;
    std::vector<std::pair<uint64_t, std::function<void()>>> queued;
    // Queued, as Hyprland's doLater runs on a later loop turn. The overview
    // input path does not depend on those callbacks having run.
    uint64_t doLater(std::function<void()> fn) {
        queued.emplace_back(++seq, std::move(fn));
        return seq;
    }
    void removeDoLater(uint64_t id) {
        std::erase_if(queued, [&](const auto& item) { return item.first == id; });
    }
};
inline CEventLoopManager* g_pEventLoopManager = new CEventLoopManager;

namespace Pointer::Cursor {
    enum eOverride { CURSOR_OVERRIDE_SPECIAL_ACTION = 0, CURSOR_OVERRIDE_WINDOW_EDGE = 1 };
    struct COverrideController {
        void setOverride(const std::string&, eOverride) {}
        void unsetOverride(eOverride) {}
    };
    inline COverrideController* overrideController = new COverrideController;
}

class CSeatManager {
  public:
    struct {
        WP<CWLSurfaceResource> pointerFocus;
        WP<CWLSeatResource>    pointerFocusResource;
    } m_state;

    // SeatManager::setPointerFocus returns without clearing focus when no mouse
    // is attached (Hyprland 0.56.2 SeatManager.cpp:304-306). The harness has one.
    void*                                  m_mouse = reinterpret_cast<void*>(1);
    bool                                   m_dnd   = false;
    std::vector<SP<CWLSeatResource>>       m_seatResources;

    // Hyprland 0.56.2 SeatManager::setPointerFocus, the part that decides whether
    // a relative-pointer client still has a target. Dnd and enter/leave sends do
    // not change that decision when dnd is inactive.
    void setPointerFocus(SP<CWLSurfaceResource> surf, const Vector2D&) {
        if (m_state.pointerFocus == surf)
            return;
        if (m_dnd && surf)
            return;
        if (!m_mouse)
            return;

        m_state.pointerFocusResource.reset();
        m_state.pointerFocus = surf;
        if (!surf)
            return;

        for (const auto& seat : m_seatResources) {
            if (seat && surf->client() == seat->client()) {
                m_state.pointerFocusResource = seat;
                break;
            }
        }
    }
};
inline CSeatManager* g_pSeatManager = new CSeatManager;

class CDragController {
  public:
    SP<Layout::ITarget> target() { return nullptr; }
    bool                exclusiveDeviceGrab() { return false; }
};

class CLayoutManager {
  public:
    CDragController* dragController() { return &m_drag; }
    void             changeFloatingMode(const SP<Layout::ITarget>&) {}
    void             setTargetGeom(const CBox&, const SP<Layout::ITarget>&) {}
    void             moveMouse(const Vector2D&) {}
    void             bringTargetToTop(const SP<Layout::ITarget>&) {}
    CDragController  m_drag;
};
inline CLayoutManager* g_layoutManager = new CLayoutManager;

enum eRenderStage { RENDER_STAGE_PRE = 0, RENDER_STAGE_WINDOWS = 1 };

struct IPointerButton {
    uint32_t button = 0;
    uint32_t state  = 0;
};
struct IPointerAxis {
    uint32_t axis   = 0;
    double   delta  = 0;
    uint32_t source = 0;
};
struct IKeyboardKey {
    uint32_t keycode = 0;
    uint32_t state   = 0;
};

namespace Event {
    struct SCallbackInfo {
        bool cancelled = false;
    };

    template <typename... Args>
    using Cancellable = Hyprutils::Signal::CSignalT<Args..., SCallbackInfo&>;

    template <typename... Args>
    using Ev = Hyprutils::Signal::CSignalT<Args...>;

    struct SEvents {
        struct {
            Ev<PHLMONITOR>   pre;
            Ev<eRenderStage> stage;
        } render;
        struct {
            struct {
                Cancellable<Vector2D>       move;
                Cancellable<IPointerButton> button;
                Cancellable<IPointerAxis>   axis;
            } mouse;
            struct {
                Cancellable<IKeyboardKey> key;
            } keyboard;
        } input;
        struct {
            struct {
                Cancellable<IPinchBegin>  begin;
                Cancellable<IPinchUpdate> update;
                Cancellable<IPinchEnd>    end;
            } pinch;
        } gesture;
        struct {
            Ev<PHLWINDOW, Desktop::eFocusReason>     active;
            Ev<PHLWINDOW>                            openLate;
            Ev<PHLWINDOW, PHLWORKSPACE>              moveToWorkspace;
            Ev<PHLWINDOW>                            close;
            Ev<PHLWINDOW>                            fullscreen;
        } window;
        struct {
            Ev<>           layoutChanged;
            Ev<PHLMONITOR> preAdded;
            Ev<PHLMONITOR> added;
            Ev<PHLMONITOR> preRemoved;
            Ev<PHLMONITOR> removed;
        } monitor;
        struct {
            Ev<PHLWORKSPACE> active;
        } workspace;
    };

    class CEventBus {
      public:
        SEvents m_events;
    };

    inline UP<CEventBus>& bus() {
        static UP<CEventBus> eventBus = makeUnique<CEventBus>();
        return eventBus;
    }
}

namespace IPointer {
    using SButtonEvent      = IPointerButton;
    using SAxisEvent        = IPointerAxis;
    using SPinchBeginEvent  = IPinchBegin;
    using SPinchUpdateEvent = IPinchUpdate;
    using SPinchEndEvent    = IPinchEnd;
}
namespace IKeyboard {
    using SKeyEvent = IKeyboardKey;
}

#define HL_MODIFIER_SHIFT 1u
#define HL_MODIFIER_CTRL  2u
#define HL_MODIFIER_ALT   4u
#define HL_MODIFIER_META  8u

#define WL_POINTER_BUTTON_STATE_PRESSED 1u
#define WL_KEYBOARD_KEY_STATE_PRESSED   1u
#define WL_POINTER_AXIS_VERTICAL_SCROLL 0u
#define WL_POINTER_AXIS_SOURCE_WHEEL    0u
#define WL_POINTER_AXIS_SOURCE_FINGER   1u

namespace Desktop::View {
    inline SP<CWLSurface> CWLSurface::fromResource(SP<CWLSurfaceResource> resource) {
        if (!resource)
            return nullptr;
        static auto surface = makeShared<CWLSurface>();
        static auto window  = makeShared<CWindow>();
        surface->m_view     = window.get();
        return surface;
    }

    inline SP<CWindow> CWindow::fromView(IView* view) {
        auto* window = dynamic_cast<CWindow*>(view);
        if (!window)
            return nullptr;
        // The harness keeps one focused toplevel. Tests that need the real
        // window use the seat's client, not this helper.
        static SP<CWindow> held;
        if (!held || held.get() != window)
            held = makeShared<CWindow>();
        return held;
    }
}

// moveTargetInDirection's parameter type must be Math::eDirection for Mode.cpp's override.
// Patch the virtual by a matching signature: Mode.cpp will fail to compile if the base
// uses int. Provide a second declaration through a macro? The class already declared int.
// We'll fix the class if the compiler rejects the override.

namespace HyprlandAPI {
    template <typename T>
    inline void addConfigValueV2(HANDLE, SP<T>) {}

    inline void addLuaFunction(HANDLE, const char*, const char*, lua_CFunction) {}

    inline std::function<SDispatchResult(std::string)> g_overviewDispatch;
    inline void addDispatcherV2(HANDLE, const char* name, std::function<SDispatchResult(std::string)> fn) {
        if (name && std::string{name} == "expanse:overview")
            g_overviewDispatch = std::move(fn);
    }

    inline SP<SHyprCtlCommand> registerHyprCtlCommand(HANDLE, SHyprCtlCommand cmd) {
        auto held = makeShared<SHyprCtlCommand>();
        *held     = std::move(cmd);
        return held;
    }

    inline void addNotification(HANDLE, const std::string&, struct CHyprColor, int) {}

    inline UP<Layout::ITiledAlgorithm> g_expanseAlgorithm;
    inline bool addTiledAlgo(HANDLE, const char*, const std::type_info*, std::function<UP<Layout::ITiledAlgorithm>()> factory) {
        g_expanseAlgorithm = factory();
        return g_expanseAlgorithm.get() != nullptr;
    }
    inline void removeAlgo(HANDLE, const char*) {}
    inline void unregisterHyprCtlCommand(HANDLE, SP<SHyprCtlCommand>) {}
}

// The algorithm pointer Expanse::Mode::isExpanse dynamic_casts.
inline SP<::CSpace> Layout::ITarget::space() {
    return nullptr;
}

inline SP<::CSpace> Layout::CLayoutParent::space() {
    return nullptr;
}

inline Layout::STiledPtr CAlgorithm::tiledAlgo() {
    return {HyprlandAPI::g_expanseAlgorithm.get()};
}
