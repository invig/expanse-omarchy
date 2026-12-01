// A new window must not be anchored to another process that copied its app id.
// These checks fail while that placement is still driven by the app id alone.
//
// Hyprland 0.56.2 (efb50993780079460b0cbed1363e2166a2de1d9f) stores the id with
// no check against the process:
//   xdg_toplevel.set_app_id copies the client string (protocols/XDGShell.cpp:188-190)
//   fetchClass returns it (desktop/view/Window.cpp:1502-1505)
//   mapWindow assigns m_initialClass (Window.cpp:2081)
//   openLate then runs (Window.cpp:2555), and main.cpp:459-460 calls onWindowOpen
//   the pid is the socket peer (Window.cpp:469-475), or the X client pid
//   (xwayland/XSurface.cpp:21-39), never the app id
// X11 WM_CLASS takes the class half (xwayland/XWM.cpp:221-227, 339-340).
// Focus of the new window happens before openLate (Window.cpp:2444-2458) and
// does not raise (layout/LayoutManager.cpp:156-164).

#include <filesystem>
#include <sstream>

#include "expanse_test_hyprland.hpp"

#define private public
#define protected public
#include "../src/Canvas.hpp"
#undef private
#undef protected

#include "../src/Arrange.hpp"
#include "../src/HotCorner.hpp"
#include "../src/Mode.hpp"
#include "../src/Toast.hpp"

#include <wayland-server.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>

using namespace Expanse;
using Desktop::View::IGeometric;

static int failures = 0;

static void expect(const char* name, bool ok) {
    if (ok)
        return;
    ++failures;
    std::printf("FAIL %s\n", name);
}

namespace Expanse::Mode {
    bool isExpanse(const PHLWORKSPACE& workspace) {
        return workspace && workspace->m_expanse && !workspace->m_isSpecialWorkspace;
    }
    std::string layoutName(const PHLWORKSPACE&) {
        return "expanse";
    }
}

namespace Expanse::Toast {
    void show(const std::string&) {}
}

std::string Expanse::CHotCorner::corner() const {
    return choice.value_or("bottom");
}

// protocols/XDGShell.cpp:188-190, then fetchClass / mapWindow as cited above.
static std::string initialClassFromWaylandAppId(const std::string& appId) {
    return appId;
}

// xwayland/XWM.cpp:221-227. `bytes` is the WM_CLASS property value, NULs included.
static std::string initialClassFromX11WmClass(const std::string& bytes) {
    std::string appid = bytes;
    if (std::count(appid.begin(), appid.end(), '\0') == 2)
        appid = appid.substr(appid.find_first_of('\0') + 1);
    if (!appid.empty())
        appid.pop_back();
    return appid;
}

struct SWorld {
    wl_display*  display = nullptr;
    PHLMONITOR   monitor;
    PHLWORKSPACE workspace;
};

static SWorld g_world;

static void clearTimers() {
    auto drop = [](wl_event_source*& source) {
        if (!source)
            return;
        wl_event_source_remove(source);
        source = nullptr;
    };
    drop(g_canvas.m_arrivalTimer);
    drop(g_canvas.m_focusTimer);
    drop(g_canvas.m_animationTimer);
    drop(g_canvas.m_saveTimer);
    drop(g_canvas.m_fullscreenTimer);
    drop(g_canvas.m_relayoutTimer);
    drop(g_canvas.m_scrollEndTimer);
}

static void resetScene() {
    clearTimers();
    // Drop idle callbacks left queued, by dispatching once with no timers armed.
    if (g_pCompositor && g_pCompositor->m_wlEventLoop)
        wl_event_loop_dispatch(g_pCompositor->m_wlEventLoop, 0);

    Desktop::windowState()->m_windows.clear();
    Desktop::focusState()->m_window.reset();
    g_canvas.m_state     = CCanvas::STATE_IDLE;
    g_canvas.m_paused    = false;
    g_canvas.m_autoCentre = true;
    g_canvas.m_animating = false;
    g_canvas.m_fresh.clear();
    g_canvas.m_appOpened.clear();
    g_canvas.m_arrivals.clear();
    g_canvas.m_unplaced.clear();
    g_canvas.m_pool.clear();
    g_canvas.m_originals.clear();
    g_canvas.m_scrolled.clear();
    g_canvas.m_fitted.clear();
    g_canvas.m_target.reset();
    g_canvas.m_inWindow.reset();
    g_canvas.m_monitor.reset();
    g_canvas.m_workspace.reset();
    g_canvas.m_layoutMonitor.reset();
    g_canvas.m_layoutWorkspace.reset();
    g_canvas.m_camera = {};
    g_canvas.m_glides = 0;
    g_canvas.m_viewPlaced = false;
}

static void pump(int ms) {
    wl_event_loop_dispatch(g_pCompositor->m_wlEventLoop, ms);
}

// Idles (place), the focus timer, the arrival timer, the glide, then commit.
static void settle() {
    pump(0);
    pump(200);
    pump(400);
    pump(800);
    pump(0);
    pump(0);
}

static PHLWINDOW makeWindow(const std::string& initialClass, pid_t pid, const CBox& box) {
    auto window                 = makeShared<Desktop::View::CWindow>();
    window->target->self        = window;
    window->m_initialClass      = initialClass;
    window->m_class             = initialClass;
    window->m_pid               = pid;
    window->m_isMapped          = true;
    window->m_isFloating        = true;
    window->target->isFloating  = true;
    window->m_workspace         = g_world.workspace;
    window->m_monitor           = g_world.monitor;
    window->setGeom(box);
    Desktop::windowState()->m_windows.push_back(window);
    return window;
}

// The user was in this window. Hyprland 0.56 does not raise on focus.
static void userWasIn(const PHLWINDOW& window) {
    Desktop::focusState()->fullWindowFocus(window, Desktop::FOCUS_REASON_KEYBIND);
    g_canvas.onFocus(window, Desktop::FOCUS_REASON_KEYBIND);
    pump(0);
}

// mapWindow focuses the new window, then openLate reaches onWindowOpen.
static void mapNewWindow(const PHLWINDOW& window) {
    Desktop::focusState()->fullWindowFocus(window, Desktop::FOCUS_REASON_NEW_WINDOW);
    g_canvas.onFocus(window, Desktop::FOCUS_REASON_NEW_WINDOW);
    g_canvas.onWindowOpen(window);
    settle();
}

static CBox boxOf(const PHLWINDOW& window) {
    return {window->position(IGeometric::GEOMETRIC_GOAL), window->size(IGeometric::GEOMETRIC_GOAL)};
}

static bool near(const Vector2D& a, const Vector2D& b) {
    return std::abs(a.x - b.x) < 0.6 && std::abs(a.y - b.y) < 0.6;
}

static bool nearBox(const CBox& a, const CBox& b) {
    return near(a.pos(), b.pos()) && near(a.size(), b.size());
}

static double dist(const Vector2D& a, const Vector2D& b) {
    return a.distance(b);
}

static CBox visibleArea() {
    return g_world.monitor->logicalBoxMinusReserved();
}

// The spot placeNewWindow would choose for this anchor, from the windows mapped now.
static std::optional<Vector2D> spotBeside(const PHLWINDOW& neu, const PHLWINDOW& anchor) {
    std::vector<CBox> others;
    for (const auto& window : Desktop::windowState()->windows()) {
        if (window == neu || !window->m_isMapped)
            continue;
        others.push_back(boxOf(window));
    }
    const auto SOURCE = anchor ? std::optional<CBox>{boxOf(anchor)} : std::nullopt;
    const auto NEAR   = SOURCE ? SOURCE->middle() : visibleArea().middle();
    return Arrange::freeSpot(boxOf(neu).size(), others, SOURCE, NEAR, visibleArea(), !g_canvas.m_autoCentre);
}

static void testClassParsing() {
    expect("wayland app id is stored unchanged", initialClassFromWaylandAppId("org.mozilla.firefox") == "org.mozilla.firefox");
    const char RAW[] = {'n', 'o', 't', '-', 't', 'h', 'e', '-', 'c', 'l', 'a', 's', 's', '\0', 'e', 'd', 'i', 't', 'o', 'r', '\0'};
    expect("x11 class half becomes the app id", initialClassFromX11WmClass(std::string(RAW, sizeof RAW)) == "editor");
}

// The focused window of this process, even when a different process with the
// same app id is in front of it and another window of this process is higher.
static void testSameProcessBeatsSpoofedAppId(const std::string& victimClass) {
    resetScene();
    const auto REAL     = makeWindow(victimClass, 10, {40, 40, 200, 200});
    const auto SIBLING  = makeWindow(victimClass, 10, {40, 320, 200, 200});
    const auto ATTACKER = makeWindow(victimClass, 99, {700, 40, 200, 200});
    userWasIn(REAL);
    const auto OPENED = makeWindow(victimClass, 10, {400, 400, 180, 160});
    const auto WANT   = spotBeside(OPENED, REAL);
    const auto SPOOF  = spotBeside(OPENED, ATTACKER);
    expect("same-process spot exists", WANT.has_value() && SPOOF.has_value() && !near(*WANT, *SPOOF));
    mapNewWindow(OPENED);
    expect("new window stays beside the focused window of its process", WANT && near(boxOf(OPENED).pos(), *WANT));
    expect("new window is not placed beside the spoofed app id", SPOOF && !near(boxOf(OPENED).pos(), *SPOOF));
    (void)SIBLING;
}

// No window of this process is open. The frontmost window is a different app.
// The copy of the app id, behind it, must not win.
static void testFrontmostWhenNoSameProcess() {
    resetScene();
    const auto ATTACKER = makeWindow("browser", 99, {680, 60, 220, 180});
    const auto TERMINAL = makeWindow("terminal", 5, {30, 40, 300, 240});
    userWasIn(TERMINAL);
    const auto OPENED = makeWindow("browser", 7, {420, 420, 200, 160});
    const auto WANT   = spotBeside(OPENED, TERMINAL);
    const auto SPOOF  = spotBeside(OPENED, ATTACKER);
    expect("frontmost spot differs from the spoof", WANT && SPOOF && !near(*WANT, *SPOOF));
    mapNewWindow(OPENED);
    expect("with no same process, the new window is beside the frontmost window", WANT && near(boxOf(OPENED).pos(), *WANT));
    expect("a copied app id behind the front window is not the anchor", SPOOF && !near(boxOf(OPENED).pos(), *SPOOF));
}

// The only match is a different process. Its free spot is off the screen.
// The view must not glide there.
static void testNoGlideForSpoofedAppId() {
    resetScene();
    g_world.monitor->m_size = {800, 600};
    const auto ATTACKER     = makeWindow("editor", 99, {0, 0, 800, 600});
    const auto ATTACKER_AT  = boxOf(ATTACKER);
    const auto OPENED       = makeWindow("editor", 10, {100, 80, 400, 300});
    const auto OPENED_AT    = boxOf(OPENED);
    const auto SPOOF        = spotBeside(OPENED, ATTACKER);
    expect("spoofed anchor's free spot is off the screen", SPOOF && (SPOOF->x < 0 || SPOOF->y < 0 || SPOOF->x + 400 > 800 || SPOOF->y + 300 > 600));
    mapNewWindow(OPENED);
    const bool ON_SCREEN = boxOf(OPENED).x >= -1 && boxOf(OPENED).y >= -1 && boxOf(OPENED).x + boxOf(OPENED).w <= 801 && boxOf(OPENED).y + boxOf(OPENED).h <= 601;
    expect("a copied app id does not take the new window off screen", ON_SCREEN);
    expect("a copied app id does not move the window that was already there", nearBox(boxOf(ATTACKER), ATTACKER_AT));
    expect("a copied app id does not glide the view", g_canvas.m_state == CCanvas::STATE_IDLE && g_canvas.m_glides == 0);
    expect("Hyprland's on-screen position is kept", nearBox(boxOf(OPENED), OPENED_AT));
    (void)SPOOF;
    g_world.monitor->m_size = {1000, 800};
}

// Same process, last focused, off the current view. The copy on screen must
// not win, and the off-screen glide is kept for that real anchor.
static void testGlideFollowsSameProcess() {
    resetScene();
    const auto REAL     = makeWindow("editor", 10, {-1600, 40, 220, 200});
    const auto ATTACKER = makeWindow("editor", 99, {80, 60, 200, 180});
    userWasIn(REAL);
    const auto OPENED = makeWindow("editor", 10, {300, 300, 200, 160});
    const auto WANT   = spotBeside(OPENED, REAL);
    const auto SPOOF  = spotBeside(OPENED, ATTACKER);
    expect("off-screen same-process spot differs from the spoof", WANT && SPOOF && !near(*WANT, *SPOOF));
    mapNewWindow(OPENED);
    // A glide shifts every window by the same amount, so the gap to the anchor stays.
    const Vector2D GAP      = boxOf(OPENED).pos() - boxOf(REAL).pos();
    const Vector2D WANT_GAP = WANT ? *WANT - CBox{-1600, 40, 220, 200}.pos() : Vector2D{};
    const Vector2D SPOOF_GAP = SPOOF ? *SPOOF - CBox{80, 60, 200, 180}.pos() : Vector2D{};
    const Vector2D GOT_SPOOF = boxOf(OPENED).pos() - boxOf(ATTACKER).pos();
    expect("off-screen window of the same process stays the anchor", near(GAP, WANT_GAP));
    expect("the on-screen copy is not the anchor", !near(GOT_SPOOF, SPOOF_GAP));
    expect("the view glides when the same-process anchor's spot is off screen", g_canvas.m_glides > 0);
}

// Opened while a glide is in progress: placement runs later and looks up the
// anchor again. The second lookup has the same rule.
static void testDeferredPlacementRecomputesAnchor() {
    resetScene();
    const auto REAL     = makeWindow("editor", 10, {40, 40, 200, 200});
    const auto ATTACKER = makeWindow("editor", 99, {700, 40, 200, 200});
    userWasIn(REAL);
    g_canvas.m_state     = CCanvas::STATE_GLIDING;
    g_canvas.m_monitor   = g_world.monitor;
    g_canvas.m_workspace = g_world.workspace;
    g_canvas.m_camera    = {g_world.monitor->m_position, 1.0};
    const auto OPENED = makeWindow("editor", 10, {400, 400, 180, 160});
    const auto WANT   = spotBeside(OPENED, REAL);
    const auto SPOOF  = spotBeside(OPENED, ATTACKER);
    Desktop::focusState()->fullWindowFocus(OPENED, Desktop::FOCUS_REASON_NEW_WINDOW);
    g_canvas.onFocus(OPENED, Desktop::FOCUS_REASON_NEW_WINDOW);
    g_canvas.onWindowOpen(OPENED);
    pump(0);
    expect("the window waits until the glide can place it", g_canvas.m_unplaced.size() == 1);
    g_canvas.m_state = CCanvas::STATE_IDLE;
    g_canvas.placeUnplaced();
    settle();
    expect("a deferred placement still anchors to the same process", WANT && near(boxOf(OPENED).pos(), *WANT));
    expect("a deferred placement does not use the copied app id", SPOOF && !near(boxOf(OPENED).pos(), *SPOOF));
}

// A saved spot is for this app. A different process that copied the app id,
// mapped a few seconds earlier, must not make this window "fresh" and drag it
// off that spot.
static void testSavedSpotIgnoresSpoofedAppId() {
    resetScene();
    Store::SWindow saved;
    saved.app   = "editor";
    saved.title = Store::titleKey("Notes");
    saved.workspace = "1";
    saved.frame = {90, 70, 260, 200};
    saved.pid   = 10;

    auto placeOnce = [&](bool attacker) {
        resetScene();
        g_canvas.m_pool = {saved};
        PHLWINDOW decoy;
        if (attacker) {
            decoy = makeWindow("editor", 99, {640, 360, 200, 180});
            g_canvas.m_appOpened["editor"] = std::chrono::steady_clock::now() - std::chrono::seconds(4);
        }
        auto opened             = makeWindow(initialClassFromWaylandAppId("editor"), 10, {360, 300, 200, 160});
        opened->m_initialTitle  = "Notes";
        opened->m_title         = "Notes";
        mapNewWindow(opened);
        return boxOf(opened).pos();
    };

    const auto ORACLE = placeOnce(false);
    const auto GOT    = placeOnce(true);
    resetScene();
    g_canvas.m_pool = {saved};
    const auto DECOY  = makeWindow("editor", 99, {640, 360, 200, 180});
    g_canvas.m_appOpened["editor"] = std::chrono::steady_clock::now() - std::chrono::seconds(4);
    const auto OPENED = makeWindow("editor", 10, {360, 300, 200, 160});
    OPENED->m_initialTitle = "Notes";
    const auto SPOOF = spotBeside(OPENED, DECOY);
    expect("saved spot and the spoofed spot differ", SPOOF && dist(ORACLE, *SPOOF) > 50);
    expect("a copied app id does not pull a restored window off its saved spot", dist(GOT, ORACLE) + 0.5 < dist(GOT, *SPOOF));
}

int main() {
    g_world.display = wl_display_create();
    if (!g_world.display) {
        std::printf("FAIL wayland display\n");
        return 1;
    }
    g_pCompositor->m_wlEventLoop = wl_display_get_event_loop(g_world.display);
    g_world.monitor              = makeShared<Monitor::CMonitor>();
    g_world.monitor->m_position  = {0, 0};
    g_world.monitor->m_size      = {1000, 800};
    g_world.workspace            = makeShared<CWorkspace>();
    g_world.workspace->m_name    = "1";
    g_world.workspace->m_expanse = true;
    g_world.workspace->m_monitor = g_world.monitor;
    g_world.monitor->m_activeWorkspace = g_world.workspace;
    Desktop::focusState()->m_monitor   = g_world.monitor;
    State::monitorState()->m_monitors  = {g_world.monitor};
    State::workspaceState()->add(g_world.workspace);

    testClassParsing();
    testSameProcessBeatsSpoofedAppId(initialClassFromWaylandAppId("editor"));
    testSameProcessBeatsSpoofedAppId(initialClassFromX11WmClass(std::string("inst\0editor\0", 12)));
    testFrontmostWhenNoSameProcess();
    testNoGlideForSpoofedAppId();
    testGlideFollowsSameProcess();
    testDeferredPlacementRecomputesAnchor();
    testSavedSpotIgnoresSpoofedAppId();

    clearTimers();
    wl_display_destroy(g_world.display);

    if (failures == 0)
        std::printf("app id placement: all cases pass\n");
    else
        std::printf("app id placement: %d failed\n", failures);
    return failures == 0 ? 0 : 1;
}
