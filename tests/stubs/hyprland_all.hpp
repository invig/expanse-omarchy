#pragma once

// Stand-in for the Hyprland headers this plugin includes. The types the focus
// path reads (app id strings, window list order, workspace, monitor) are the
// ones Hyprland fills from the client. Everything else is only here so the
// plugin's own sources compile and the focus command can run.

#include <wayland-server-core.h>
#include <wayland-server-protocol.h>

#include <hyprutils/math/Box.hpp>
#include <hyprutils/memory/SharedPtr.hpp>
#include <hyprutils/memory/UniquePtr.hpp>
#include <hyprutils/memory/WeakPtr.hpp>

#include <sys/types.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

using namespace Hyprutils::Memory;
using namespace Hyprutils::Math;

template <typename T>
using SP = CSharedPointer<T>;
template <typename T>
using WP = CWeakPointer<T>;
template <typename T>
using UP = CUniquePointer<T>;

struct lua_State;
using lua_CFunction = int (*)(lua_State*);
using lua_Integer   = long long;

inline void        lua_pushcfunction(lua_State*, lua_CFunction) {}
inline void        lua_pushinteger(lua_State*, lua_Integer) {}
inline void        lua_pushcclosure(lua_State*, lua_CFunction, int) {}
inline lua_Integer luaL_optinteger(lua_State*, int, lua_Integer fallback) { return fallback; }
inline const char* luaL_checkstring(lua_State*, int) { return ""; }
inline int         luaL_error(lua_State*, const char*, ...) { return 0; }
inline lua_Integer lua_tointeger(lua_State*, int) { return 0; }
inline int         lua_upvalueindex(int index) { return index; }

using HANDLE = void*;

#define APICALL
#define EXPORT
#define HYPRLAND_API_VERSION "stub"

inline const char* __hyprland_api_get_hash() { return "stub"; }
inline const char* __hyprland_api_get_client_hash() { return "stub"; }

struct CHyprColor {
    float r = 0, g = 0, b = 0, a = 0;
};

struct PLUGIN_DESCRIPTION_INFO {
    std::string name, description, author, version;
};

enum eHyprCtlOutputFormat : uint8_t { FORMAT_NORMAL = 0, FORMAT_JSON };

struct SHyprCtlCommand {
    std::string                                                    name;
    bool                                                           exact = true;
    std::function<std::string(eHyprCtlOutputFormat, std::string)> fn;
};

struct SDispatchResult {};

enum eRenderStage : uint8_t { RENDER_PRE = 0, RENDER_BEGIN, RENDER_POST };

struct CHyprSignalListener {};

template <typename... Args>
struct CSignalT {
    template <typename F>
    CHyprSignalListener listen(F&&) { return {}; }
};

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
    enum eDirection : uint8_t { DIRECTION_LEFT, DIRECTION_RIGHT, DIRECTION_UP, DIRECTION_DOWN };
}

namespace Config {
    using BOOL    = bool;
    using INTEGER = int;
    using STRING  = std::string;
    namespace Values {
        struct CBoolValue {
            CBoolValue(const char*, const char*, bool) {}
        };
        struct CStringValue {
            CStringValue(const char*, const char*, std::string) {}
        };
    }
    namespace Actions {
        inline bool moveFocus(Math::eDirection) { return false; }
    }
}

template <typename T>
class CConfigValue {
  public:
    explicit CConfigValue(const char*) {}
    const T& operator*() const { return m_value; }
    T        m_value{};
};

class CWorkspace;
class CWLSurfaceResource;

namespace Monitor {
    class CMonitor;
}
namespace Desktop::View {
    class CWindow;
    class IView;
    class CLayerSurface;
    enum eViewType : uint8_t { VIEW_TYPE_WINDOW = 0, VIEW_TYPE_LAYER_SURFACE };
}

using PHLWORKSPACE    = SP<CWorkspace>;
using PHLWORKSPACEREF = WP<CWorkspace>;
using PHLWINDOW       = SP<Desktop::View::CWindow>;
using PHLWINDOWREF    = WP<Desktop::View::CWindow>;
using PHLMONITOR      = SP<Monitor::CMonitor>;
using PHLMONITORREF   = WP<Monitor::CMonitor>;
using PHLVIEW         = SP<Desktop::View::IView>;

namespace Config::Actions {
    inline bool changeWorkspace(PHLWORKSPACE) { return false; }
}

namespace Layout {
    class ITarget;
    class CSpace;
    class CLayoutManager;
}
namespace Fullscreen {
    enum eFullscreenMode : int8_t { FSMODE_NONE = 0, FSMODE_MAXIMIZED, FSMODE_FULLSCREEN };
    struct SFullscreenMode {
        eFullscreenMode internal = FSMODE_NONE;
        eFullscreenMode client   = FSMODE_NONE;
    };
    class CFullscreenController;
}

namespace Desktop::View {
    class IGeometric {
      public:
        enum eGeometricValueType : uint8_t { GEOMETRIC_CURRENT = 0, GEOMETRIC_GOAL };
        virtual ~IGeometric() = default;
        virtual Vector2D position(eGeometricValueType) const = 0;
        virtual Vector2D size(eGeometricValueType) const     = 0;
    };

    class CWLSurface {
      public:
        static SP<CWLSurface> fromResource(SP<CWLSurfaceResource>) { return nullptr; }
        PHLVIEW               view() { return nullptr; }
        SP<CWLSurfaceResource> resource() { return nullptr; }
    };

    class IView {
      public:
        virtual ~IView() = default;
        virtual eViewType type() const { return VIEW_TYPE_WINDOW; }
    };

    class CLayerSurface : public IView {
      public:
        static SP<CLayerSurface> fromView(PHLVIEW) { return nullptr; }
        bool                     m_mapped = false;
        int                      m_layer  = 0;
        SP<CWLSurface>           wlSurface() { return nullptr; }
    };

    class CGroup {
      public:
        size_t size() const { return 0; }
    };
}

namespace Desktop::Rule {
    struct STagKeeper {
        bool isTagged(const std::string&) const { return false; }
    };
    class CWindowRuleApplicator {
      public:
        STagKeeper m_tagKeeper;
    };
}

class CWorkspace {
  public:
    std::string   m_name;
    int           m_id                 = 1;
    bool          m_isSpecialWorkspace = false;
    // Stand-in for Mode::isExpanse: true when this workspace's layout is Expanse.
    bool          m_layoutExpanse = false;
    PHLMONITORREF m_monitor;
    struct SWarp {
        void warp() {}
    };
    SWarp* m_renderOffset = warpTarget();
    SWarp* m_alpha        = warpTarget();
    static SWarp* warpTarget() {
        static SWarp target;
        return &target;
    }
    bool          inert() const { return false; }
    bool          isVisible() const { return true; }
};

namespace Monitor {
    class CMonitor {
      public:
        Vector2D      m_position;
        Vector2D      m_size{1920, 1080};
        Vector2D      m_transformedSize{1920, 1080};
        float         m_scale   = 1;
        bool          m_enabled = true;
        std::string   m_name    = "eDP-1";
        PHLWORKSPACE  m_activeWorkspace;
        PHLWORKSPACE  m_activeSpecialWorkspace;
        CBox          logicalBoxMinusReserved() const { return {m_position, m_size}; }
    };
}

namespace Layout {
    class ITarget {
      public:
        virtual ~ITarget() = default;
        virtual bool        floating() const { return true; }
        virtual CBox        position() const { return {}; }
        virtual void        warpPositionSize() {}
        virtual PHLWINDOW   window() { return nullptr; }
        virtual void        setPositionGlobal(const CBox&) {}
    };
    class CLayoutManager {
      public:
        void setTargetGeom(const CBox&, SP<ITarget>) {}
        void changeFloatingMode(SP<ITarget>) {}
        void bringTargetToTop(SP<ITarget>) {}
    };
}

namespace Desktop::View {
    class CWindow : public IGeometric {
      public:
        std::string m_class;
        std::string m_initialClass;
        std::string m_initialTitle;
        std::string m_title;
        bool        m_isMapped    = true;
        bool        m_pinned      = false;
        bool        m_isFloating  = true;
        bool        m_hidden      = false;
        Vector2D    m_pos{860, 440};
        Vector2D    m_size{200, 200};
        PHLWORKSPACE m_workspace;
        PHLMONITORREF m_monitor;
        SP<CGroup>    m_group;
        UP<Desktop::Rule::CWindowRuleApplicator> m_ruleApplicator;
        Vector2D      m_relativeCursorCoordsOnLastWarp;
        Vector2D      m_floatingOffset;

        Vector2D position(eGeometricValueType) const override { return m_pos; }
        Vector2D size(eGeometricValueType) const override { return m_size; }
        CBox     layoutBox() const { return {m_pos, m_size}; }
        bool     isHidden() const { return m_hidden; }
        bool     isModal() { return false; }
        bool     isX11OverrideRedirect() { return false; }
        PHLWINDOW parent() { return nullptr; }
        pid_t    getPID() { return 1; }
        SP<Layout::ITarget> layoutTarget() { return nullptr; }
        void     warpCursor(bool = false) {}
        void     sendClose() {}
        static PHLWINDOW fromView(PHLVIEW) { return nullptr; }
        SP<CWLSurface> wlSurface() { return nullptr; }
        float    rounding() const { return 0; }
        float    roundingPower() const { return 2; }
    };
}

namespace Fullscreen {
    class CFullscreenController {
      public:
        bool            isFullscreen(const PHLWINDOW, const std::optional<eFullscreenMode> = std::nullopt, const std::optional<bool> = std::nullopt) { return false; }
        SFullscreenMode getFullscreenModes(const PHLWINDOW) { return {}; }
        SFullscreenMode getFullscreenModes(const PHLWORKSPACE, const std::optional<bool> = std::nullopt) { return {}; }
        bool            layoutManagedFS(const PHLWINDOW) { return false; }
        PHLWINDOW       getFullscreenWindow(const PHLWORKSPACE, const std::optional<bool> = std::nullopt) { return nullptr; }
        void            setFullscreenMode(const PHLWINDOW, std::optional<eFullscreenMode> = std::nullopt, std::optional<eFullscreenMode> = std::nullopt, std::optional<bool> = std::nullopt) {}
    };
    inline UP<CFullscreenController>& controller() {
        static UP<CFullscreenController> state = makeUnique<CFullscreenController>();
        return state;
    }
}

namespace Desktop {
    enum eFocusReason : uint8_t {
        FOCUS_REASON_UNKNOWN = 0,
        FOCUS_REASON_FFM,
        FOCUS_REASON_KEYBIND,
        FOCUS_REASON_CLICK,
        FOCUS_REASON_OTHER,
        FOCUS_REASON_DESKTOP_STATE_CHANGE,
        FOCUS_REASON_NEW_WINDOW,
    };

    // Windows fullWindowFocus was asked to give the keyboard to, in order.
    inline std::vector<PHLWINDOW> g_keyboardFocus;

    class CFocusState {
      public:
        PHLWINDOWREF  m_focusWindow;
        PHLMONITORREF m_focusMonitor;

        void fullWindowFocus(PHLWINDOW window, eFocusReason, SP<CWLSurfaceResource> = nullptr, bool = false) {
            m_focusWindow = window;
            g_keyboardFocus.push_back(window);
        }
        PHLWINDOW  window() { return m_focusWindow.lock(); }
        PHLMONITOR monitor() { return m_focusMonitor.lock(); }
    };

    inline SP<CFocusState>& focusState() {
        static SP<CFocusState> state = makeShared<CFocusState>();
        return state;
    }

    class CWindowState {
      public:
        std::vector<PHLWINDOW> m_windows; // bottom to top, as CWindowState::windows()
        const std::vector<PHLWINDOW>& windows() const { return m_windows; }
        void                          raise(PHLWINDOW) {}
        void                          setWindows(std::vector<PHLWINDOW> windows) { m_windows = std::move(windows); }
    };

    inline UP<CWindowState>& windowState() {
        static UP<CWindowState> state = makeUnique<CWindowState>();
        return state;
    }
}

namespace State {
    class CMonitorStateTracker {
      public:
        std::vector<PHLMONITOR> m_monitors;
        const std::vector<PHLMONITOR>& monitors() const { return m_monitors; }
    };
    class CWorkspaceStateTracker {
      public:
        std::vector<PHLWORKSPACEREF> m_workspaces;
        const std::vector<PHLWORKSPACEREF>& workspaces() const { return m_workspaces; }
    };
    inline UP<CMonitorStateTracker>& monitorState() {
        static auto state = makeUnique<CMonitorStateTracker>();
        return state;
    }
    inline UP<CWorkspaceStateTracker>& workspaceState() {
        static auto state = makeUnique<CWorkspaceStateTracker>();
        return state;
    }
}

class CCompositor {
  public:
    wl_event_loop* m_wlEventLoop = nullptr;
};

class CEventLoopManager {
  public:
    uint64_t doLater(std::function<void()> fn);
    void     removeDoLater(uint64_t id);
};

namespace IPointer {
    struct SButtonEvent {
        uint32_t                timeMs = 0;
        uint32_t                button = 0;
        wl_pointer_button_state state  = WL_POINTER_BUTTON_STATE_PRESSED;
    };
    struct SAxisEvent {
        uint32_t               timeMs = 0;
        wl_pointer_axis_source source = WL_POINTER_AXIS_SOURCE_WHEEL;
        wl_pointer_axis        axis   = WL_POINTER_AXIS_VERTICAL_SCROLL;
        double                 delta  = 0;
    };
    struct SPinchBeginEvent {
        uint32_t timeMs  = 0;
        uint32_t fingers = 0;
    };
    struct SPinchUpdateEvent {
        uint32_t timeMs  = 0;
        uint32_t fingers = 0;
        Vector2D delta;
        double   scale = 1.0;
    };
    struct SPinchEndEvent {
        uint32_t timeMs = 0;
    };
}

namespace IKeyboard {
    struct SKeyEvent {
        uint32_t              timeMs  = 0;
        uint32_t              keycode = 0;
        wl_keyboard_key_state state   = WL_KEYBOARD_KEY_STATE_PRESSED;
    };
}

class CInputManager {
  public:
    PHLWINDOWREF m_forcedFocus;
    Vector2D     getMouseCoordsInternal() { return {}; }
    uint32_t     getModsFromAllKBs() { return 0; }
    void         simulateMouseMovement() {}
    void         onPinchBegin(IPointer::SPinchBeginEvent) {}
    void         onPinchUpdate(IPointer::SPinchUpdateEvent) {}
    void         onPinchEnd(IPointer::SPinchEndEvent) {}
};

namespace Render {
    class IHyprRenderer {
      public:
        void damageMonitor(PHLMONITOR) {}
        void damageBox(const CBox&) {}
        bool m_reloadScreenShader = false;
    };
}

namespace Pointer::Cursor {
    enum eCursorShapeOverrideGroup : uint8_t { CURSOR_OVERRIDE_SPECIAL_ACTION = 3 };
    class CShapeOverrideController {
      public:
        void setOverride(const std::string&, eCursorShapeOverrideGroup) {}
        void unsetOverride(eCursorShapeOverrideGroup) {}
    };
    inline UP<CShapeOverrideController> overrideController = makeUnique<CShapeOverrideController>();
}

class CSeatManager {
  public:
    struct {
        WP<CWLSurfaceResource> pointerFocus;
    } m_state;
};

namespace Event {
    struct SCallbackInfo {
        bool cancelled = false;
    };
    struct SEvents {
        struct {
            CSignalT<PHLMONITOR>  pre;
            CSignalT<eRenderStage> stage;
        } render;
        struct {
            struct {
                CSignalT<Vector2D, SCallbackInfo&>             move;
                CSignalT<IPointer::SButtonEvent, SCallbackInfo&> button;
                CSignalT<IPointer::SAxisEvent, SCallbackInfo&>   axis;
            } mouse;
            struct {
                CSignalT<IKeyboard::SKeyEvent, SCallbackInfo&> key;
            } keyboard;
        } input;
        struct {
            struct {
                CSignalT<IPointer::SPinchBeginEvent, SCallbackInfo&>  begin;
                CSignalT<IPointer::SPinchUpdateEvent, SCallbackInfo&> update;
                CSignalT<IPointer::SPinchEndEvent, SCallbackInfo&>    end;
            } pinch;
        } gesture;
        struct {
            CSignalT<PHLWINDOW, Desktop::eFocusReason>     active;
            CSignalT<PHLWINDOW>                            openLate;
            CSignalT<PHLWINDOW, PHLWORKSPACE>              moveToWorkspace;
            CSignalT<PHLWINDOW>                            close;
            CSignalT<PHLWINDOW>                            fullscreen;
        } window;
        struct {
            CSignalT<>           layoutChanged;
            CSignalT<PHLMONITOR> preAdded, added, preRemoved, removed;
        } monitor;
        struct {
            CSignalT<PHLWORKSPACE> active;
        } workspace;
    };
    struct CEventBus {
        SEvents m_events;
    };
    inline CEventBus* bus() {
        static CEventBus state;
        return &state;
    }
}

namespace HyprlandAPI {
    inline void addNotification(HANDLE, const std::string&, CHyprColor, int) {}
    inline void addConfigValueV2(HANDLE, SP<Config::Values::CBoolValue>) {}
    inline void addConfigValueV2(HANDLE, SP<Config::Values::CStringValue>) {}
    inline void addLuaFunction(HANDLE, const char*, const char*, int (*)(lua_State*)) {}
    inline void addDispatcherV2(HANDLE, const char*, std::function<SDispatchResult(std::string)>) {}
    inline SP<SHyprCtlCommand> registerHyprCtlCommand(HANDLE, SHyprCtlCommand) { return nullptr; }
    inline bool unregisterHyprCtlCommand(HANDLE, SP<SHyprCtlCommand>) { return true; }
    inline bool addTiledAlgo(HANDLE, const char*, const std::type_info*, std::function<void*()>) { return true; }
    inline void removeAlgo(HANDLE, const char*) {}
}

inline UP<CCompositor>        g_pCompositor;
inline UP<CEventLoopManager>  g_pEventLoopManager;
inline UP<CInputManager>      g_pInputManager;
inline UP<Render::IHyprRenderer> g_pHyprRenderer;
inline UP<Layout::CLayoutManager> g_layoutManager;
inline UP<CSeatManager>       g_pSeatManager;

struct STimerCallback {
    wl_event_loop_timer_func_t func = nullptr;
    void*                      data = nullptr;
};
inline std::vector<std::pair<wl_event_source*, STimerCallback>> g_timerCallbacks;
inline wl_event_source*                                        g_armedTimer = nullptr;

inline void fireArmedTimer() {
    for (const auto& [source, callback] : g_timerCallbacks) {
        if (source == g_armedTimer && callback.func) {
            callback.func(callback.data);
            return;
        }
    }
}

inline uint64_t g_laterSeq = 0;
inline std::vector<std::pair<uint64_t, std::function<void()>>> g_laters;

inline uint64_t CEventLoopManager::doLater(std::function<void()> fn) {
    const uint64_t ID = ++g_laterSeq;
    g_laters.emplace_back(ID, std::move(fn));
    return ID;
}
inline void CEventLoopManager::removeDoLater(uint64_t id) {
    std::erase_if(g_laters, [&](const auto& item) { return item.first == id; });
}

inline void drainLaters() {
    while (!g_laters.empty()) {
        auto fn = std::move(g_laters.front().second);
        g_laters.erase(g_laters.begin());
        fn();
    }
}
