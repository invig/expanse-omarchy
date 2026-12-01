// Spec for the fullscreen-exit focus theft. These cases fail while a client
// that does not have the keyboard can make Expanse glide the workspace onto
// its window, and pass once that stop being true.
//
// The compositor pieces (client request -> fullscreen state -> event) are the
// Hyprland 0.56.2 path, transcribed in tests/support/hyprland_model.cpp. The
// canvas reaction is the plugin's own code.
#include "../src/Canvas.hpp"
#include "../src/Later.hpp"

#include "hyprland_all.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace Desktop::View;
using namespace Fullscreen;

namespace Expanse::Mode {
    // Mode.cpp:153. CExpanseAlgorithm is private to that file, so the workspace
    // carries the result of that check: true only for Expanse's layout.
    bool isExpanse(const PHLWORKSPACE& workspace) {
        if (!workspace || workspace->m_isSpecialWorkspace || !workspace->m_space)
            return false;
        return workspace->m_expanse;
    }

    std::string layoutName(const PHLWORKSPACE& workspace) {
        return isExpanse(workspace) ? "expanse" : "master";
    }
}

namespace Expanse {
    // CanvasInput.cpp. commit() and reset() call these for the cursor and a
    // coasting pan. They do not decide focus or where windows move.
    void CCanvas::updateCursor() {
    }
    void CCanvas::stopCoasting() {
    }
    void CCanvas::coast() {
    }

    // CanvasInput.cpp:722. glideTo asks this only when the view was placed by
    // the user; these cases leave that flag clear, so the answer is unused.
    bool CCanvas::showsEnough(const PHLWINDOW& window) {
        SOnMonitor here{*this, window->m_monitor.lock()};
        const CBox SHOWING = screenBox(window).intersection(usableArea());
        return SHOWING.w >= 48.0 && SHOWING.h >= 48.0;
    }
}

namespace {

    int g_failures = 0;

    void expect(bool ok, const char* what) {
        if (ok)
            return;
        ++g_failures;
        std::printf("  FAIL %s\n", what);
    }

    PHLWINDOW makeWindow(const char* name, const Vector2D& at, const Vector2D& size, const PHLWORKSPACE& workspace, const PHLMONITOR& monitor, bool x11) {
        auto window = makeShared<CWindow>();
        window->m_self         = window;
        window->m_isMapped     = true;
        window->m_isFloating   = true;
        window->m_class        = name;
        window->m_initialClass = name;
        window->m_title        = name;
        window->m_initialTitle = name;
        window->m_workspace    = workspace;
        window->m_monitor      = monitor;
        window->m_target       = makeShared<Layout::ITarget>();
        window->m_target->m_window   = window;
        window->m_target->m_floating = true;
        window->m_target->setPositionGlobal({at, size});
        if (x11) {
            window->m_xwaylandSurface = makeShared<CXWaylandSurface>();
            window->m_xwaylandSurface->m_events.stateChanged.push_back([ref = PHLWINDOWREF{window}] {
                if (const auto WINDOW = ref.lock())
                    WINDOW->onUpdateState();
            });
        } else {
            auto surface          = makeShared<CXDGSurfaceResource>();
            surface->m_toplevel   = makeShared<CXDGToplevelResource>();
            window->m_xdgSurfaceOwner = surface;
            window->m_xdgSurface       = surface;
            surface->m_toplevel->m_events.stateChanged.push_back([ref = PHLWINDOWREF{window}] {
                if (const auto WINDOW = ref.lock())
                    WINDOW->onUpdateState();
            });
        }
        Desktop::windowState()->windows().push_back(window);
        return window;
    }

    struct SWorld {
        PHLMONITOR   monitor;
        PHLWORKSPACE workspace;
        PHLWINDOW    user;
        PHLWINDOW    attacker;
        CBox         userBox;
    };

    SWorld world(bool expanse, bool attackerIsX11 = false) {
        auto monitor = makeShared<CMonitor>();
        monitor->m_position = {0, 0};
        monitor->m_size     = {1920, 1080};
        monitor->m_name     = "eDP-1";
        monitor->m_enabled  = true;

        auto workspace = makeShared<CWorkspace>();
        workspace->m_name    = "1";
        workspace->m_expanse = expanse;
        workspace->m_space   = makeShared<SSpace>();
        workspace->m_monitor = monitor;
        monitor->m_activeWorkspace = workspace;

        State::monitorState()->monitors() = {monitor};
        Desktop::focusState()->rawMonitorFocus(monitor);

        // The user is on the left. The other window sits off toward the right,
        // so a glide onto it has to move the user's window.
        auto user     = makeWindow("user", {100, 100}, {400, 300}, workspace, monitor, false);
        auto attacker = makeWindow("attacker", {1500, 120}, {300, 200}, workspace, monitor, attackerIsX11);
        Desktop::windowState()->raise(user);
        Desktop::focusState()->fullWindowFocus(user, Desktop::FOCUS_REASON_CLICK);
        Desktop::focusState()->m_focusCount = 0;
        Desktop::windowState()->m_raises    = 0;

        // Same subscription main.cpp registers for events.window.fullscreen.
        Event::bus()->m_events.window.fullscreen.listen([](PHLWINDOW window) { Expanse::g_canvas.onFullscreen(window); });

        g_pCompositor->m_wlEventLoop = wl_event_loop_create();
        return {monitor, workspace, user, attacker, user->m_target->position()};
    }

    void drain(int ms) {
        const int STEP = 20;
        for (int left = ms; left > 0; left -= STEP)
            wl_event_loop_dispatch(g_pCompositor->m_wlEventLoop, STEP);
        wl_event_loop_dispatch(g_pCompositor->m_wlEventLoop, 0);
    }

    // XDGShell.cpp:261-274. The optional is still set while stateChanged runs,
    // and cleared after that returns.
    void xdgFullscreen(const PHLWINDOW& window, bool on) {
        auto* toplevel = window->m_xdgSurface->m_toplevel.get();
        toplevel->m_state.requestsFullscreen = on;
        toplevel->m_events.emit();
        toplevel->m_state.requestsFullscreen.reset();
        toplevel->m_state.requestsFullscreenMonitor.reset();
    }

    // XDGShell.cpp:244-258. onUpdateState toggles from the current client mode;
    // it does not read the bool beyond has_value().
    void xdgMaximized(const PHLWINDOW& window, bool on) {
        auto* toplevel = window->m_xdgSurface->m_toplevel.get();
        toplevel->m_state.requestsMaximize = on;
        toplevel->m_events.emit();
        toplevel->m_state.requestsMaximize.reset();
    }

    // XWM.cpp:455-463. The optional is left set; stateChanged is synchronous.
    void x11Fullscreen(const PHLWINDOW& window, bool on) {
        window->m_xwaylandSurface->m_state.requestsFullscreen = on;
        window->m_xwaylandSurface->m_events.emit();
    }

    void x11Maximized(const PHLWINDOW& window, bool on) {
        window->m_xwaylandSurface->m_state.requestsMaximize = on;
        window->m_xwaylandSurface->m_events.emit();
    }

    // ForeignToplevelWlr.cpp:41-84 and 87-114. No xdg request flag is set.
    void foreignFullscreen(const PHLWINDOW& window, bool on) {
        if (window->m_suppressedEvents & SUPPRESS_FULLSCREEN)
            return;
        if (!window->m_isMapped)
            return;
        if (on)
            Fullscreen::controller()->setFullscreenMode(window, std::nullopt, FSMODE_FULLSCREEN);
        else if (Fullscreen::controller()->getFullscreenModes(window).client == FSMODE_FULLSCREEN)
            Fullscreen::controller()->setFullscreenMode(window, std::nullopt, FSMODE_NONE);
    }

    void foreignMaximized(const PHLWINDOW& window, bool on) {
        if (window->m_suppressedEvents & SUPPRESS_MAXIMIZE)
            return;
        if (!window->m_isMapped)
            return;
        if (on)
            Fullscreen::controller()->setFullscreenMode(window, std::nullopt, FSMODE_MAXIMIZED);
        else if (Fullscreen::controller()->getFullscreenModes(window).client == FSMODE_MAXIMIZED)
            Fullscreen::controller()->setFullscreenMode(window, std::nullopt, FSMODE_NONE);
    }

    // DispatcherTranslator.cpp:167 and ConfigActions.cpp:273. layoutAware is
    // true for the fullscreen dispatcher. The focused window is the target.
    void userToggle(eFullscreenMode mode) {
        const auto WINDOW = Desktop::focusState()->window();
        if (!WINDOW)
            return;
        if (Fullscreen::controller()->isFullscreen(WINDOW, mode))
            Fullscreen::controller()->setFullscreenMode(WINDOW, FSMODE_NONE, std::nullopt, true);
        else
            Fullscreen::controller()->setFullscreenMode(WINDOW, mode, std::nullopt, true);
    }

    bool sameBox(const CBox& box, const CBox& want) {
        return std::abs(box.x - want.x) < 0.5 && std::abs(box.y - want.y) < 0.5 && std::abs(box.w - want.w) < 0.5 && std::abs(box.h - want.h) < 0.5;
    }

    void expectUntouched(const SWorld& here, const char* what) {
        expect(Desktop::focusState()->window().get() == here.user.get(), what);
        expect(Desktop::focusState()->m_focusCount == 0, "keyboard focus was assigned again");
        expect(sameBox(here.user->m_target->position(), here.userBox), "the user's window was moved");
        expect(Desktop::windowState()->m_raises == 0, "a window was raised");
        expect(Desktop::windowState()->windows().back().get() == here.user.get(), "the user's window is no longer on top");
    }

    void clientFullscreenPair(const SWorld& here, void (*set)(const PHLWINDOW&, bool)) {
        set(here.attacker, true);
        set(here.attacker, false);
        drain(1200);
        expectUntouched(here, "focus stayed with the user");
    }

    int unfocused_xdg_fullscreen() {
        const auto HERE = world(true);
        clientFullscreenPair(HERE, xdgFullscreen);
        return g_failures == 0 ? 0 : 1;
    }

    int unfocused_xdg_maximize() {
        const auto HERE = world(true);
        clientFullscreenPair(HERE, xdgMaximized);
        return g_failures == 0 ? 0 : 1;
    }

    int unfocused_x11_fullscreen() {
        const auto HERE = world(true, true);
        clientFullscreenPair(HERE, x11Fullscreen);
        return g_failures == 0 ? 0 : 1;
    }

    int unfocused_x11_maximize() {
        const auto HERE = world(true, true);
        clientFullscreenPair(HERE, x11Maximized);
        return g_failures == 0 ? 0 : 1;
    }

    int unfocused_foreign_fullscreen() {
        const auto HERE = world(true);
        clientFullscreenPair(HERE, foreignFullscreen);
        return g_failures == 0 ? 0 : 1;
    }

    int unfocused_foreign_maximize() {
        const auto HERE = world(true);
        clientFullscreenPair(HERE, foreignMaximized);
        return g_failures == 0 ? 0 : 1;
    }

    // restoreCanvas seeds m_wentFullscreen for windows already fullscreen, then
    // a later client exit uses that seed. pause/resume is the public path
    // through restoreCanvas.
    int resumed_client_exit() {
        auto monitor = makeShared<CMonitor>();
        monitor->m_position = {0, 0};
        monitor->m_size     = {1920, 1080};
        monitor->m_name     = "eDP-1";
        monitor->m_enabled  = true;
        auto workspace = makeShared<CWorkspace>();
        workspace->m_name    = "1";
        workspace->m_expanse = true;
        workspace->m_space   = makeShared<SSpace>();
        workspace->m_monitor = monitor;
        monitor->m_activeWorkspace = workspace;
        State::monitorState()->monitors() = {monitor};
        Desktop::focusState()->rawMonitorFocus(monitor);
        g_pCompositor->m_wlEventLoop = wl_event_loop_create();

        auto user     = makeWindow("user", {100, 100}, {400, 300}, workspace, monitor, false);
        auto attacker = makeWindow("attacker", {1500, 120}, {300, 200}, workspace, monitor, false);
        Desktop::windowState()->raise(user);
        Desktop::focusState()->fullWindowFocus(user, Desktop::FOCUS_REASON_CLICK);

        // Already fullscreen when the canvas notes it. No listener yet, so the
        // enter is not what records it; restoreCanvas is.
        Fullscreen::controller()->setFullscreenMode(attacker, std::nullopt, FSMODE_FULLSCREEN);
        Expanse::g_canvas.pause();
        Expanse::g_canvas.resume();

        Event::bus()->m_events.window.fullscreen.listen([](PHLWINDOW window) { Expanse::g_canvas.onFullscreen(window); });
        Desktop::focusState()->m_focusCount = 0;
        Desktop::windowState()->m_raises    = 0;
        const CBox USER_BOX                 = user->m_target->position();
        xdgFullscreen(attacker, false);
        drain(1200);

        SWorld here{monitor, workspace, user, attacker, USER_BOX};
        expectUntouched(here, "focus stayed with the user");
        return g_failures == 0 ? 0 : 1;
    }

    // A user toggle has already armed the return glide. A client exit before
    // it fires must not send that glide to the client.
    int client_does_not_redirect_user_glide() {
        const auto HERE = world(true);
        userToggle(FSMODE_FULLSCREEN);
        userToggle(FSMODE_FULLSCREEN);
        xdgFullscreen(HERE.attacker, true);
        xdgFullscreen(HERE.attacker, false);
        drain(1200);
        expect(Desktop::focusState()->window().get() == HERE.user.get(), "the glide landed on the user");
        expect(HERE.user->m_target->position().x > HERE.userBox.x + 100, "the view moved to the user's window");
        return g_failures == 0 ? 0 : 1;
    }

    // Once the user's glide is on screen, a client toggle must not be queued
    // behind it.
    int client_during_glide_is_dropped() {
        const auto HERE = world(true);
        userToggle(FSMODE_FULLSCREEN);
        userToggle(FSMODE_FULLSCREEN);
        drain(500);
        xdgFullscreen(HERE.attacker, true);
        xdgFullscreen(HERE.attacker, false);
        drain(900);
        expect(Desktop::focusState()->window().get() == HERE.user.get(), "focus stayed with the window the user toggled");
        return g_failures == 0 ? 0 : 1;
    }

    int repeating_client_toggle() {
        const auto HERE = world(true);
        clientFullscreenPair(HERE, xdgFullscreen);
        const int AFTER_FIRST = g_failures;
        clientFullscreenPair(HERE, xdgFullscreen);
        expect(g_failures == AFTER_FIRST, "the second toggle was also ignored");
        return g_failures == 0 ? 0 : 1;
    }

    // The legitimate return: the focused window, toggled by the fullscreen
    // dispatcher, still gets the view.
    int user_keybind_still_glides() {
        const auto HERE = world(true);
        userToggle(FSMODE_FULLSCREEN);
        userToggle(FSMODE_FULLSCREEN);
        drain(1200);
        expect(Desktop::focusState()->window().get() == HERE.user.get(), "focus stayed with the user");
        expect(HERE.user->m_target->position().x > HERE.userBox.x + 100, "the user's window was centred");
        expect(Desktop::focusState()->m_focusCount > 0, "the glide gave the window the keyboard");
        return g_failures == 0 ? 0 : 1;
    }

    int non_expanse_workspace() {
        const auto HERE = world(false);
        clientFullscreenPair(HERE, xdgFullscreen);
        return g_failures == 0 ? 0 : 1;
    }

    // Omarchy 4's default windows.lua sets suppress_event maximize on every
    // window. Hyprland then never applies the client maximize request.
    int omarchy_suppressed_maximize() {
        const auto HERE = world(true);
        HERE.attacker->m_suppressedEvents |= SUPPRESS_MAXIMIZE;
        xdgMaximized(HERE.attacker, true);
        xdgMaximized(HERE.attacker, false);
        drain(1200);
        expectUntouched(HERE, "focus stayed with the user");
        expect(!Fullscreen::controller()->isFullscreen(HERE.attacker), "maximize was not applied");
        return g_failures == 0 ? 0 : 1;
    }

    int unmapped_request() {
        const auto HERE = world(true);
        HERE.attacker->m_isMapped = false;
        xdgFullscreen(HERE.attacker, true);
        xdgFullscreen(HERE.attacker, false);
        HERE.attacker->m_isMapped = true;
        drain(1200);
        expectUntouched(HERE, "focus stayed with the user");
        return g_failures == 0 ? 0 : 1;
    }

    int dragged_request() {
        const auto HERE = world(true);
        g_layoutManager->dragController()->m_target = HERE.attacker->m_target;
        xdgFullscreen(HERE.attacker, true);
        xdgFullscreen(HERE.attacker, false);
        g_layoutManager->dragController()->m_target.reset();
        drain(1200);
        expectUntouched(HERE, "focus stayed with the user");
        return g_failures == 0 ? 0 : 1;
    }

    struct SCase {
        const char* name;
        int (*fn)();
    };

    const SCase CASES[] = {
        {"unfocused_xdg_fullscreen", unfocused_xdg_fullscreen},
        {"unfocused_xdg_maximize", unfocused_xdg_maximize},
        {"unfocused_x11_fullscreen", unfocused_x11_fullscreen},
        {"unfocused_x11_maximize", unfocused_x11_maximize},
        {"unfocused_foreign_fullscreen", unfocused_foreign_fullscreen},
        {"unfocused_foreign_maximize", unfocused_foreign_maximize},
        {"resumed_client_exit", resumed_client_exit},
        {"client_does_not_redirect_user_glide", client_does_not_redirect_user_glide},
        {"client_during_glide_is_dropped", client_during_glide_is_dropped},
        {"repeating_client_toggle", repeating_client_toggle},
        {"user_keybind_still_glides", user_keybind_still_glides},
        {"non_expanse_workspace", non_expanse_workspace},
        {"omarchy_suppressed_maximize", omarchy_suppressed_maximize},
        {"unmapped_request", unmapped_request},
        {"dragged_request", dragged_request},
    };

} // namespace

int main(int argc, char** argv) {
    // Store reads and writes $XDG_STATE_HOME/expanse. Keep that off the real
    // home directory; pause() saves, and a missing file loads as nothing.
    setenv("XDG_STATE_HOME", "/tmp/expanse-fullscreen-focus-test", 1);

    if (argc > 1) {
        for (const auto& test : CASES) {
            if (std::strcmp(argv[1], test.name) == 0) {
                const int CODE = test.fn();
                if (CODE != 0)
                    std::printf("FAILED %s (%d)\n", test.name, g_failures);
                return CODE;
            }
        }
        std::printf("unknown test %s\n", argv[1]);
        return 2;
    }

    int failed = 0;
    for (const auto& test : CASES) {
        const pid_t PID = fork();
        if (PID < 0) {
            std::printf("FAIL %s: could not fork\n", test.name);
            ++failed;
            continue;
        }
        if (PID == 0) {
            char arg0[] = "fullscreen_focus_test";
            char* args[] = {arg0, const_cast<char*>(test.name), nullptr};
            execv(argv[0], args);
            _exit(127);
        }
        int status = 0;
        waitpid(PID, &status, 0);
        if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
            std::printf("PASS %s\n", test.name);
        else {
            std::printf("FAIL %s\n", test.name);
            ++failed;
        }
    }
    std::printf("%d failed\n", failed);
    return failed == 0 ? 0 : 1;
}
