#pragma once
// Stand-in for the Hyprland 0.56.2 types Expanse calls while fitting windows.
// The client-size and app-id steps are the ones read from that tree
// (protocols/XDGShell.cpp, desktop/view/Window.cpp, managers/XWaylandManager.cpp,
// layout/target/WindowTarget.cpp). Everything else only has to let those
// calls compile and keep the geometry Expanse writes.

#include <wayland-server-core.h>

#include <hyprutils/math/Box.hpp>
#include <hyprutils/memory/SharedPtr.hpp>
#include <hyprutils/memory/UniquePtr.hpp>
#include <hyprutils/memory/WeakPtr.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <expected>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <typeinfo>
#include <utility>
#include <vector>

using namespace Hyprutils::Math;
using namespace Hyprutils::Memory;

// hyprland 0.56.2 src/helpers/memory/Memory.hpp
template <typename T>
using SP = Hyprutils::Memory::CSharedPointer<T>;
template <typename T>
using WP = Hyprutils::Memory::CWeakPointer<T>;
template <typename T>
using UP = Hyprutils::Memory::CUniquePointer<T>;

constexpr double MIN_WINDOW_SIZE = 20.0;

namespace Config {
    using BOOL    = bool;
    using INTEGER = int64_t;
    using FLOAT   = float;
    using STRING  = std::string;
    struct VEC2 {
        float x = 0, y = 0;
    };
    struct ErrorResult {};
    class IComplexConfigValue;
}

template <typename T>
class CConfigValue {
  public:
    explicit CConfigValue(const std::string&) {}
    T operator*() const {
        return T{};
    }
    T* ptr() const {
        return nullptr;
    }
};

template <>
inline Config::STRING CConfigValue<Config::STRING>::operator*() const {
    return "bottom";
}

namespace Fullscreen {
    class IFullscreenHandler {};
    enum eFullscreenMode : int8_t { FSMODE_NONE = 0, FSMODE_MAXIMIZED, FSMODE_FULLSCREEN };
    struct SFullscreenMode {
        eFullscreenMode internal = FSMODE_NONE;
        eFullscreenMode client   = FSMODE_NONE;
    };
}

namespace Math {
    enum eDirection : uint8_t { DIRECTION_LEFT = 0, DIRECTION_RIGHT, DIRECTION_UP, DIRECTION_DOWN };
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
        uint32_t                           timeMs            = 0;
        wl_pointer_axis_source             source            = WL_POINTER_AXIS_SOURCE_WHEEL;
        wl_pointer_axis                    axis              = WL_POINTER_AXIS_VERTICAL_SCROLL;
        wl_pointer_axis_relative_direction relativeDirection = WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL;
        double                             delta             = 0;
        int32_t                            deltaDiscrete     = 0;
        bool                               mouse             = false;
    };
    struct SButtonEvent {
        uint32_t                timeMs = 0;
        uint32_t                button = 0;
        wl_pointer_button_state state  = WL_POINTER_BUTTON_STATE_RELEASED;
        bool                    mouse  = false;
    };
};

namespace Desktop {
    enum eFocusReason : uint8_t {
        FOCUS_REASON_UNKNOWN = 0,
        FOCUS_REASON_FFM,
        FOCUS_REASON_KEYBIND,
        FOCUS_REASON_CLICK,
        FOCUS_REASON_DESKTOP_STATE_CHANGE,
        FOCUS_REASON_NEW_WINDOW,
    };
}

class CWorkspace;
class CWLSurfaceResource;
namespace Monitor {
    class CMonitor;
}
namespace Desktop::View {
    class IView;
    class CWindow;
    class CLayerSurface;
    class CWLSurface;
}

using PHLWORKSPACE    = SP<CWorkspace>;
using PHLWORKSPACEREF = WP<CWorkspace>;
using PHLWINDOW       = SP<Desktop::View::CWindow>;
using PHLWINDOWREF    = WP<Desktop::View::CWindow>;
using PHLMONITOR      = SP<Monitor::CMonitor>;
using PHLMONITORREF   = WP<Monitor::CMonitor>;
using PHLVIEW         = SP<Desktop::View::IView>;

namespace Layout {
    class ITarget;
    class CSpace;
    class CAlgorithm;
    class ITiledAlgorithm;
    enum eTargetType : uint8_t { TARGET_TYPE_WINDOW = 0, TARGET_TYPE_GROUP };
    enum eGeometryFailure : uint8_t { GEOMETRY_NO_DESIRED = 0, GEOMETRY_INVALID_DESIRED };
    enum eRectCorner : uint8_t { CORNER_NONE = 0 };
    enum eRecalculateReason : uint8_t { RECALCULATE_REASON_UNKNOWN = 0 };
    struct SGeometryRequested {
        Vector2D                size;
        std::optional<Vector2D> pos;
    };
}

// xdg_toplevel / xdg_surface state, double-buffered the way Hyprland 0.56.2 does.
struct CXDGToplevelResource {
    struct {
        std::string title;
        std::string appid;
    } m_state;
    struct SLimits {
        Vector2D minSize = {1, 1};
        Vector2D maxSize = {1337420, 694200};
    } m_pending, m_current;
};

struct CXDGSurfaceResource {
    struct {
        CBox geometry;
    } m_pending, m_current;
    SP<CXDGToplevelResource> m_toplevel;
    // wl_surface.m_current.size, used when the window geometry is empty.
    Vector2D surfaceSize;
    void     commit() {
        m_current = m_pending;
        if (m_toplevel)
            m_toplevel->m_current = m_toplevel->m_pending;
    }
};

namespace Desktop::View {
    enum eViewType : uint8_t { VIEW_TYPE_WINDOW = 0, VIEW_TYPE_LAYER_SURFACE };
    enum eGeometricValueType : uint8_t { GEOMETRIC_CURRENT = 0, GEOMETRIC_GOAL };
    class IGeometric {
      public:
        using eGeometricValueType = Desktop::View::eGeometricValueType;
        static constexpr auto GEOMETRIC_CURRENT = Desktop::View::GEOMETRIC_CURRENT;
        static constexpr auto GEOMETRIC_GOAL    = Desktop::View::GEOMETRIC_GOAL;
        virtual ~IGeometric() = default;
    };

    class IView {
      public:
        virtual ~IView()                 = default;
        virtual eViewType type() const   = 0;
    };

    class CWLSurface : public IView {
      public:
        WP<IView> m_view;
        eViewType type() const override {
            return m_view ? m_view->type() : VIEW_TYPE_WINDOW;
        }
        SP<IView> view() const {
            return m_view.lock();
        }
        static SP<CWLSurface> fromResource(const SP<CWLSurfaceResource>& resource);
    };

    class CLayerSurface : public IView {
      public:
        int       m_layer = 0;
        eViewType type() const override {
            return VIEW_TYPE_LAYER_SURFACE;
        }
        static SP<CLayerSurface> fromView(const SP<IView>&) {
            return nullptr;
        }
    };
}

struct CWLSurfaceResource {
    SP<Desktop::View::CWLSurface> surface;
};

inline SP<Desktop::View::CWLSurface> Desktop::View::CWLSurface::fromResource(const SP<CWLSurfaceResource>& resource) {
    return resource ? resource->surface : nullptr;
}

struct CTagKeeper {
    bool isTagged(const std::string&) const {
        return false;
    }
};
struct CWindowRuleApplicator {
    CTagKeeper m_tagKeeper;
};

struct CGroup {
    std::size_t size() const {
        return 1;
    }
};

namespace Desktop::View {
    class CWindow : public IView, public IGeometric {
      public:
        std::string m_initialClass;
        std::string m_class;
        std::string m_title;
        std::string m_initialTitle;
        bool        m_isMapped   = false;
        bool        m_isFloating = false;
        bool        m_pinned     = false;
        bool        m_isX11    = false;
        bool        m_hidden   = false;
        PHLWORKSPACE m_workspace;
        PHLMONITORREF m_monitor;
        SP<CXDGSurfaceResource> m_xdgSurface;
        SP<Layout::ITarget>     m_target;
        SP<CGroup>              m_group;
        CWindowRuleApplicator   m_rules;
        CWindowRuleApplicator*  m_ruleApplicator = &m_rules;
        Vector2D                m_relativeCursorCoordsOnLastWarp;
        int64_t                 m_pid = 1;
        CBox                    m_goal;
        CBox                    m_current;
        SP<CWLSurfaceResource>  m_surfaceResource;

        eViewType type() const override {
            return VIEW_TYPE_WINDOW;
        }
        Vector2D position(eGeometricValueType which) const {
            return (which == GEOMETRIC_GOAL ? m_goal : m_current).pos();
        }
        Vector2D size(eGeometricValueType which) const {
            return (which == GEOMETRIC_GOAL ? m_goal : m_current).size();
        }
        CBox geometricBox(eGeometricValueType which) const {
            return which == GEOMETRIC_GOAL ? m_goal : m_current;
        }
        CBox layoutBox() const {
            return m_goal;
        }
        void sendClose() {}
        SP<Layout::ITarget> layoutTarget() const {
            return m_target;
        }
        bool isHidden() const {
            return m_hidden;
        }
        bool isModal() const {
            return false;
        }
        bool isX11OverrideRedirect() const {
            return false;
        }
        PHLWINDOW parent() const {
            return nullptr;
        }
        int64_t getPID() const {
            return m_pid;
        }
        void setBox(const CBox& box) {
            m_goal = box;
        }
        void warp() {
            m_current = m_goal;
        }
        void warpCursor(bool = false) {}
        // Window.cpp fetchClass: xdg toplevel app id, read again at map into m_initialClass.
        std::string fetchClass() const {
            if (m_xdgSurface && m_xdgSurface->m_toplevel)
                return m_xdgSurface->m_toplevel->m_state.appid;
            return "";
        }
        void mapWindow() {
            m_isMapped     = true;
            m_title        = m_xdgSurface && m_xdgSurface->m_toplevel ? m_xdgSurface->m_toplevel->m_state.title : m_title;
            m_initialTitle = m_title;
            m_initialClass = fetchClass();
            m_class        = m_initialClass;
        }
        static SP<CWindow> fromView(const SP<IView>& view) {
            return dynamicPointerCast<CWindow>(view);
        }
    };
}

namespace Monitor {
    class CMonitor {
      public:
        Vector2D     m_position;
        Vector2D     m_size;
        std::string  m_name = "eDP-1";
        bool         m_enabled = true;
        PHLWORKSPACE m_activeWorkspace;
        PHLWORKSPACE m_activeSpecialWorkspace;
        CBox         logicalBox() const {
            return {m_position, m_size};
        }
        CBox logicalBoxMinusReserved() const {
            return logicalBox();
        }
    };
}

struct SWarp {
    void warp() {}
};
struct SWarpPtr {
    SWarp* operator->() {
        return &value;
    }
    SWarp value;
};

class CWorkspace {
  public:
    std::string   m_name = "1";
    int           m_id   = 1;
    bool          m_isSpecialWorkspace = false;
    SWarpPtr      m_renderOffset;
    SWarpPtr      m_alpha;
    PHLMONITORREF m_monitor;
    SP<Layout::CSpace> m_space;
    bool          inert() const {
        return false;
    }
    bool isVisible() const {
        return true;
    }
};

namespace Layout {
    class ITarget {
      public:
        virtual ~ITarget() = default;
        virtual bool floating() const = 0;
        virtual void setFloating(bool) = 0;
        virtual CBox position() const = 0;
        virtual void setPositionGlobal(const CBox& box) = 0;
        virtual SP<CSpace> space() const = 0;
        virtual PHLWINDOW window() const = 0;
        virtual std::expected<SGeometryRequested, eGeometryFailure> desiredGeometry() const = 0;
        virtual void warpPositionSize() = 0;
    };

    class IModeAlgorithm {
      public:
        virtual ~IModeAlgorithm() = default;
        virtual void newTarget(SP<ITarget> target) = 0;
        virtual void movedTarget(SP<ITarget> target, std::optional<Vector2D> focalPoint = std::nullopt) = 0;
        virtual void removeTarget(SP<ITarget> target) = 0;
        virtual void resizeTarget(const Vector2D& delta, SP<ITarget> target, eRectCorner corner = CORNER_NONE) = 0;
        virtual void recalculate(eRecalculateReason reason = RECALCULATE_REASON_UNKNOWN) = 0;
        virtual void swapTargets(SP<ITarget> a, SP<ITarget> b) = 0;
        virtual void moveTargetInDirection(SP<ITarget> t, Math::eDirection dir, bool silent) = 0;
        virtual Config::ErrorResult layoutMsg(const std::string_view&) {
            return {};
        }
        virtual std::optional<Vector2D> predictSizeForNewTarget() {
            return std::nullopt;
        }
        virtual WP<Fullscreen::IFullscreenHandler> getFSHandler() {
            return {};
        }
        virtual std::optional<Vector2D> focalPointForDir(SP<ITarget>, Math::eDirection) {
            return std::nullopt;
        }
      protected:
        IModeAlgorithm() = default;
        WP<CAlgorithm> m_parent;
        const UP<Fullscreen::IFullscreenHandler> m_defaultFullscreenHandler;
        friend class CAlgorithm;
    };

    class ITiledAlgorithm : public IModeAlgorithm {
      public:
        ~ITiledAlgorithm() override = default;
        virtual SP<ITarget> getNextCandidate(SP<ITarget>) = 0;
        virtual std::optional<std::string> layoutName() const {
            return std::nullopt;
        }
      protected:
        ITiledAlgorithm() = default;
        friend class CAlgorithm;
    };

    class CAlgorithm {
      public:
        explicit CAlgorithm(UP<ITiledAlgorithm> tiled) : m_tiled(std::move(tiled)) {}
        const UP<ITiledAlgorithm>& tiledAlgo() const {
            return m_tiled;
        }
        SP<CSpace> space() const {
            return m_space;
        }
        // CAlgorithm is a friend of the mode, so it can point the mode at itself.
        void attach(const SP<CAlgorithm>& self, const SP<CSpace>& space) {
            m_space = space;
            if (m_tiled)
                m_tiled->m_parent = self;
        }
      private:
        UP<ITiledAlgorithm> m_tiled;
        SP<CSpace>          m_space;
    };

    class CSpace {
      public:
        PHLWORKSPACE m_workspace;
        SP<CAlgorithm> m_algorithm;
        CBox m_workArea;
        SP<CAlgorithm> algorithm() const {
            return m_algorithm;
        }
        PHLWORKSPACE workspace() const {
            return m_workspace;
        }
        const CBox& workArea(bool = false) const {
            return m_workArea;
        }
        void setTargetGeom(const CBox& box, const SP<ITarget>& target) {
            if (target && target->floating())
                target->setPositionGlobal(box);
        }
    };
}

// Client size -> desired geometry. Hyprland 0.56.2:
// XWaylandManager::getGeometryForWindow clamps only to the client's min/max,
// WindowTarget::desiredGeometry does the same, and a Wayland toplevel with no
// parent does not get a position. Empty geometry falls back to the buffer size.
inline std::expected<Layout::SGeometryRequested, Layout::eGeometryFailure> clientDesiredGeometry(const PHLWINDOW& window) {
    if (!window || !window->m_xdgSurface || !window->m_xdgSurface->m_toplevel)
        return std::unexpected(Layout::GEOMETRY_NO_DESIRED);
    const auto& TOP  = *window->m_xdgSurface->m_toplevel;
    const CBox  GEOM = window->m_xdgSurface->m_current.geometry;

    Vector2D layoutMin;
    if (TOP.m_current.minSize.x > 1)
        layoutMin.x = TOP.m_current.minSize.x;
    if (TOP.m_current.minSize.y > 1)
        layoutMin.y = TOP.m_current.minSize.y;
    const Vector2D MINSIZE = layoutMin.clamp(Vector2D{1, 1});

    Vector2D layoutMax;
    if (TOP.m_current.maxSize.x > 1)
        layoutMax.x = TOP.m_current.maxSize.x;
    if (TOP.m_current.maxSize.y > 1)
        layoutMax.y = TOP.m_current.maxSize.y;
    constexpr double NO_MAX = std::numeric_limits<double>::max();
    if (layoutMax.x < 5)
        layoutMax.x = NO_MAX;
    if (layoutMax.y < 5)
        layoutMax.y = NO_MAX;

    const Vector2D MAXSIZE = layoutMax.clamp(MINSIZE + Vector2D{1, 1});
    CBox           box     = GEOM;
    box.w                  = std::clamp(box.w, MINSIZE.x, MAXSIZE.x);
    box.h                  = std::clamp(box.h, MINSIZE.y, MAXSIZE.y);

    const auto clampDesired = [&](Vector2D size) {
        size = size.clamp(MINSIZE);
        size = size.clamp(Vector2D{MIN_WINDOW_SIZE, MIN_WINDOW_SIZE}, layoutMax);
        return size;
    };

    Layout::SGeometryRequested requested;
    requested.size = clampDesired(box.size());
    if (box.w <= 2 || box.h <= 2) {
        const Vector2D SURFACE = window->m_xdgSurface->surfaceSize;
        if (SURFACE.x > 5 && SURFACE.y > 5) {
            requested.pos.reset();
            requested.size = clampDesired(SURFACE);
            return requested;
        }
        return std::unexpected(Layout::GEOMETRY_NO_DESIRED);
    }
    return requested;
}

class CTestTarget : public Layout::ITarget {
  public:
    WP<Desktop::View::CWindow> m_window;
    SP<Layout::CSpace>         m_space;
    bool                       m_floating = false;
    CBox                       m_box;

    bool floating() const override {
        return m_floating;
    }
    void setFloating(bool value) override {
        m_floating = value;
        if (const auto WINDOW = m_window.lock())
            WINDOW->m_isFloating = value;
    }
    CBox position() const override {
        return m_box;
    }
    // Floating and tiled setPositionGlobal both end in the window's goal box
    // (WindowTarget::updatePos). The floating path does not cap to the screen.
    void setPositionGlobal(const CBox& box) override {
        m_box = box;
        if (const auto WINDOW = m_window.lock())
            WINDOW->setBox(box);
    }
    SP<Layout::CSpace> space() const override {
        return m_space;
    }
    PHLWINDOW window() const override {
        return m_window.lock();
    }
    std::expected<Layout::SGeometryRequested, Layout::eGeometryFailure> desiredGeometry() const override {
        return clientDesiredGeometry(m_window.lock());
    }
    void warpPositionSize() override {
        if (const auto WINDOW = m_window.lock())
            WINDOW->warp();
    }
};

namespace Desktop {
    class CWindowState {
      public:
        std::vector<PHLWINDOW>& windows() {
            return m_windows;
        }
        const std::vector<PHLWINDOW>& windows() const {
            return m_windows;
        }
        void raise(const PHLWINDOW& window) {
            if (!window)
                return;
            std::erase(m_windows, window);
            m_windows.push_back(window);
        }
      private:
        std::vector<PHLWINDOW> m_windows;
    };
    class CFocusState {
      public:
        PHLWINDOW  m_window;
        PHLMONITOR m_monitor;
        PHLWINDOW  window() const {
            return m_window;
        }
        PHLMONITOR monitor() const {
            return m_monitor;
        }
        void fullWindowFocus(const PHLWINDOW& window, eFocusReason) {
            m_window = window;
        }
    };
    inline CWindowState* windowState() {
        static CWindowState state;
        return &state;
    }
    inline CFocusState* focusState() {
        static CFocusState state;
        return &state;
    }
}

namespace State {
    class CMonitorState {
      public:
        std::vector<PHLMONITOR> m_monitors;
        const std::vector<PHLMONITOR>& monitors() const {
            return m_monitors;
        }
    };
    class CWorkspaceState {
      public:
        std::vector<PHLWORKSPACEREF> m_workspaces;
        const std::vector<PHLWORKSPACEREF>& workspaces() const {
            return m_workspaces;
        }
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
    class CFullscreenController {
      public:
        bool m_windowPosSettingQueued = false;
        bool isFullscreen(const PHLWINDOW&, const std::optional<eFullscreenMode> = std::nullopt, const std::optional<bool> = std::nullopt) {
            return false;
        }
        SFullscreenMode getFullscreenModes(const PHLWINDOW&) {
            return {};
        }
        SFullscreenMode getFullscreenModes(const PHLWORKSPACE&, const std::optional<bool> = std::nullopt) {
            return {};
        }
        bool layoutManagedFS(const PHLWINDOW&) {
            return false;
        }
        PHLWINDOW getFullscreenWindow(const PHLWORKSPACE&, const std::optional<bool> = std::nullopt) {
            return nullptr;
        }
        void setFullscreenMode(const PHLWINDOW&, std::optional<eFullscreenMode> = std::nullopt, std::optional<eFullscreenMode> = std::nullopt, bool = false) {}
    };
    inline CFullscreenController* controller() {
        static CFullscreenController controller;
        return &controller;
    }
}

class CHyprRenderer {
  public:
    void damageMonitor(const PHLMONITOR&) {}
    void damageBox(const CBox&) {}
    void damageWindow(const PHLWINDOW&) {}
};
inline CHyprRenderer* g_pHyprRenderer = new CHyprRenderer;

class CInputManager {
  public:
    PHLWINDOWREF m_forcedFocus;
    Vector2D     m_mouse;
    Vector2D     getMouseCoordsInternal() const {
        return m_mouse;
    }
    uint32_t getModsFromAllKBs() const {
        return 0;
    }
    void simulateMouseMovement() {}
};
inline CInputManager* g_pInputManager = new CInputManager;

struct CSeatState {
    WP<CWLSurfaceResource> pointerFocus;
};
class CSeatManager {
  public:
    CSeatState m_state;
};
inline CSeatManager* g_pSeatManager = new CSeatManager;

class CEventLoopManager {
  public:
    std::vector<std::pair<uint64_t, std::function<void()>>> m_later;
    uint64_t                                                m_next = 1;
    uint64_t                                                doLater(const std::function<void()>& fn) {
        const uint64_t SEQ = m_next++;
        m_later.emplace_back(SEQ, fn);
        return SEQ;
    }
    void removeDoLater(uint64_t seq) {
        std::erase_if(m_later, [&](const auto& item) { return item.first == seq; });
    }
};
inline CEventLoopManager* g_pEventLoopManager = new CEventLoopManager;

inline void drainLaters() {
    while (!g_pEventLoopManager->m_later.empty()) {
        auto fn = std::move(g_pEventLoopManager->m_later.front().second);
        g_pEventLoopManager->m_later.erase(g_pEventLoopManager->m_later.begin());
        fn();
    }
}

class CCompositor {
  public:
    wl_event_loop* m_wlEventLoop = nullptr;
};
inline CCompositor* g_pCompositor = nullptr;

class CLayoutManager {
  public:
    void changeFloatingMode(const SP<Layout::ITarget>& target) {
        if (!target)
            return;
        target->setFloating(!target->floating());
    }
    void setTargetGeom(const CBox& box, const SP<Layout::ITarget>& target) {
        if (!target || !target->floating())
            return;
        if (target->space())
            target->space()->setTargetGeom(box, target);
        else
            target->setPositionGlobal(box);
    }
    void bringTargetToTop(const SP<Layout::ITarget>&) {}
};
inline CLayoutManager* g_layoutManager = new CLayoutManager;

namespace Pointer::Cursor {
    constexpr int CURSOR_OVERRIDE_SPECIAL_ACTION = 1;
    class COverrideController {
      public:
        void unsetOverride(int) {}
        void setOverride(const std::string&, int) {}
    };
    inline COverrideController* overrideController = new COverrideController;
}

namespace Log {
    enum { DEBUG = 0, INFO = 1, WARN = 2, ERR = 3 };
    struct CLogger {
        template <typename... Args>
        void log(Args&&...) {}
    };
    inline CLogger* logger = new CLogger;
}

namespace Config::Actions {
    inline void moveFocus(Math::eDirection) {}
    inline void changeWorkspace(const PHLWORKSPACE&) {}
}

namespace HyprlandAPI {
    inline std::function<UP<Layout::ITiledAlgorithm>()> g_tiledFactory;
    inline bool addTiledAlgo(void*, const std::string&, const std::type_info*, std::function<UP<Layout::ITiledAlgorithm>()>&& factory) {
        g_tiledFactory = std::move(factory);
        return true;
    }
    inline bool removeAlgo(void*, const std::string&) {
        g_tiledFactory = nullptr;
        return true;
    }
}

#define HANDLE void*
