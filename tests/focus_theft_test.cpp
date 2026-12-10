// Focus stolen by a window mapped while the canvas overview is up.
// These tests fail while that behavior is present and pass once leaving the
// overview without picking a window focuses the window that had the keyboard
// when the overview opened, and a map during the overview does not keep focus.
//
// The compositor steps are the ones Hyprland 0.56.2 (efb509937800) runs, cited
// at compositorMapsWindow and deliverKey. Everything between those calls and
// the focus decision is Expanse's own Canvas code.

#include "Canvas.hpp"

#include <hyprland/src/desktop/state/FocusState.hpp>

#include <linux/input-event-codes.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

using namespace Expanse;

static int g_failures = 0;

static PHLMONITOR  g_monitor;
static PHLWORKSPACE g_workspace;

static void fail(const std::string& name, const std::string& detail) {
    ++g_failures;
    std::printf("FAIL %s: %s\n", name.c_str(), detail.c_str());
}

static void pass(const std::string& name) {
    std::printf("PASS %s\n", name.c_str());
}

static bool stateIs(const char* state) {
    return g_canvas.stateJson().find(std::string("\"state\":\"") + state + "\"") != std::string::npos;
}

static bool pump(const char* state) {
    for (int i = 0; i < 40; ++i) {
        g_canvas.onPreRender(g_monitor);
        flushLaters();
        if (stateIs(state))
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
}

static void resetDesktop() {
    Desktop::windowState()->m_windows.clear();
    State::workspaceState()->m_workspaces.clear();
    State::monitorState()->m_monitors.clear();
    g_monitor  = makeShared<Monitor::CMonitor>();
    g_workspace = makeShared<CWorkspace>();
    g_monitor->m_position = {0, 0};
    g_monitor->m_size     = {1920, 1080};
    g_monitor->m_name     = "DP-1";
    g_monitor->m_enabled  = true;
    g_monitor->m_activeWorkspace = g_workspace;
    g_workspace->m_name          = "1";
    g_workspace->m_id            = 1;
    g_workspace->expanse         = true;
    g_workspace->m_monitor       = g_monitor;
    State::monitorState()->m_monitors.push_back(g_monitor);
    State::workspaceState()->m_workspaces.emplace_back(g_workspace);
    Desktop::focusState()->m_monitor = g_monitor;
    Desktop::focusState()->m_window.reset();
    g_pSeatManager->keyboardClient = 0;
    g_pInputManager->mods          = 0;
    g_pInputManager->mouse         = {200, 200};
    g_pInputManager->heldButtons   = false;
}

static PHLWINDOW makeWindow(const std::string& klass, int client, Hyprutils::Math::CBox box) {
    auto window            = makeShared<Desktop::View::CWindow>();
    auto target            = makeShared<Layout::CWindowTarget>();
    target->box            = box;
    target->floating_      = true;
    target->m_window       = window;
    window->m_target       = target;
    window->m_isMapped     = true;
    window->m_isFloating   = true;
    window->m_class        = klass;
    window->m_initialClass = klass;
    window->m_title        = klass;
    window->m_initialTitle = klass;
    window->m_workspace    = g_workspace;
    window->m_monitor      = g_monitor;
    window->clientId       = client;
    window->m_pid          = client;
    Desktop::windowState()->m_windows.push_back(window);
    return window;
}

// CWindow::mapWindow in Hyprland 0.56.2 src/desktop/view/Window.cpp.
// m_isMapped is set at line 2076. The default toplevel (noFocus rule default
// false, WindowRuleApplicator.hpp:103; m_noInitialFocus default false,
// Window.hpp:187; not override-redirect; not a silent workspace or monitor
// rule; no forced focus; input not constrained; no keyboard-interactive layer
// shell, lines 2426-2429) takes focus at lines 2444-2458. openLate is then
// emitted unconditionally at line 2555, and main.cpp:459 calls onWindowOpen.
// fullWindowFocus emits window.active (FocusState.cpp:212) which main.cpp:458
// delivers to onFocus before openLate.
static void compositorMapsWindow(PHLWINDOW window) {
    window->m_isMapped = true;
    const bool LAYER_GRABS_KEYBOARD = false;
    const bool WORKSPACE_SILENT     = false;
    const bool MONITOR_SILENT       = false;
    const bool FORCE_ELSEWHERE      = false;
    const bool CONSTRAINED          = g_pInputManager->isConstrained();
    const bool HELD_BUTTONS         = g_pInputManager->hasHeldButtons();
    if (LAYER_GRABS_KEYBOARD)
        window->m_noInitialFocus = true;

    const bool TAKE_FOCUS = !window->m_ruleApplicator->noFocus().valueOrDefault() && !window->m_noInitialFocus &&
        (!window->isX11OverrideRedirect() || window->m_x11WantsFocus) && !WORKSPACE_SILENT && !MONITOR_SILENT && !FORCE_ELSEWHERE && !CONSTRAINED &&
        !(window->isX11OverrideRedirect() && HELD_BUTTONS);
    if (TAKE_FOCUS)
        Desktop::focusState()->fullWindowFocus(window, Desktop::FOCUS_REASON_NEW_WINDOW);
    g_canvas.onWindowOpen(window);
    flushLaters();
}

// CInputManager::onKeyboardKey (InputManager.cpp:1619). The plugin's listener
// runs first (line 1630). A cancelled event returns at line 1632 and is never
// sent. Otherwise, with no matching keybind, CKeybindManager::handleKeybinds
// sets passEvent (KeybindManager.cpp:842) and onKeyEvent returns true
// (line 443), so the key is sent (InputManager.cpp:1678).
// CSeatManager::sendKeyboardKey (SeatManager.cpp:255) delivers it only to the
// client that owns the keyboard focus resource, which rawSurfaceFocus set to
// the focused window's surface (FocusState.cpp:250-252).
struct SDelivery {
    bool cancelled = false;
    int  client    = -1;
};

static SDelivery deliverKey(uint32_t keycode, uint32_t mods) {
    g_pInputManager->mods = mods;
    const bool CANCELLED = g_canvas.onKey(keycode, true);
    if (CANCELLED)
        return {true, -1};
    const bool KEYBIND_FOUND = false;
    const bool PASS_EVENT    = !KEYBIND_FOUND;
    if (!PASS_EVENT)
        return {false, -1};
    return {false, g_pSeatManager->keyboardClient};
}

static bool shownOnScreen(PHLWINDOW window) {
    const Hyprutils::Math::CBox AREA{g_monitor->m_position, g_monitor->m_size};
    const Hyprutils::Math::CBox BOX{window->position(Desktop::View::IGeometric::GEOMETRIC_GOAL), window->size(Desktop::View::IGeometric::GEOMETRIC_GOAL)};
    return !BOX.intersection(AREA).empty();
}

static bool openOverview(const std::string& name) {
    g_canvas.open(g_monitor);
    if (!pump("overview")) {
        fail(name, "overview did not open");
        return false;
    }
    return true;
}

static bool leave(const std::string& name, const std::string& how) {
    if (how == "escape") {
        if (!g_canvas.onKey(KEY_ESC, true)) {
            fail(name, "escape was not taken by the canvas");
            return false;
        }
    } else if (how == "toggle") {
        g_canvas.toggle();
    } else if (how == "right-click") {
        g_pInputManager->mouse = {200, 200};
        if (!g_canvas.onMouseButton(BTN_RIGHT, true)) {
            fail(name, "right click was not taken by the canvas");
            return false;
        }
    } else if (how == "other-monitor") {
        g_pInputManager->mouse = {-40, 20};
        g_canvas.onMouseButton(BTN_LEFT, true);
    } else {
        fail(name, "unknown leave path");
        return false;
    }
    if (!pump("idle")) {
        fail(name, "leaving the overview did not return to idle");
        return false;
    }
    return true;
}

struct SScene {
    PHLWINDOW victim;
    PHLWINDOW attacker;
};

static SScene scene() {
    resetDesktop();
    SScene out;
    out.victim   = makeWindow("editor", 1, {100, 100, 600, 400});
    out.attacker = makeWindow("attacker", 2, {400, 300, 400, 300});
    Desktop::focusState()->fullWindowFocus(out.victim, Desktop::FOCUS_REASON_CLICK);
    return out;
}

static void expectVictim(const std::string& name, PHLWINDOW victim) {
    const auto FOCUSED = Desktop::focusState()->window();
    if (FOCUSED != victim) {
        fail(name, "keyboard focus is " + (FOCUSED ? FOCUSED->m_class : std::string("none")) + ", want editor");
        return;
    }
    if (g_pSeatManager->keyboardClient != victim->clientId) {
        fail(name, "keyboard client is not the editor");
        return;
    }
    pass(name);
}

static void testLeave(const std::string& how) {
    const std::string NAME = "leave via " + how + " restores the window focused when the overview opened";
    auto              here = scene();
    if (!openOverview(NAME))
        return;
    compositorMapsWindow(here.attacker);
    if (!shownOnScreen(here.attacker)) {
        fail(NAME, "mapped window is not on screen, so this is not the focus-keeping branch");
        return;
    }
    if (!leave(NAME, how))
        return;
    expectVictim(NAME, here.victim);
}

static void testModifierDuringOverview() {
    const std::string NAME = "modifier chord during overview is not delivered to the mapped window";
    auto              here = scene();
    if (!openOverview(NAME))
        return;
    compositorMapsWindow(here.attacker);
    const auto KEY = deliverKey(KEY_C, HL_MODIFIER_CTRL);
    if (KEY.cancelled) {
        fail(NAME, "canvas swallowed the modifier chord");
    } else if (KEY.client != here.victim->clientId) {
        fail(NAME, "chord went to client " + std::to_string(KEY.client) + ", want the editor");
    } else
        pass(NAME);
    if (g_canvas.live()) {
        g_canvas.close();
        pump("idle");
    }
}

static void testKeyAfterEscape() {
    const std::string NAME = "keystroke after escape is delivered to the window focused when the overview opened";
    auto              here = scene();
    if (!openOverview(NAME))
        return;
    compositorMapsWindow(here.attacker);
    if (!leave(NAME, "escape"))
        return;
    g_pInputManager->mods = 0;
    const auto KEY = deliverKey(KEY_A, 0);
    if (KEY.cancelled)
        fail(NAME, "canvas swallowed a key after it had closed");
    else if (KEY.client != here.victim->clientId)
        fail(NAME, "key went to client " + std::to_string(KEY.client) + ", want the editor");
    else
        pass(NAME);
}

static void testPickedWindowKeepsFocus() {
    const std::string NAME = "a window the user dives into keeps focus";
    auto              here = scene();
    if (!openOverview(NAME))
        return;
    compositorMapsWindow(here.attacker);
    g_canvas.glideTo(here.attacker, false);
    if (!pump("idle")) {
        fail(NAME, "dive did not finish");
        return;
    }
    const auto FOCUSED = Desktop::focusState()->window();
    if (FOCUSED != here.attacker)
        fail(NAME, "picked window did not keep focus");
    else
        pass(NAME);
}

static void testNoFocusRule() {
    const std::string NAME = "a nofocus window mapped during overview does not take the keyboard";
    auto              here = scene();
    if (!openOverview(NAME))
        return;
    here.attacker->m_ruleApplicator->m_noFocus.value = true;
    compositorMapsWindow(here.attacker);
    if (Desktop::focusState()->window() != here.victim) {
        fail(NAME, "nofocus window took focus while the overview was up");
        if (g_canvas.live()) {
            g_canvas.close();
            pump("idle");
        }
        return;
    }
    if (!leave(NAME, "escape"))
        return;
    expectVictim(NAME, here.victim);
}

int main() {
    setenv("XDG_STATE_HOME", "/tmp/expanse-focus-tests", 1);
    setenv("HOME", "/tmp/expanse-focus-tests-home", 1);

    testLeave("escape");
    testLeave("toggle");
    testLeave("right-click");
    testLeave("other-monitor");
    testModifierDuringOverview();
    testKeyAfterEscape();
    testPickedWindowKeepsFocus();
    testNoFocusRule();

    if (g_failures == 0)
        std::printf("focus theft: all cases pass\n");
    else
        std::printf("focus theft: %d case(s) failed\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
