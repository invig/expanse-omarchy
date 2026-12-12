#pragma once

// Stand-in for the Hyprland 0.56.2 types Expanse calls while handling input.
// Hit-testing of layer surfaces follows CViewHitTester::layerSurfaceAt and
// CWLSurfaceResource::at / SSurfaceState::effectiveInputRegion as of
// Hyprland efb50993780079460b0cbed1363e2166a2de1d9f (v0.56.2): overlay and top
// are above windows, and a surface with an empty finite input region is not
// a hit. Event cancellation follows CInputManager, which emits the event and
// returns before delivering it when a listener sets SCallbackInfo::cancelled.

#include <hyprutils/math/Box.hpp>
#include <hyprutils/math/Vector2D.hpp>
#include <hyprutils/memory/SharedPtr.hpp>
#include <hyprutils/memory/UniquePtr.hpp>
#include <hyprutils/memory/WeakPtr.hpp>

#include <wayland-server-core.h>
#include <wayland-server-protocol.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <ranges>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using namespace Hyprutils::Memory;
using namespace Hyprutils::Math;

template <typename T>
using SP = CSharedPointer<T>;
template <typename T>
using WP = CWeakPointer<T>;
template <typename T>
using UP = CUniquePointer<T>;

struct wl_resource;

class CWorkspace;
class CMonitor;
class CWLSurfaceResource;
class CInputManager;
class CCompositor;
class CHyprRenderer;
class CSeatManager;
class CEventLoopManager;

namespace Math {
    enum eDirection : int8_t {
        DIRECTION_DEFAULT = -1,
        DIRECTION_UP,
        DIRECTION_RIGHT,
        DIRECTION_DOWN,
        DIRECTION_LEFT
    };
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

namespace Log {
    enum eLevel { DEBUG, INFO, ERR, CRIT };
    struct CLogger {
        template <typename... Args>
        void log(eLevel, std::format_string<Args...>, Args&&...) {}
        template <typename... Args>
        void log(eLevel, const char*, Args&&...) {}
    };
    inline SP<CLogger> logger = makeShared<CLogger>();
}

namespace Config {
    using INTEGER = int64_t;
    using BOOL    = int64_t;
    using FLOAT   = double;
    using STRING  = std::string;
    struct ErrorResult {};
    namespace Actions {
        inline bool changeWorkspace(SP<CWorkspace>) { return true; }
        inline bool moveFocus(Math::eDirection) { return true; }
    }
}

template <typename T>
class CConfigValue {
  public:
    explicit CConfigValue(const char*) {}
    T& operator*() { return m_value; }
    T* operator->() { return &m_value; }
    T  m_value{};
};

namespace Desktop::View {
    enum eViewType : uint8_t {
        VIEW_TYPE_WINDOW = 0,
        VIEW_TYPE_SUBSURFACE,
        VIEW_TYPE_POPUP,
        VIEW_TYPE_LAYER_SURFACE,
        VIEW_TYPE_LOCK_SCREEN,
    };

    class IGeometric {
      public:
        enum eGeometricValueType : uint8_t { GEOMETRIC_CURRENT = 0, GEOMETRIC_GOAL };
        virtual ~IGeometric() = default;
        virtual Vector2D position(eGeometricValueType) const = 0;
        virtual Vector2D size(eGeometricValueType) const     = 0;
        virtual CBox     geometricBox(eGeometricValueType) const = 0;
    };

    class IView {
      public:
        virtual ~IView() = default;
        virtual eViewType type() const = 0;
    };

    class CWLSurface;
    class CWindow;
    class CLayerSurface;
}

using PHLWORKSPACE    = SP<CWorkspace>;
using PHLWORKSPACEREF = WP<CWorkspace>;
using PHLWINDOW       = SP<Desktop::View::CWindow>;
using PHLWINDOWREF    = WP<Desktop::View::CWindow>;
using PHLLS           = SP<Desktop::View::CLayerSurface>;
using PHLLSREF        = WP<Desktop::View::CLayerSurface>;
using PHLMONITOR      = SP<CMonitor>;
using PHLMONITORREF   = WP<CMonitor>;

namespace Desktop {
    enum eFocusReason : uint8_t {
        FOCUS_REASON_CLICK = 1,
        FOCUS_REASON_KEYBIND,
        FOCUS_REASON_FFM,
    };
}

namespace Layout {
    enum eRectCorner : uint8_t { CORNER_NONE = 0, CORNER_TOP = 1, CORNER_BOTTOM = 2, CORNER_LEFT = 4, CORNER_RIGHT = 8 };
    enum eRecalculateReason : uint8_t { RECALCULATE_REASON_UNKNOWN = 0 };
    enum eTargetType : uint8_t { TARGET_TYPE_WINDOW = 0, TARGET_TYPE_GROUP };
    enum eGeometryFailure : uint8_t { GEOMETRY_NO_DESIRED = 0, GEOMETRY_INVALID_DESIRED = 1 };
    enum eTargetUpdateFlags : uint8_t { TARGET_UPDATE_NONE = 0 };

    class CSpace;
    class CAlgorithm;
    class ITiledAlgorithm;
    class IFloatingAlgorithm;

    struct SGeometryRequested {
        Vector2D                size;
        std::optional<Vector2D> pos;
    };
    struct STargetBox {
        CBox logicalBox;
        CBox visualBox;
    };

    class ITarget {
      public:
        virtual ~ITarget() = default;
        virtual eTargetType                                         type() = 0;
        virtual void                                                setPositionGlobal(const STargetBox& box, uint8_t = 0) { m_box = box; }
        void                                                        setPositionGlobal(const CBox& box, uint8_t = 0) { m_box.logicalBox = box; m_box.visualBox = box; }
        virtual CBox                                                position() const { return m_box.logicalBox; }
        virtual void                                                assignToSpace(const SP<CSpace>&, std::optional<Vector2D> = std::nullopt) {}
        virtual void                                                setSpaceGhost(const SP<CSpace>&) {}
        virtual SP<CSpace>                                          space() const { return m_space; }
        virtual PHLWORKSPACE                                        workspace() const;
        virtual PHLWINDOW                                           window() const = 0;
        virtual void                                                recalc() {}
        virtual bool                                                wasTiling() const { return m_wasTiling; }
        virtual void                                                setWasTiling(bool x) { m_wasTiling = x; }
        virtual void                                                rememberFloatingSize(const Vector2D& size) { m_floatingSize = size; }
        virtual Vector2D                                            lastFloatingSize() const { return m_floatingSize; }
        virtual void                                                setPseudo(bool x) { m_pseudo = x; }
        virtual bool                                                isPseudo() const { return m_pseudo; }
        virtual void                                                setPseudoSize(const Vector2D& size) { m_pseudoSize = size; }
        virtual Vector2D                                            pseudoSize() { return m_pseudoSize; }
        virtual void                                                swap(SP<ITarget>) {}
        virtual bool                                                floating()          = 0;
        virtual void                                                setFloating(bool)   = 0;
        virtual std::expected<SGeometryRequested, eGeometryFailure> desiredGeometry()   = 0;
        virtual std::optional<Vector2D>                             minSize()           = 0;
        virtual std::optional<Vector2D>                             maxSize()           = 0;
        virtual void                                                damageEntire()      = 0;
        virtual void                                                warpPositionSize()  = 0;
        virtual void                                                onUpdateSpace()     = 0;

      protected:
        STargetBox m_box;
        SP<CSpace> m_space;
        Vector2D   m_floatingSize;
        bool       m_pseudo     = false;
        Vector2D   m_pseudoSize = {1280, 720};
        bool       m_wasTiling  = false;
    };

    class CAlgorithm {
      public:
        const UP<ITiledAlgorithm>& tiledAlgo() const { return m_tiled; }
        void                       setTiled(UP<ITiledAlgorithm> algo) { m_tiled = std::move(algo); }
        SP<CSpace>                 space() const { return m_space; }
        void                       setSpace(SP<CSpace> space) { m_space = space; }
        WP<CAlgorithm>             self;

      private:
        UP<ITiledAlgorithm> m_tiled;
        SP<CSpace>          m_space;
    };

    class CSpace {
      public:
        SP<CAlgorithm> algorithm() const { return m_algorithm; }
        void           setAlgorithm(SP<CAlgorithm> algorithm) { m_algorithm = algorithm; }
        PHLWORKSPACE   workspace() const { return m_workspace.lock(); }
        void           setWorkspace(PHLWORKSPACE workspace) { m_workspace = workspace; }
        CBox           workArea() const { return m_workArea; }
        CBox           m_workArea;

      private:
        SP<CAlgorithm>    m_algorithm;
        PHLWORKSPACEREF   m_workspace;
    };

    class ITiledAlgorithm {
      public:
        virtual ~ITiledAlgorithm() = default;
        virtual void                      newTarget(SP<ITarget>) = 0;
        virtual void                      movedTarget(SP<ITarget>, std::optional<Vector2D> = std::nullopt) = 0;
        virtual void                      removeTarget(SP<ITarget>) = 0;
        virtual void                      resizeTarget(const Vector2D&, SP<ITarget>, eRectCorner = CORNER_NONE) = 0;
        virtual void                      recalculate(eRecalculateReason = RECALCULATE_REASON_UNKNOWN) = 0;
        virtual void                      swapTargets(SP<ITarget>, SP<ITarget>) = 0;
        virtual void                      moveTargetInDirection(SP<ITarget>, Math::eDirection, bool) = 0;
        virtual SP<ITarget>               getNextCandidate(SP<ITarget>) = 0;
        virtual std::optional<std::string> layoutName() const { return std::nullopt; }
        virtual Config::ErrorResult       layoutMsg(std::string_view) { return {}; }

      protected:
        WP<CAlgorithm> m_parent;
    };

    class IFloatingAlgorithm {
      public:
        virtual ~IFloatingAlgorithm() = default;
    };

    class CLayoutManager {
      public:
        void setTargetGeom(const CBox& box, SP<ITarget> target) {
            if (target)
                target->setPositionGlobal(box);
        }
        void bringTargetToTop(SP<ITarget>) {}
        void changeFloatingMode(SP<ITarget>) {}
        void moveMouse(const Vector2D&) {}
    };
}

inline PHLWORKSPACE Layout::ITarget::workspace() const {
    return m_space ? m_space->workspace() : nullptr;
}

namespace Fullscreen {
    enum eFullscreenMode : uint8_t { FSMODE_NONE = 0, FSMODE_FULLSCREEN = 1, FSMODE_MAXIMIZED = 2 };
    struct SFullscreenMode {
        eFullscreenMode internal = FSMODE_NONE;
        eFullscreenMode client   = FSMODE_NONE;
    };
    class IFullscreenHandler {};
    class CFullscreenController {
      public:
        bool            isFullscreen(const PHLWINDOW&) { return false; }
        bool            hasFullscreen(const PHLWORKSPACE&) { return false; }
        bool            hasFullscreen(const PHLMONITOR&) { return false; }
        bool            layoutManagedFS(const PHLWINDOW) { return false; }
        PHLWINDOW       getFullscreenWindow(const PHLWORKSPACE, const std::optional<bool> = true) { return nullptr; }
        PHLWINDOW       getFullscreenWindow(const PHLMONITOR, const std::optional<bool> = true) { return nullptr; }
        SFullscreenMode getFullscreenModes(const PHLWINDOW) { return {}; }
        SFullscreenMode getFullscreenModes(const PHLWORKSPACE) { return {}; }
        void            setFullscreenMode(const PHLWINDOW, std::optional<eFullscreenMode> = std::nullopt, std::optional<eFullscreenMode> = std::nullopt, bool = false) {}
    };
    inline CFullscreenController* controller() {
        static CFullscreenController instance;
        return &instance;
    }
}

class CWLSurfaceResource {
  public:
    struct SState {
        bool     inputIsInfinite = true;
        CBox     input; // local input region when inputIsInfinite is false
        Vector2D size;
        // Same rule as SSurfaceState::effectiveInputRegion: infinite input is the
        // surface box; a finite region is clipped to that box.
        CBox effectiveInputRegion() const {
            if (size.x <= 0 || size.y <= 0)
                return {};
            if (inputIsInfinite)
                return CBox{{}, size};
            CBox clipped = input;
            const CBox surface{{}, size};
            return clipped.intersection(surface);
        }
    } m_current;

    WP<CWLSurfaceResource>                m_self;
    WP<Desktop::View::CWLSurface>         m_hlSurface;

    // CWLSurfaceResource::at, one surface (no subsurface tree).
    std::pair<SP<CWLSurfaceResource>, Vector2D> at(const Vector2D& localCoords, bool allowsInput) const {
        if (!allowsInput) {
            const CBox box{{}, m_current.size};
            if (box.containsPoint(localCoords))
                return {m_self.lock(), localCoords};
            return {nullptr, {}};
        }
        const CBox region = m_current.effectiveInputRegion();
        if (region.containsPoint(localCoords))
            return {m_self.lock(), localCoords};
        return {nullptr, {}};
    }
};

namespace Desktop::View {
    class CWLSurface {
      public:
        SP<IView>              m_view;
        SP<CWLSurfaceResource> m_resource;
        SP<IView>              view() const { return m_view; }
        static SP<CWLSurface>  fromResource(SP<CWLSurfaceResource> resource) {
            return resource ? resource->m_hlSurface.lock() : nullptr;
        }
    };

    class CWindow : public IView, public IGeometric {
      public:
        eViewType type() const override { return VIEW_TYPE_WINDOW; }
        Vector2D  position(eGeometricValueType which) const override { return (which == GEOMETRIC_GOAL ? m_goal : m_current).pos(); }
        Vector2D  size(eGeometricValueType which) const override { return (which == GEOMETRIC_GOAL ? m_goal : m_current).size(); }
        CBox      geometricBox(eGeometricValueType which) const override { return which == GEOMETRIC_GOAL ? m_goal : m_current; }
        CBox      layoutBox() const { return m_goal; }
        void      setBox(const CBox& box) { m_goal = box; m_current = box; }
        static PHLWINDOW fromView(SP<IView> view) {
            if (!view || view->type() != VIEW_TYPE_WINDOW)
                return nullptr;
            return static_cast<CWindow*>(view.get())->m_self.lock();
        }
        PHLWINDOWREF m_self;

        bool        isHidden() const { return m_hidden; }
        void        sendClose() { ++m_closeRequests; }
        pid_t       getPID() { return m_pid; }
        PHLWINDOW   parent() { return nullptr; }
        bool        isModal() { return false; }
        bool        isX11OverrideRedirect() { return false; }
        struct CGroup {
            int size() const { return 1; }
        };
        CGroup* m_group = nullptr;
        void        warpCursor(bool = false) {}
        SP<Layout::ITarget> layoutTarget() { return m_target; }

        bool                m_isMapped  = false;
        bool                m_pinned    = false;
        bool                m_hidden    = false;
        bool                m_isFloating = true;
        bool                m_animatingIn = false;
        std::string         m_title;
        std::string         m_class;
        std::string         m_initialTitle;
        std::string         m_initialClass;
        PHLWORKSPACE        m_workspace;
        PHLMONITORREF       m_monitor;
        Vector2D            m_relativeCursorCoordsOnLastWarp = {-1, -1};
        pid_t               m_pid = 1;
        int                 m_closeRequests = 0;
        SP<Layout::ITarget> m_target;
        struct {
            struct {
                bool isTagged(const std::string&) const { return false; }
            } m_tagKeeper;
        }* m_ruleApplicator = nullptr;

      private:
        CBox m_goal;
        CBox m_current;
    };

    class CLayerShellResource {
      public:
        SP<CWLSurfaceResource> m_surface;
    };

    class CLayerSurface : public IView, public IGeometric {
      public:
        eViewType type() const override { return VIEW_TYPE_LAYER_SURFACE; }
        Vector2D  position(eGeometricValueType) const override { return m_geometry.pos(); }
        Vector2D  size(eGeometricValueType) const override { return m_geometry.size(); }
        CBox      geometricBox(eGeometricValueType) const override { return m_geometry; }
        bool      aliveAndVisible() const { return m_mapped; }
        static PHLLS fromView(SP<IView> view) {
            if (!view || view->type() != VIEW_TYPE_LAYER_SURFACE)
                return nullptr;
            return static_cast<CLayerSurface*>(view.get())->m_self.lock();
        }

        bool                       m_mapped = false;
        uint32_t                   m_layer  = 0;
        CBox                       m_geometry;
        SP<CLayerShellResource>    m_layerSurface;
        PHLLSREF                   m_self;
    };

    inline bool validMapped(const PHLWINDOW& w) { return w && w->m_isMapped; }
}

class CFloatingTarget : public Layout::ITarget {
  public:
    explicit CFloatingTarget(PHLWINDOW window) : m_window(window) {
        if (window)
            m_box.logicalBox = window->geometricBox(Desktop::View::IGeometric::GEOMETRIC_GOAL);
    }
    Layout::eTargetType type() override { return Layout::TARGET_TYPE_WINDOW; }
    PHLWINDOW           window() const override { return m_window.lock(); }
    bool                floating() override { return true; }
    void                setFloating(bool) override {}
    std::expected<Layout::SGeometryRequested, Layout::eGeometryFailure> desiredGeometry() override { return std::unexpected(Layout::GEOMETRY_NO_DESIRED); }
    std::optional<Vector2D> minSize() override { return std::nullopt; }
    std::optional<Vector2D> maxSize() override { return std::nullopt; }
    void                    damageEntire() override {}
    void                    onUpdateSpace() override {}
    void                    warpPositionSize() override {
        if (const auto WINDOW = m_window.lock())
            WINDOW->setBox(m_box.logicalBox);
    }

  private:
    PHLWINDOWREF m_window;
};

class CWorkspace {
  public:
    bool        inert() const { return m_inert; }
    bool        isVisible() const { return true; }
    std::string m_name;
    int64_t     m_id = 1;
    bool        m_isSpecialWorkspace = false;
    bool        m_inert = false;
    PHLMONITORREF m_monitor;
    SP<Layout::CSpace> m_space;
    struct CWarp {
        void warp() {}
    };
    CWarp  m_renderOffsetStore;
    CWarp  m_alphaStore;
    CWarp* m_renderOffset = &m_renderOffsetStore;
    CWarp* m_alpha        = &m_alphaStore;
};

class CMonitor {
  public:
    CBox logicalBoxMinusReserved() const { return {m_position, m_size}; }
    Vector2D m_position;
    Vector2D m_size;
    bool     m_enabled = true;
    float    m_scale   = 1;
    std::string m_name = "TEST-1";
    PHLWORKSPACE m_activeWorkspace;
    // Indexed by zwlr_layer_shell_v1.layer: background 0, bottom 1, top 2, overlay 3.
    std::array<std::vector<PHLLSREF>, 4> m_layerSurfaceLayers;
    // The compositor owns mapped layer surfaces; the per-layer lists are weak.
    std::vector<PHLLS> m_aliveLayers;
};

namespace Desktop {
    class CViewHitTester {
      public:
        // CViewHitTester::layerSurfaceAt: topmost mapped layer whose surface accepts the point.
        SP<CWLSurfaceResource> layerSurfaceAt(const Vector2D& pos, std::vector<PHLLSREF>* layerSurfaces, Vector2D* surfaceCoords, PHLLS* layerFound,
                                              bool aboveLockscreen = false) const {
            (void)aboveLockscreen;
            if (!layerSurfaces)
                return nullptr;
            for (const auto& ref : *layerSurfaces | std::views::reverse) {
                const auto ls = ref.lock();
                if (!ls || !ls->aliveAndVisible() || !ls->m_layerSurface || !ls->m_layerSurface->m_surface)
                    continue;
                auto [surf, local] = ls->m_layerSurface->m_surface->at(pos - ls->m_geometry.pos(), true);
                if (!surf)
                    continue;
                if (!surf->m_current.inputIsInfinite && surf->m_current.input.empty())
                    continue;
                if (layerFound)
                    *layerFound = ls;
                if (surfaceCoords)
                    *surfaceCoords = local;
                return surf;
            }
            return nullptr;
        }
        SP<CWLSurfaceResource> layerPopupSurfaceAt(const Vector2D&, PHLMONITOR, Vector2D*, PHLLS*) const { return nullptr; }
        SP<CWLSurfaceResource> layerPopupSurfaceAt(const Vector2D&, const std::vector<PHLLSREF>*, Vector2D*, PHLLS*) const { return nullptr; }
        PHLWINDOW              windowAt(const Vector2D&, uint16_t, PHLWINDOW = nullptr) const { return nullptr; }
    };

    class CViewState {
      public:
        CViewHitTester& hitTest() { return m_hit; }

      private:
        CViewHitTester m_hit;
    };

    inline UP<CViewState>& viewState() {
        static UP<CViewState> state = makeUnique<CViewState>();
        return state;
    }

    class CFocusState {
      public:
        void fullWindowFocus(PHLWINDOW window, eFocusReason, SP<CWLSurfaceResource> = nullptr, bool = false) {
            m_window = window;
            ++m_fullFocuses;
        }
        void rawWindowFocus(PHLWINDOW window, eFocusReason, SP<CWLSurfaceResource> = nullptr) { m_window = window; }
        void rawSurfaceFocus(SP<CWLSurfaceResource>, PHLWINDOW window = nullptr) { m_window = window; }
        void rawMonitorFocus(PHLMONITOR monitor) { m_monitor = monitor; }
        PHLWINDOW  window() { return m_window; }
        PHLMONITOR monitor() { return m_monitor.lock(); }
        void       setMonitor(PHLMONITOR monitor) {
            m_monitor = monitor;
            m_fullFocuses = 0;
            m_window.reset();
        }
        int        fullFocuses() const { return m_fullFocuses; }

      private:
        PHLWINDOW     m_window;
        PHLMONITORREF m_monitor;
        int           m_fullFocuses = 0;
    };

    class CWindowState {
      public:
        const std::vector<PHLWINDOW>& windows() const { return m_windows; }
        void                          setWindows(std::vector<PHLWINDOW> windows) { m_windows = std::move(windows); }
        void                          raise(PHLWINDOW window) {
            const auto it = std::find(m_windows.begin(), m_windows.end(), window);
            if (it == m_windows.end())
                return;
            auto kept = *it;
            m_windows.erase(it);
            m_windows.push_back(kept);
        }

      private:
        std::vector<PHLWINDOW> m_windows;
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
        const std::vector<PHLMONITOR>& monitors() const { return m_monitors; }
        void                           setMonitors(std::vector<PHLMONITOR> monitors) { m_monitors = std::move(monitors); }

      private:
        std::vector<PHLMONITOR> m_monitors;
    };
    class CWorkspaceState {
      public:
        const std::vector<PHLWORKSPACEREF>& workspaces() const { return m_workspaces; }
        void                                setWorkspaces(std::vector<PHLWORKSPACE> workspaces) {
            m_workspaces.clear();
            for (const auto& workspace : workspaces)
                m_workspaces.emplace_back(workspace);
        }

      private:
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

class CInputManager {
  public:
    Vector2D getMouseCoordsInternal() { return m_pointer; }
    uint32_t getModsFromAllKBs() { return m_mods; }
    void     simulateMouseMovement() {}
    Vector2D m_pointer;
    uint32_t m_mods = 0;
    PHLWINDOWREF m_forcedFocus;
};

class CCompositor {
  public:
    wl_event_loop* m_wlEventLoop = nullptr;
    bool           m_isShuttingDown = false;
};

class CHyprRenderer {
  public:
    void damageMonitor(PHLMONITOR) {}
    void damageBox(const CBox&) {}
    void damageWindow(PHLWINDOW) {}
    struct {
        PHLMONITORREF pMonitor;
    } m_renderData;
};

class CSeatManager {
  public:
    struct {
        WP<CWLSurfaceResource> pointerFocus;
    } m_state;
    void sendPointerButton(uint32_t, uint32_t, wl_pointer_button_state) {}
    void sendPointerFrame() {}
    void setPointerFocus(SP<CWLSurfaceResource> surface, const Vector2D&) { m_state.pointerFocus = surface; }
};

// Hyprland 0.56.2 CEventLoopManager::doLater posts one idle source on the
// compositor loop and runs the queued functions there (EventLoopManager.cpp).
class CEventLoopManager {
  public:
    uint64_t doLater(std::function<void()> fn);
    void removeDoLater(uint64_t seq) {
        std::erase_if(m_fns, [&](const auto& queued) { return queued.first == seq; });
        if (m_fns.empty() && m_idle) {
            wl_event_source_remove(m_idle);
            m_idle = nullptr;
        }
    }

  private:
    uint64_t                                                     m_seq = 0;
    std::vector<std::pair<uint64_t, std::function<void()>>>      m_fns;
    wl_event_source*                                             m_idle = nullptr;
};

inline UP<CInputManager>     g_pInputManager;
inline UP<CCompositor>       g_pCompositor;
inline UP<CHyprRenderer>     g_pHyprRenderer;
inline UP<CSeatManager>      g_pSeatManager;
inline UP<CEventLoopManager> g_pEventLoopManager;
inline UP<Layout::CLayoutManager> g_layoutManager;

inline uint64_t CEventLoopManager::doLater(std::function<void()> fn) {
    const uint64_t seq = ++m_seq;
    m_fns.emplace_back(seq, std::move(fn));
    if (!g_pCompositor || !g_pCompositor->m_wlEventLoop || m_idle)
        return seq;
    m_idle = wl_event_loop_add_idle(
        g_pCompositor->m_wlEventLoop,
        [](void* data) {
            auto* self = static_cast<CEventLoopManager*>(data);
            auto  fns  = std::move(self->m_fns);
            self->m_fns.clear();
            self->m_idle = nullptr;
            for (auto& queued : fns) {
                if (queued.second)
                    queued.second();
            }
        },
        this);
    return seq;
}

class IPointer {
  public:
    struct SAxisEvent {
        uint32_t               timeMs        = 0;
        wl_pointer_axis_source source        = WL_POINTER_AXIS_SOURCE_WHEEL;
        wl_pointer_axis        axis          = WL_POINTER_AXIS_VERTICAL_SCROLL;
        double                 delta         = 0;
        int32_t                deltaDiscrete = 0;
        bool                   mouse         = false;
    };
    struct SButtonEvent {
        uint32_t                timeMs = 0;
        uint32_t                button = 0;
        wl_pointer_button_state state  = WL_POINTER_BUTTON_STATE_PRESSED;
        bool                    mouse  = false;
    };
    struct SPinchBeginEvent {
        uint32_t timeMs  = 0;
        uint32_t fingers = 0;
    };
    struct SPinchUpdateEvent {
        uint32_t timeMs = 0;
        double   scale  = 1;
    };
    struct SPinchEndEvent {
        uint32_t timeMs    = 0;
        bool     cancelled = false;
    };
};

namespace Pointer::Cursor {
    enum eOverride { CURSOR_OVERRIDE_SPECIAL_ACTION = 0, CURSOR_OVERRIDE_WINDOW_EDGE };
    struct COverrideController {
        void setOverride(const std::string&, eOverride) {}
        void unsetOverride(eOverride) {}
    };
    inline UP<COverrideController> overrideController = makeUnique<COverrideController>();
}

using HANDLE = void*;

namespace HyprlandAPI {
    inline std::function<UP<Layout::ITiledAlgorithm>()> g_tiledFactory;
    inline bool addTiledAlgo(HANDLE, const std::string&, const std::type_info*, std::function<UP<Layout::ITiledAlgorithm>()>&& factory) {
        g_tiledFactory = std::move(factory);
        return true;
    }
    inline bool addFloatingAlgo(HANDLE, const std::string&, const std::type_info*, std::function<UP<Layout::IFloatingAlgorithm>()>&&) { return true; }
    inline bool removeAlgo(HANDLE, const std::string&) { return true; }
}

namespace Event {
    struct SCallbackInfo {
        bool cancelled = false;
    };
}

// zwlr_layer_shell_v1.layer, protocols/wlr-layer-shell-unstable-v1.xml.
constexpr uint32_t ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND = 0;
constexpr uint32_t ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM     = 1;
constexpr uint32_t ZWLR_LAYER_SHELL_V1_LAYER_TOP        = 2;
constexpr uint32_t ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY    = 3;
