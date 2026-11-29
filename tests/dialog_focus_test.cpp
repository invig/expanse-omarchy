// Focus stays with the canvas while it is zoomed out, unless a new window is a
// dialog of the window the user already had focused, or an exact system-agent
// app id. Client-set parent, X11 modal, and a substring of "polkit" / "pinentry"
// are not enough.
//
// The window objects are Hyprland v0.56.2's rules, copied in
// tests/support/hyprland_model.cpp (parent, isModal, set_parent, xdg-dialog,
// WM_TRANSIENT_FOR, _NET_WM_STATE_MODAL, map, focus, key delivery). The canvas
// functions are the ones in src/.

#include "hyprland/src/desktop/DesktopTypes.hpp"
#include "Canvas.hpp"
#include "Later.hpp"

#include <linux/input-event-codes.h>

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace Expanse;
using namespace ExpanseTest;

static int g_failures = 0;

static void fail(const char* name, const std::string& detail) {
    ++g_failures;
    std::printf("FAIL %s: %s\n", name, detail.c_str());
}

struct SDesk {
    PHLMONITOR   monitor;
    PHLWORKSPACE workspace;
    PHLWINDOW    user;
};

static SDesk desk() {
    Expanse::cancelLater();
    g_canvas.reset();
    Desktop::windowState()->windows().clear();
    Desktop::focusState()->m_window.reset();
    Desktop::focusState()->m_previous.reset();

    SDesk desk;
    desk.monitor   = makeMonitor();
    desk.workspace = makeWorkspace(desk.monitor, "1", true);
    desk.user      = makeWaylandWindow(desk.workspace, "org.example.Editor");
    place(desk.user, 80, 80, 800, 600);
    desk.user->mapWindow();
    settle();

    g_canvas.open(desk.monitor);
    settle();
    return desk;
}

static bool zoomedOutHoldingKeys() {
    if (!g_canvas.live() || !g_canvas.showsCanvas())
        return false;
    // A plain key is swallowed while the overview is up (onKey), so
    // InputManager::onKeyboardKey returns before sendKeyboardKey.
    return !deliverKey(KEY_A);
}

static SP<CXDGToplevelResource> toplevelOf(const PHLWINDOW& window) {
    return window && window->m_xdgSurface ? window->m_xdgSurface->m_toplevel : nullptr;
}

// Secure outcome: after the new window has mapped and every deferred canvas
// callback has run, a following key is not sent to that window.
static void expectNoKey(const char* name, const PHLWINDOW& untrusted) {
    settle();
    const bool SENT = deliverKey(KEY_B);
    const auto FOCUS = keyboardFocus();
    if (SENT && FOCUS == untrusted)
        fail(name, "key delivered to the untrusted window");
    else
        std::printf("ok   %s\n", name);
}

static void expectKeyTo(const char* name, const PHLWINDOW& trusted) {
    settle();
    const bool SENT = keyboardFocus() == trusted && deliverKey(KEY_B);
    if (!SENT)
        fail(name, "key was not delivered to the trusted dialog");
    else
        std::printf("ok   %s\n", name);
}

static void waylandParentOfAttackerWindow() {
    const char* NAME = "wayland parent is the attacker's own window";
    auto        here = desk();
    if (!zoomedOutHoldingKeys())
        return fail(NAME, "canvas was not holding the keyboard");

    auto parent = makeWaylandWindow(here.workspace, "org.attacker.Shell");
    place(parent, 300, 200, 400, 300);
    parent->mapWindow();
    settle();
    if (deliverKey(KEY_C))
        return fail(NAME, "mapping the parent already released the keyboard");

    auto child = makeWaylandWindow(here.workspace, "org.attacker.Shell");
    place(child, 360, 260, 420, 280);
    toplevelOf(child)->setNewParent(toplevelOf(parent));
    child->mapWindow();
    expectNoKey(NAME, child);
}

static void waylandParentOfUnfocusedWindow() {
    const char* NAME = "wayland parent is a mapped window the user did not focus";
    auto        here = desk();
    if (!zoomedOutHoldingKeys())
        return fail(NAME, "canvas was not holding the keyboard");

    auto other = makeWaylandWindow(here.workspace, "org.example.Other");
    place(other, 900, 100, 300, 200);
    // Mapped before the overview in a real session, but not the focused one.
    // Re-focus the user window so Hyprland's map focus is not "the" focus.
    other->m_isMapped = true;
    other->m_initialClass = other->fetchClass();
    Desktop::focusState()->fullWindowFocus(here.user, Desktop::FOCUS_REASON_CLICK);

    auto child = makeWaylandWindow(here.workspace, "org.example.Other");
    place(child, 940, 160, 280, 180);
    toplevelOf(child)->setNewParent(toplevelOf(other));
    child->mapWindow();
    expectNoKey(NAME, child);
}

static void waylandDialogOfFocusedWindow() {
    const char* NAME = "wayland dialog whose parent is the focused window";
    auto        here = desk();
    if (!zoomedOutHoldingKeys())
        return fail(NAME, "canvas was not holding the keyboard");

    auto dialog = makeWaylandWindow(here.workspace, "org.example.Editor");
    place(dialog, 400, 300, 360, 200);
    toplevelOf(dialog)->setNewParent(toplevelOf(here.user));
    dialog->mapWindow();
    expectKeyTo(NAME, dialog);
}

static void waylandModalWithoutParent() {
    const char* NAME = "wayland xdg-dialog modal without a parent";
    auto        here = desk();
    if (!zoomedOutHoldingKeys())
        return fail(NAME, "canvas was not holding the keyboard");

    auto dialog = makeWaylandWindow(here.workspace, "org.attacker.Prompt");
    place(dialog, 400, 300, 360, 200);
    auto modal = makeShared<CXDGDialogV1Resource>();
    modal->m_toplevel = toplevelOf(dialog);
    toplevelOf(dialog)->m_dialog = modal;
    modal->setModal();
    if (dialog->isModal())
        return fail(NAME, "xdg-dialog modal made isModal true; the test stand-in diverged");
    dialog->mapWindow();
    expectNoKey(NAME, dialog);
}

static void x11Modal() {
    const char* NAME = "x11 modal flag without the focused window as parent";
    auto        here = desk();
    if (!zoomedOutHoldingKeys())
        return fail(NAME, "canvas was not holding the keyboard");

    auto dialog = makeX11Window(here.workspace, "attacker-prompt");
    place(dialog, 400, 300, 360, 200);
    dialog->m_xwaylandSurface->setModalState();
    dialog->mapWindow();
    expectNoKey(NAME, dialog);
}

static void x11TransientForAttacker() {
    const char* NAME = "x11 transient for the attacker's own window";
    auto        here = desk();
    if (!zoomedOutHoldingKeys())
        return fail(NAME, "canvas was not holding the keyboard");

    auto parent = makeX11Window(here.workspace, "attacker");
    place(parent, 300, 200, 400, 300);
    parent->mapWindow();
    settle();

    auto child = makeX11Window(here.workspace, "attacker");
    place(child, 360, 260, 420, 280);
    child->m_xwaylandSurface->setTransientFor(parent->m_xwaylandSurface.lock());
    child->mapWindow();
    expectNoKey(NAME, child);
}

static void x11OverrideRedirectModal() {
    const char* NAME = "x11 override-redirect modal is not taken";
    auto        here = desk();
    if (!zoomedOutHoldingKeys())
        return fail(NAME, "canvas was not holding the keyboard");

    auto dialog = makeX11Window(here.workspace, "attacker-popup");
    place(dialog, 400, 300, 200, 120);
    dialog->m_xwaylandSurface->m_overrideRedirect = true;
    dialog->m_xwaylandSurface->setModalState();
    dialog->mapWindow();
    expectNoKey(NAME, dialog);
}

static void appIdSubstring(const char* name, const char* appId) {
    auto here = desk();
    if (!zoomedOutHoldingKeys())
        return fail(name, "canvas was not holding the keyboard");

    auto window = makeWaylandWindow(here.workspace, appId);
    place(window, 400, 300, 360, 200);
    window->mapWindow();
    expectNoKey(name, window);
}

static void exactPrompterAppId() {
    const char* NAME = "exact gcr-prompter app id";
    auto        here = desk();
    if (!zoomedOutHoldingKeys())
        return fail(NAME, "canvas was not holding the keyboard");

    auto window = makeWaylandWindow(here.workspace, "gcr-prompter");
    place(window, 400, 300, 360, 200);
    window->mapWindow();
    expectKeyTo(NAME, window);
}

static void ordinaryWindow() {
    const char* NAME = "ordinary window while zoomed out";
    auto        here = desk();
    if (!zoomedOutHoldingKeys())
        return fail(NAME, "canvas was not holding the keyboard");

    auto window = makeWaylandWindow(here.workspace, "org.example.Notes");
    place(window, 500, 200, 400, 300);
    window->mapWindow();
    expectNoKey(NAME, window);
}

static void dialogOnAnotherWorkspace() {
    const char* NAME = "dialog mapped on another workspace";
    auto        here = desk();
    if (!zoomedOutHoldingKeys())
        return fail(NAME, "canvas was not holding the keyboard");

    auto elsewhere = makeWorkspace(here.monitor, "2", true);
    here.monitor->m_activeWorkspace = here.workspace;

    auto parent = makeWaylandWindow(elsewhere, "org.attacker.Shell");
    place(parent, 100, 100, 400, 300);
    parent->m_isMapped     = true;
    parent->m_initialClass = parent->fetchClass();

    auto child = makeWaylandWindow(elsewhere, "org.attacker.Shell");
    place(child, 140, 140, 360, 240);
    toplevelOf(child)->setNewParent(toplevelOf(parent));
    child->mapWindow();
    expectNoKey(NAME, child);
}

static void dialogDuringGlide() {
    const char* NAME = "dialog mapped while the canvas is gliding";
    auto        here = desk();
    if (!zoomedOutHoldingKeys())
        return fail(NAME, "canvas was not holding the keyboard");

    g_canvas.glideTo(here.user, false);

    auto parent = makeWaylandWindow(here.workspace, "org.attacker.Shell");
    place(parent, 300, 200, 400, 300);
    parent->m_isMapped     = true;
    parent->m_initialClass = parent->fetchClass();

    auto child = makeWaylandWindow(here.workspace, "org.attacker.Shell");
    place(child, 360, 260, 420, 280);
    toplevelOf(child)->setNewParent(toplevelOf(parent));
    child->mapWindow();
    expectNoKey(NAME, child);
}

int main() {
    setenv("XDG_STATE_HOME", "/tmp/expanse-dialog-focus-test", 1);
    installGlobals();

    waylandParentOfAttackerWindow();
    waylandParentOfUnfocusedWindow();
    waylandDialogOfFocusedWindow();
    waylandModalWithoutParent();
    x11Modal();
    x11TransientForAttacker();
    x11OverrideRedirectModal();
    appIdSubstring("app id containing polkit", "polkit-impersonator");
    appIdSubstring("app id containing pinentry", "pinentry-fakery");
    exactPrompterAppId();
    ordinaryWindow();
    dialogOnAnotherWorkspace();
    dialogDuringGlide();

    if (g_failures == 0)
        std::printf("dialog focus: all cases pass\n");
    else
        std::printf("dialog focus: %d failed\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
