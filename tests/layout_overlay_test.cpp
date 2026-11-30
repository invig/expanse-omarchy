// A client chooses its own app id and a size larger than the screen. Expanse
// must still cap that window when it fits or glides, and must lay the other
// windows out from the capped size.
//
// The Wayland steps below are the Hyprland 0.56.2 path (xdg set_app_id,
// set_window_geometry, commit, map, desired geometry). The layout, fit, glide,
// restore, and reopen calls are Expanse's.
#include "../src/Canvas.hpp"
#include "../src/Mode.hpp"

#include <hyprland/src/Compositor.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/desktop/view/WLSurface.hpp>
#include <hyprland/src/desktop/view/Window.hpp>
#include <hyprland/src/layout/LayoutManager.hpp>
#include <hyprland/src/managers/SeatManager.hpp>
#include <hyprland/src/managers/input/InputManager.hpp>
#include <hyprland/src/plugins/PluginAPI.hpp>

#include <linux/input-event-codes.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace Hyprutils::Math;
using namespace Hyprutils::Memory;

namespace Expanse::Toast {
    void show(const std::string&) {}
    void draw(const PHLMONITOR&) {}
    void afterFrame(const PHLMONITOR&) {}
    void shutdown() {}
}

namespace {

    using Expanse::g_canvas;

    int g_failures = 0;

    const CBox SCREEN{0, 0, 800, 600};

    void fail(const std::string& text) {
        ++g_failures;
        std::printf("FAIL %s\n", text.c_str());
    }

    CBox boxOf(const PHLWINDOW& window) {
        return {window->position(Desktop::View::IGeometric::GEOMETRIC_GOAL), window->size(Desktop::View::IGeometric::GEOMETRIC_GOAL)};
    }

    // ViewHitTester::windowAt with ALLOW_FLOATING, no decoration extents
    // (InputManager::processMouseDownNormal asks for that hit). Windows are
    // stored bottom to top; the last one is checked first.
    PHLWINDOW windowAt(const Vector2D& pos) {
        const auto& WINDOWS = Desktop::windowState()->windows();
        for (auto it = WINDOWS.rbegin(); it != WINDOWS.rend(); ++it) {
            const auto& w = *it;
            if (!w || !w->m_isMapped || !w->m_isFloating || w->m_pinned || w->isHidden())
                continue;
            if (w->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT).containsPoint(pos))
                return w;
        }
        return nullptr;
    }

    struct SDesk {
        PHLMONITOR             monitor;
        PHLWORKSPACE           workspace;
        SP<Layout::CSpace>     space;
        SP<Layout::CAlgorithm> algorithm;
    };

    SDesk desk;

    void setup() {
        Expanse::Mode::add(nullptr);
        auto tiled = HyprlandAPI::g_tiledFactory();
        desk.monitor = makeShared<Monitor::CMonitor>();
        desk.monitor->m_position = SCREEN.pos();
        desk.monitor->m_size     = SCREEN.size();
        desk.workspace = makeShared<CWorkspace>();
        desk.workspace->m_name    = "1";
        desk.workspace->m_monitor = desk.monitor;
        desk.space = makeShared<Layout::CSpace>();
        desk.space->m_workspace = desk.workspace;
        desk.space->m_workArea  = SCREEN;
        desk.algorithm = makeShared<Layout::CAlgorithm>(std::move(tiled));
        desk.algorithm->attach(desk.algorithm, desk.space);
        desk.space->m_algorithm = desk.algorithm;
        desk.workspace->m_space = desk.space;
        desk.monitor->m_activeWorkspace = desk.workspace;
        Desktop::focusState()->m_monitor = desk.monitor;
        State::monitorState()->m_monitors = {desk.monitor};
        State::workspaceState()->m_workspaces = {desk.workspace};
    }

    // set_app_id, set_window_geometry, commit, map, then the real Expanse
    // layout (CExpanseAlgorithm::newTarget -> adoptTiled).
    PHLWINDOW openClient(const std::string& appId, const CBox& geometry, const Vector2D& surface) {
        auto toplevel = makeShared<CXDGToplevelResource>();
        toplevel->m_state.appid = appId;
        auto xdg = makeShared<CXDGSurfaceResource>();
        xdg->m_toplevel = toplevel;
        xdg->m_pending.geometry = geometry;
        xdg->surfaceSize        = surface;
        xdg->commit();

        auto window = makeShared<Desktop::View::CWindow>();
        window->m_xdgSurface = xdg;
        window->m_workspace  = desk.workspace;
        window->m_monitor    = desk.monitor;
        window->mapWindow();

        auto target = makeShared<CTestTarget>();
        target->m_window = window;
        target->m_space  = desk.space;
        window->m_target = target;

        auto resource = makeShared<CWLSurfaceResource>();
        auto wlSurface = makeShared<Desktop::View::CWLSurface>();
        wlSurface->m_view = window;
        resource->surface = wlSurface;
        window->m_surfaceResource = resource;

        Desktop::windowState()->windows().push_back(window);
        desk.space->m_algorithm->tiledAlgo()->newTarget(target);
        drainLaters();
        return window;
    }

    void place(const PHLWINDOW& window, const CBox& box) {
        window->m_target->setFloating(true);
        window->m_target->setPositionGlobal(box);
        window->m_target->warpPositionSize();
    }

    void retire(const PHLWINDOW& window) {
        if (!window)
            return;
        window->m_isMapped = false;
        window->m_workspace.reset();
        std::erase(Desktop::windowState()->windows(), window);
    }

    void idle() {
        g_canvas.reset();
    }

    bool capped(const PHLWINDOW& window) {
        const CBox BOX = boxOf(window);
        return BOX.w <= SCREEN.w + 0.5 && BOX.h <= SCREEN.h + 0.5;
    }

    void expectCapped(const char* name, const PHLWINDOW& window) {
        const CBox BOX = boxOf(window);
        if (capped(window))
            return;
        fail(std::format("{} stayed {:.0f}x{:.0f}, larger than the {:.0f}x{:.0f} screen", name, BOX.w, BOX.h, SCREEN.w, SCREEN.h));
    }

    void fitByTidy(const PHLWINDOW& window) {
        idle();
        g_canvas.tidy();
    }

    // --- cases ---

    void ordinaryWindowIsCapped(const char* appId) {
        idle();
        auto window = openClient(appId, {0, 0, 4000, 2200}, {});
        g_canvas.tidy();
        expectCapped(appId, window);
        retire(window);
        idle();
    }

    void spoofedIdStaysOversized(const std::string& appId, const CBox& geometry, const Vector2D& surface) {
        idle();
        auto window = openClient(appId, geometry, surface);
        g_canvas.tidy();
        expectCapped(std::format("tidy of '{}'", appId).c_str(), window);
        idle();
        // Glide is the other resize. Open a fresh one so tidy didn't already shrink it.
        retire(window);
        window = openClient(appId, geometry, surface);
        g_canvas.glideTo(window, false);
        expectCapped(std::format("glide to '{}'", appId).c_str(), window);
        retire(window);
        idle();
    }

    void neighborIsShiftedByTheSpoofedWidth() {
        idle();
        auto neighbor = openClient("kate", {0, 0, 200, 180}, {});
        auto attacker = openClient("anydesk", {0, 0, 4000, 2200}, {});
        // Gap-anchored: the neighbor sits the standard gap past the attacker's right edge.
        place(attacker, {0, 0, 4000, 2200});
        place(neighbor, {4020, 0, 200, 180});
        g_canvas.tidy();

        const CBox ATTACKER = boxOf(attacker);
        const CBox NEIGHBOR = boxOf(neighbor);
        expectCapped("tidy of a spoofed anydesk window", attacker);
        // Laid out from the capped width, the neighbor stays within a screen of the attacker.
        if (NEIGHBOR.x > ATTACKER.x + SCREEN.w + 20.0 + 1.0)
            fail(std::format("neighbor left at x={:.0f} after tidy (attacker {:.0f}x{:.0f} at x={:.0f})", NEIGHBOR.x, ATTACKER.w, ATTACKER.h, ATTACKER.x));

        idle();
        const Vector2D POINT{790, 50};
        const auto HIT = windowAt(POINT);
        if (HIT != neighbor)
            fail(std::format("point ({:.0f},{:.0f}) hits {} after tidy", POINT.x, POINT.y, HIT == attacker ? "the oversized window" : "nothing"));

        g_pInputManager->m_mouse = POINT;
        g_pSeatManager->m_state.pointerFocus = attacker->m_surfaceResource;
        // The pointer is over a window, so Expanse must not swallow the click.
        if (g_canvas.onMouseButton(BTN_LEFT, true))
            fail("a click at 100% on the covered area was swallowed");

        retire(neighbor);
        retire(attacker);
        idle();
    }

    void screenFitKeepsAnOverlapThatOnlyTheHugeWindowMakes() {
        idle();
        auto neighbor = openClient("kate", {0, 0, 150, 120}, {});
        auto attacker = openClient("vncviewer", {0, 0, 3000, 400}, {});
        place(attacker, {0, 0, 3000, 400});
        place(neighbor, {1000, 50, 150, 120});
        g_canvas.simulateScreen(std::nullopt);

        const CBox ATTACKER = boxOf(attacker);
        const CBox NEIGHBOR = boxOf(neighbor);
        expectCapped("screen fit of a spoofed vncviewer window", attacker);
        if (ATTACKER.overlaps(NEIGHBOR))
            fail(std::format("screen fit left an overlap that the {:.0f}-wide window causes (neighbor at x={:.0f})", ATTACKER.w, NEIGHBOR.x));

        retire(neighbor);
        retire(attacker);
        idle();
    }

    void reopenKeepsTheClientSize() {
        idle();
        auto first = openClient("rustdesk", {0, 0, 400, 300}, {});
        place(first, {40, 40, 400, 300});
        g_canvas.onWindowClose(first);
        retire(first);

        auto again = openClient("rustdesk", {0, 0, 4000, 2200}, {});
        g_canvas.onWindowOpen(again);
        drainLaters();
        expectCapped("a reopened rustdesk window", again);
        retire(again);
        idle();
    }

    void restoreKeepsTheClientSize() {
        idle();
        Expanse::Store::SLayout layout;
        layout.windows.push_back({
            .app       = "anydesk",
            .title     = "",
            .workspace = desk.workspace->m_name,
            .frame     = {20, 20, 400, 300},
            .preferred = Vector2D{400, 300},
            .home      = Vector2D{20, 20},
        });
        Expanse::Store::saveSnapshot(layout);

        auto window = openClient("anydesk", {0, 0, 4000, 2200}, {});
        if (!g_canvas.restoreLayout(0))
            fail("restoreLayout did not run");
        expectCapped("restore of a spoofed anydesk window", window);
        retire(window);
        idle();
    }

} // namespace

int main() {
    setenv("XDG_STATE_HOME", "/tmp/expanse-layout-overlay-test", 1);
    setup();

    for (const char* APP : {"firefox", "notqemu", "anydesk-fork"})
        ordinaryWindowIsCapped(APP);
    if (g_failures) {
        std::printf("layout overlay: an ordinary window was not capped, so the harness is not fitting\n");
        return 1;
    }

    for (const char* APP : {"anydesk", "AnyDesk", "rustdesk", "vncviewer", "qemu", "QEMU-system-x86_64", "looking-glass-client", "virt-manager", "remote-viewer",
                            "virt-viewer", "org.gnome.boxes", "virtualbox machine", "virtualboxvm", "vmware", "vmplayer", "org.remmina.remmina",
                            "org.gnome.connections", "com.moonlight_stream.moonlight", "xfreerdp", "wlfreerdp", "sdl-freerdp", "org.kde.krdc"})
        spoofedIdStaysOversized(APP, {0, 0, 4000, 2200}, {});
    // A commit whose window geometry is empty still carries the buffer size.
    spoofedIdStaysOversized("anydesk", {0, 0, 0, 0}, {4000, 2200});

    neighborIsShiftedByTheSpoofedWidth();
    screenFitKeepsAnOverlapThatOnlyTheHugeWindowMakes();
    reopenKeepsTheClientSize();
    restoreKeepsTheClientSize();

    if (g_failures == 0)
        std::printf("layout overlay: all cases pass\n");
    else
        std::printf("layout overlay: %d failed\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
