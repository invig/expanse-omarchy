#pragma once
// Stand-in for the Hyprland 0.56.2 types Expanse calls. The focus and key
// decisions themselves are not here: tests/focus_theft_test.cpp runs those
// steps from the sources cited in that file. This header only keeps the
// plugin's own code able to run.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

template <typename To, typename From>
constexpr To sc(From&& value) {
    return static_cast<To>(std::forward<From>(value));
}

struct wl_event_loop;
struct wl_event_source;
wl_event_source* wl_event_loop_add_timer(wl_event_loop*, int (*)(void*), void*);
int              wl_event_source_timer_update(wl_event_source*, int);
void             wl_event_source_remove(wl_event_source*);

namespace Hyprutils::Math {

    struct Vector2D {
        double x = 0;
        double y = 0;

        constexpr Vector2D() = default;
        constexpr Vector2D(double x_, double y_) : x(x_), y(y_) {}

        Vector2D operator+() const { return *this; }
        Vector2D operator-() const { return {-x, -y}; }
        Vector2D operator+(Vector2D o) const { return {x + o.x, y + o.y}; }
        Vector2D operator-(Vector2D o) const { return {x - o.x, y - o.y}; }
        Vector2D operator*(double s) const { return {x * s, y * s}; }
        Vector2D operator/(double s) const { return {x / s, y / s}; }
        Vector2D round() const { return {std::round(x), std::round(y)}; }
        double   size() const { return std::hypot(x, y); }
        double   distance(Vector2D o) const { return (*this - o).size(); }
        bool     operator==(Vector2D o) const { return x == o.x && y == o.y; }
        bool     operator!=(Vector2D o) const { return !(*this == o); }
    };

    struct CBox {
        double x = 0, y = 0, w = 0, h = 0;

        CBox() = default;
        CBox(double x_, double y_, double w_, double h_) : x(x_), y(y_), w(w_), h(h_) {}
        CBox(Vector2D pos, Vector2D size) : x(pos.x), y(pos.y), w(size.x), h(size.y) {}

        Vector2D pos() const { return {x, y}; }
        Vector2D size() const { return {w, h}; }
        Vector2D middle() const { return {x + w / 2.0, y + h / 2.0}; }
        CBox     copy() const { return *this; }
        CBox&    expand(double n) {
            x -= n;
            y -= n;
            w += 2 * n;
            h += 2 * n;
            return *this;
        }
        CBox& translate(Vector2D d) {
            x += d.x;
            y += d.y;
            return *this;
        }
        bool containsPoint(Vector2D p) const { return p.x >= x && p.y >= y && p.x < x + w && p.y < y + h; }
        bool empty() const { return w <= 0 || h <= 0; }
        CBox intersection(const CBox& o) const {
            const double x0 = std::max(x, o.x), y0 = std::max(y, o.y);
            const double x1 = std::min(x + w, o.x + o.w), y1 = std::min(y + h, o.y + o.h);
            if (x1 <= x0 || y1 <= y0)
                return {x0, y0, 0, 0};
            return {x0, y0, x1 - x0, y1 - y0};
        }
    };

}

namespace Desktop::View {
    class CWindow;
    class CGroup;
    class CWLSurfaceResource;
    class CWLSurface;
    class IView;
    class IGeometric {
      public:
        enum eGeometricValueType : uint8_t { GEOMETRIC_CURRENT = 0, GEOMETRIC_GOAL };
    };
}
namespace Monitor {
    class CMonitor;
}
class CWorkspace;

template <typename T>
class SP;

template <typename T>
class WP {
  public:
    WP() = default;
    WP(const SP<T>& other);
    template <typename U>
    WP(const SP<U>& other);
    WP& operator=(const SP<T>& other);
    void reset() { m_ptr.reset(); }
    bool expired() const { return m_ptr.expired(); }
    explicit operator bool() const { return !m_ptr.expired() && m_ptr.lock(); }
    SP<T> lock() const;
    T*    operator->() const { return m_ptr.lock().get(); }
    std::weak_ptr<T> m_ptr;
};

template <typename T>
class SP {
  public:
    SP() = default;
    SP(std::nullptr_t) {}
    explicit SP(std::shared_ptr<T> ptr) : m_ptr(std::move(ptr)) {}
    template <typename U>
    SP(const SP<U>& other) : m_ptr(std::static_pointer_cast<T>(other.m_ptr)) {}

    T*       get() const { return m_ptr.get(); }
    T*       operator->() const { return m_ptr.get(); }
    T&       operator*() const { return *m_ptr; }
    explicit operator bool() const { return static_cast<bool>(m_ptr); }
    void     reset() { m_ptr.reset(); }

    std::shared_ptr<T> m_ptr;
    template <typename U>
    friend class SP;
    template <typename U>
    friend class WP;
};

template <typename T>
WP<T>::WP(const SP<T>& other) : m_ptr(other.m_ptr) {}
template <typename T>
template <typename U>
WP<T>::WP(const SP<U>& other) : m_ptr(std::static_pointer_cast<T>(other.m_ptr)) {}
template <typename T>
WP<T>& WP<T>::operator=(const SP<T>& other) {
    m_ptr = other.m_ptr;
    return *this;
}
template <typename T>
SP<T> WP<T>::lock() const {
    return SP<T>(m_ptr.lock());
}

template <typename T, typename U>
bool operator==(const SP<T>& a, const SP<U>& b) {
    return a.m_ptr == b.m_ptr;
}
template <typename T, typename U>
bool operator!=(const SP<T>& a, const SP<U>& b) {
    return !(a == b);
}
template <typename T>
bool operator==(const SP<T>& a, std::nullptr_t) {
    return !a.m_ptr;
}
template <typename T>
bool operator!=(const SP<T>& a, std::nullptr_t) {
    return static_cast<bool>(a.m_ptr);
}
template <typename T, typename U>
bool operator==(const WP<T>& a, const SP<U>& b) {
    return a.m_ptr.lock() == b.m_ptr;
}
template <typename T, typename U>
bool operator==(const SP<T>& a, const WP<U>& b) {
    return b == a;
}
template <typename T, typename U>
bool operator!=(const WP<T>& a, const SP<U>& b) {
    return !(a == b);
}
template <typename T, typename U>
bool operator!=(const SP<T>& a, const WP<U>& b) {
    return !(a == b);
}
template <typename T, typename U>
bool operator==(const WP<T>& a, const WP<U>& b) {
    return a.m_ptr.lock() == b.m_ptr.lock();
}
template <typename T, typename U>
bool operator!=(const WP<T>& a, const WP<U>& b) {
    return !(a == b);
}

template <typename T, typename... Args>
SP<T> makeShared(Args&&... args) {
    return SP<T>(std::make_shared<T>(std::forward<Args>(args)...));
}

using PHLWINDOW      = SP<Desktop::View::CWindow>;
using PHLWINDOWREF   = WP<Desktop::View::CWindow>;
using PHLWORKSPACE   = SP<CWorkspace>;
using PHLWORKSPACEREF = WP<CWorkspace>;
using PHLMONITOR     = SP<Monitor::CMonitor>;
using PHLMONITORREF  = WP<Monitor::CMonitor>;

namespace Desktop {
    enum eFocusReason : uint8_t;
    class CFocusState {
      public:
        PHLWINDOW  window();
        PHLMONITOR monitor();
        void       fullWindowFocus(PHLWINDOW window, eFocusReason reason);
        PHLWINDOW  m_window;
        PHLMONITOR m_monitor;
    };
    inline CFocusState* focusState() {
        static CFocusState state;
        return &state;
    }

    class CWindowState {
      public:
        std::vector<PHLWINDOW> m_windows;
        const std::vector<PHLWINDOW>& windows() const { return m_windows; }
        void                          raise(PHLWINDOW window) {
            std::erase(m_windows, window);
            if (window)
                m_windows.push_back(window);
        }
    };
    inline CWindowState* windowState() {
        static CWindowState state;
        return &state;
    }
}

namespace Layout {
    class ITarget {
      public:
        virtual ~ITarget() = default;
        virtual bool floating() const          = 0;
        virtual void setFloating(bool)         = 0;
        virtual Hyprutils::Math::CBox position() const = 0;
        virtual void setPositionGlobal(const Hyprutils::Math::CBox&, uint8_t = 0) = 0;
        virtual void warpPositionSize()        = 0;
        virtual PHLWINDOW window() const       = 0;
    };

    class CWindowTarget : public ITarget {
      public:
        bool                  floating_ = true;
        Hyprutils::Math::CBox box;
        bool                  floating() const override { return floating_; }
        void                  setFloating(bool on) override { floating_ = on; }
        Hyprutils::Math::CBox position() const override { return box; }
        void                  setPositionGlobal(const Hyprutils::Math::CBox& next, uint8_t = 0) override { box = next; }
        void                  warpPositionSize() override {}
        PHLWINDOW             window() const override { return m_window; }
        PHLWINDOW             m_window;
    };
}

namespace Desktop::View {
    struct NoFocus {
        bool value = false;
        bool valueOrDefault() const { return value; }
    };
    struct TagKeeper {
        bool isTagged(const std::string&) const { return false; }
    };
    struct RuleApplicator {
        TagKeeper m_tagKeeper;
        NoFocus   m_noFocus;
        NoFocus&  noFocus() { return m_noFocus; }
    };
    class CGroup {
      public:
        size_t size() const { return members; }
        size_t members = 1;
    };

    class CWindow {
      public:
        ~CWindow();

        Hyprutils::Math::Vector2D position(IGeometric::eGeometricValueType) const {
            const auto BOX = m_target ? m_target->position() : Hyprutils::Math::CBox{};
            return BOX.pos();
        }
        Hyprutils::Math::Vector2D size(IGeometric::eGeometricValueType) const {
            const auto BOX = m_target ? m_target->position() : Hyprutils::Math::CBox{};
            return BOX.size();
        }
        Hyprutils::Math::CBox layoutBox() const { return m_target ? m_target->position() : Hyprutils::Math::CBox{}; }
        SP<Layout::ITarget>   layoutTarget() { return m_target; }
        PHLWINDOW             parent() { return nullptr; }
        bool                  isModal() { return false; }
        bool                  isX11OverrideRedirect() const { return m_x11OverrideRedirect; }
        bool                  isHidden() const { return false; }
        void                  warpCursor(bool = false) {}
        void                  sendClose() {}
        int64_t               getPID() { return m_pid; }
        static PHLWINDOW      fromView(IView*) { return nullptr; }

        bool                      m_isMapped             = false;
        bool                      m_isFloating           = true;
        bool                      m_pinned               = false;
        bool                      m_isX11                = false;
        bool                      m_x11OverrideRedirect  = false;
        bool                      m_x11WantsFocus        = false;
        bool                      m_noInitialFocus       = false;
        int                       clientId               = 0;
        int64_t                   m_pid                  = 1;
        std::string               m_class;
        std::string               m_title;
        std::string               m_initialClass;
        std::string               m_initialTitle;
        PHLWORKSPACE              m_workspace;
        PHLMONITORREF             m_monitor;
        SP<Layout::ITarget>       m_target;
        CGroup*                   m_group = nullptr;
        SP<RuleApplicator>        m_ruleApplicator = makeShared<RuleApplicator>();
        Hyprutils::Math::Vector2D m_relativeCursorCoordsOnLastWarp;
    };
}

inline Desktop::View::CWindow::~CWindow() = default;

struct CAnimatedVar {
    void warp() {}
};

class CWorkspace {
  public:
    std::string   m_name;
    int64_t       m_id                   = 1;
    bool          m_isSpecialWorkspace   = false;
    bool          expanse                = false;
    PHLMONITORREF m_monitor;
    bool          inert() const { return false; }
    bool          isVisible() const { return true; }
    CAnimatedVar  m_renderOffsetValue;
    CAnimatedVar  m_alphaValue;
    CAnimatedVar* m_renderOffset = &m_renderOffsetValue;
    CAnimatedVar* m_alpha        = &m_alphaValue;
};

namespace Monitor {
    class CMonitor {
      public:
        Hyprutils::Math::Vector2D m_position;
        Hyprutils::Math::Vector2D m_size;
        std::string               m_name;
        bool                      m_enabled = true;
        PHLWORKSPACE              m_activeWorkspace;
        Hyprutils::Math::CBox     logicalBoxMinusReserved() const { return {m_position, m_size}; }
    };
}

namespace Fullscreen {
    enum eFullscreenMode : uint8_t { FSMODE_NONE = 0, FSMODE_FULLSCREEN, FSMODE_MAXIMIZED };
    struct SFullscreenMode {
        eFullscreenMode internal = FSMODE_NONE;
        eFullscreenMode client   = FSMODE_NONE;
    };
    class CController {
      public:
        bool            isFullscreen(PHLWINDOW) { return false; }
        PHLWINDOW       getFullscreenWindow(PHLWORKSPACE) { return nullptr; }
        SFullscreenMode getFullscreenModes(PHLWINDOW) { return {}; }
        bool            layoutManagedFS(PHLWINDOW) { return false; }
        void            setFullscreenMode(PHLWINDOW, eFullscreenMode, eFullscreenMode, bool = false) {}
        void            setFullscreenMode(PHLWINDOW, eFullscreenMode, std::optional<eFullscreenMode>, bool = false) {}
    };
    inline CController* controller() {
        static CController controller;
        return &controller;
    }
}

namespace State {
    class CMonitorState {
      public:
        std::vector<PHLMONITOR> m_monitors;
        const std::vector<PHLMONITOR>& monitors() const { return m_monitors; }
    };
    class CWorkspaceState {
      public:
        std::vector<PHLWORKSPACEREF> m_workspaces;
        const std::vector<PHLWORKSPACEREF>& workspaces() const { return m_workspaces; }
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

class CLayoutManager {
  public:
    void changeFloatingMode(SP<Layout::ITarget> target) {
        if (target)
            target->setFloating(true);
    }
    void setTargetGeom(const Hyprutils::Math::CBox& box, SP<Layout::ITarget> target) {
        if (target)
            target->setPositionGlobal(box);
    }
    void bringTargetToTop(SP<Layout::ITarget>) {}
};
inline CLayoutManager* g_layoutManager = [] {
    static CLayoutManager manager;
    return &manager;
}();

class CHyprRenderer {
  public:
    void damageMonitor(PHLMONITOR) {}
    void damageBox(const Hyprutils::Math::CBox&) {}
};
inline CHyprRenderer* g_pHyprRenderer = [] {
    static CHyprRenderer renderer;
    return &renderer;
}();

class CInputManager {
  public:
    uint32_t                  mods = 0;
    Hyprutils::Math::Vector2D mouse;
    PHLWINDOW                 m_forcedFocus;
    std::vector<int>          m_exclusiveLSes;
    bool                      heldButtons = false;
    uint32_t                  getModsFromAllKBs() const { return mods; }
    Hyprutils::Math::Vector2D getMouseCoordsInternal() const { return mouse; }
    void                      simulateMouseMovement() {}
    void                      recheckIdleInhibitorStatus() {}
    bool                      isConstrained() const { return false; }
    bool                      hasHeldButtons() const { return heldButtons; }
};
inline CInputManager* g_pInputManager = [] {
    static CInputManager manager;
    return &manager;
}();

class CSeatManager {
  public:
    struct {
        WP<Desktop::View::CWLSurfaceResource> pointerFocus;
        WP<Desktop::View::CWLSurfaceResource> keyboardFocus;
    } m_state;
    int  keyboardClient = 0;
    void setKeyboardFocus(void*) { keyboardClient = 0; }
};
inline CSeatManager* g_pSeatManager = [] {
    static CSeatManager seat;
    return &seat;
}();

class CCompositor {
  public:
    wl_event_loop* m_wlEventLoop = nullptr;
};
inline CCompositor* g_pCompositor = nullptr;

class CEventLoopManager {
  public:
    struct Item {
        uint64_t              id;
        std::function<void()> fn;
    };
    std::vector<Item> q;
    uint64_t          seq = 0;
    uint64_t          doLater(std::function<void()> fn) {
        q.push_back({++seq, std::move(fn)});
        return seq;
    }
    void removeDoLater(uint64_t id) {
        std::erase_if(q, [&](const Item& item) { return item.id == id; });
    }
};
inline CEventLoopManager* g_pEventLoopManager = [] {
    static CEventLoopManager manager;
    return &manager;
}();

inline void flushLaters() {
    auto& q = g_pEventLoopManager->q;
    for (int guard = 0; guard < 8 && !q.empty(); ++guard) {
        auto batch = std::move(q);
        q.clear();
        for (auto& item : batch)
            item.fn();
    }
}

namespace Pointer::Cursor {
    constexpr int CURSOR_OVERRIDE_SPECIAL_ACTION = 1;
    class COverrideController {
      public:
        void unsetOverride(int) {}
        void setOverride(const std::string&, int) {}
    };
    inline COverrideController* overrideController = [] {
        static COverrideController controller;
        return &controller;
    }();
}

namespace Desktop::View {
    class CWLSurface {
      public:
        static SP<CWLSurface> fromResource(SP<CWLSurfaceResource>) { return nullptr; }
        IView*                view() { return nullptr; }
    };
}

namespace Math {
    enum eDirection { DIRECTION_LEFT, DIRECTION_RIGHT, DIRECTION_UP, DIRECTION_DOWN };
}
namespace Config {
    using INTEGER = int;
    using BOOL    = bool;
    using STRING  = std::string;
    namespace Actions {
        inline bool changeWorkspace(PHLWORKSPACE) { return true; }
        inline bool changeWorkspace(const std::string&) { return true; }
        inline void moveFocus(Math::eDirection) {}
    }
}

template <typename T>
class CConfigValue {
  public:
    explicit CConfigValue(const std::string&) {}
    T operator*() const { return T{}; }
};

namespace Log {
    enum eLevel { DEBUG, INFO, ERR, CRIT };
    class CLogger {
      public:
        template <typename... Args>
        void log(eLevel, std::format_string<Args...>, Args&&...) {}
    };
    inline CLogger* logger = [] {
        static CLogger logger;
        return &logger;
    }();
}

constexpr int WL_POINTER_AXIS_SOURCE_WHEEL       = 0;
constexpr int WL_POINTER_AXIS_SOURCE_FINGER      = 1;
constexpr int WL_POINTER_AXIS_VERTICAL_SCROLL    = 0;
constexpr int WL_POINTER_AXIS_HORIZONTAL_SCROLL  = 1;

namespace Desktop::View {
    enum eViewType : uint8_t { VIEW_TYPE_WINDOW = 0, VIEW_TYPE_LAYER_SURFACE };
    class IView {
      public:
        virtual ~IView() = default;
        virtual eViewType type() const { return VIEW_TYPE_WINDOW; }
    };
    class CLayerSurface {
      public:
        static CLayerSurface* fromView(IView*) { return nullptr; }
        int                   m_layer = 0;
    };
}

class IPointer {
  public:
    struct SAxisEvent {
        int    source = 0;
        int    axis   = 0;
        double delta  = 0;
    };
    struct SButtonEvent {
        uint32_t button = 0;
        int      state  = 0;
    };
    struct SPinchBeginEvent {};
    struct SPinchUpdateEvent {
        double scale = 1;
    };
    struct SPinchEndEvent {};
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

using HANDLE = void*;
using Hyprutils::Math::CBox;
using Hyprutils::Math::Vector2D;
