// The canvas focus command (`hyprctl expanse focus <app>`) must land keyboard
// focus on a window whose app id equals the requested name. A later window
// whose id only contains that name must not take the glide.
//
// These tests call the real command handler and then the real glide. They fail
// while the handler keeps the last substring match.
#include "hyprland_all.hpp"

#include <linux/input-event-codes.h>

#include <cstdio>
#include <string>

// The command handler is file-static. Including the plugin source makes this
// the same translation unit, so the test calls the function Hyprland's
// hyprctl socket dispatches to.
#include "../src/main.cpp"

using namespace Expanse;

static int g_failures = 0;

static void expect(bool ok, const char* name, const std::string& detail) {
    if (ok)
        return;
    ++g_failures;
    std::printf("FAIL %s: %s\n", name, detail.c_str());
}

struct SScene {
    PHLMONITOR   monitor;
    PHLWORKSPACE workspace;
    PHLWINDOW    real;
    PHLWINDOW    attacker;
};

static PHLWINDOW makeWindow(const SScene& scene, const std::string& appClass, const std::string& initialClass, const std::string& title) {
    auto window              = makeShared<Desktop::View::CWindow>();
    window->m_class          = appClass;
    window->m_initialClass   = initialClass;
    window->m_title          = title;
    window->m_isMapped       = true;
    window->m_pinned         = false;
    window->m_hidden         = false;
    window->m_workspace      = scene.workspace;
    window->m_monitor        = scene.monitor;
    // Centred on a 1920x1080 monitor, so the glide's camera origin is the
    // monitor origin and settling the view does not move windows.
    window->m_pos            = {860, 440};
    window->m_size           = {200, 200};
    return window;
}

static SScene scene() {
    SScene scene;
    scene.monitor                        = makeShared<Monitor::CMonitor>();
    scene.monitor->m_position            = {0, 0};
    scene.monitor->m_size                = {1920, 1080};
    scene.workspace                      = makeShared<CWorkspace>();
    scene.workspace->m_name              = "1";
    scene.workspace->m_layoutExpanse     = true;
    scene.workspace->m_monitor           = scene.monitor;
    scene.monitor->m_activeWorkspace     = scene.workspace;
    Desktop::focusState()->m_focusMonitor = scene.monitor;
    return scene;
}

// Bottom to top, which is the order CWindowState::windows() yields: a window
// is appended when it is created, and raising moves it to the back.
static void setWindows(std::vector<PHLWINDOW> windows) {
    Desktop::windowState()->setWindows(std::move(windows));
}

static std::string focusedClass() {
    if (Desktop::g_keyboardFocus.empty() || !Desktop::g_keyboardFocus.back())
        return {};
    return Desktop::g_keyboardFocus.back()->m_class + "/" + Desktop::g_keyboardFocus.back()->m_initialClass;
}

static void finishGlide() {
    // The command arms the glide timer. Firing it runs the real animation-end
    // path, which defers commit() until the event that asked for the glide is over.
    fireArmedTimer();
    drainLaters();
}

static void focusCommand(const std::string& request) {
    Desktop::g_keyboardFocus.clear();
    // What remains after hyprctl's flag prefix is stripped: "expanse focus <app>".
    const std::string REPLY = ctlCommand(FORMAT_NORMAL, request);
    if (REPLY.starts_with("no window")) {
        expect(false, request.c_str(), "command found no window: " + REPLY);
        return;
    }
    finishGlide();
}

static void expectFocused(const char* name, const PHLWINDOW& want) {
    const bool ONE = Desktop::g_keyboardFocus.size() == 1 && Desktop::g_keyboardFocus.back() == want;
    expect(ONE, name, "keyboard focus went to [" + focusedClass() + "], calls=" + std::to_string(Desktop::g_keyboardFocus.size()));
    // Once the glide has landed the canvas is idle, so a plain key is not
    // swallowed and reaches the window that was just focused.
    expect(!g_canvas.onKey(KEY_A, true), name, "the canvas swallowed the key that should reach the focused window");
}

static void laterSubstringClassLosesToExact() {
    const auto SCENE = scene();
    auto       real  = makeWindow(SCENE, "firefox", "firefox", "real");
    auto       later = makeWindow(SCENE, "notfirefox", "notfirefox", "attacker");
    setWindows({real, later});
    focusCommand("expanse focus firefox");
    expectFocused("a later app id that only contains the name does not take focus", real);
}

static void laterSubstringInitialClassLosesToExact() {
    const auto SCENE = scene();
    auto       real  = makeWindow(SCENE, "firefox", "firefox", "real");
    // The current class does not contain the name. The initial class does.
    auto       later = makeWindow(SCENE, "notes", "notfirefox", "attacker");
    setWindows({real, later});
    focusCommand("expanse focus firefox");
    expectFocused("a later initial app id that only contains the name does not take focus", real);
}

static void laterSubstringClassWhenInitialDoesNot() {
    const auto SCENE = scene();
    auto       real  = makeWindow(SCENE, "firefox", "firefox", "real");
    auto       later = makeWindow(SCENE, "firefox-notes", "notes", "attacker");
    setWindows({real, later});
    focusCommand("expanse focus firefox");
    expectFocused("a later current app id that only contains the name does not take focus", real);
}

static void newestExactBeatsAnOlderExactAndALaterSubstring() {
    const auto SCENE = scene();
    auto       older = makeWindow(SCENE, "firefox", "firefox", "older");
    auto       newer = makeWindow(SCENE, "firefox", "firefox", "newer");
    auto       later = makeWindow(SCENE, "notfirefox", "notfirefox", "attacker");
    setWindows({older, newer, later});
    focusCommand("expanse focus firefox");
    expectFocused("the newest exact app id stays focused when a later substring follows it", newer);
}

static void embeddedSubstringDoesNotBeatExact() {
    const auto SCENE = scene();
    auto       real  = makeWindow(SCENE, "firefox", "firefox", "real");
    auto       later = makeWindow(SCENE, "org.attacker.firefox.helper", "org.attacker.firefox.helper", "attacker");
    setWindows({real, later});
    focusCommand("expanse focus firefox");
    expectFocused("an app id with the name embedded in a longer id does not take focus", real);
}

static void addressSelectsThatWindow() {
    const auto SCENE = scene();
    auto       real  = makeWindow(SCENE, "firefox", "firefox", "real");
    auto       later = makeWindow(SCENE, "notfirefox", "notfirefox", "attacker");
    setWindows({real, later});
    const auto ADDRESS = std::format("expanse focus address:0x{:x}", reinterpret_cast<uintptr_t>(real.get()));
    focusCommand(ADDRESS);
    expectFocused("an address focuses that window", real);
}

int main() {
    g_pCompositor                 = makeUnique<CCompositor>();
    g_pCompositor->m_wlEventLoop  = reinterpret_cast<wl_event_loop*>(0x1);
    g_pHyprRenderer               = makeUnique<::Render::IHyprRenderer>();
    g_pEventLoopManager           = makeUnique<CEventLoopManager>();
    g_pInputManager               = makeUnique<CInputManager>();
    g_layoutManager               = makeUnique<Layout::CLayoutManager>();

    laterSubstringClassLosesToExact();
    laterSubstringInitialClassLosesToExact();
    laterSubstringClassWhenInitialDoesNot();
    newestExactBeatsAnOlderExactAndALaterSubstring();
    embeddedSubstringDoesNotBeatExact();
    addressSelectsThatWindow();

    if (g_failures == 0)
        std::printf("focus redirect: all cases pass\n");
    else
        std::printf("focus redirect: %d failed\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
