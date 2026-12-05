// Pen input while the canvas is zoomed out.
//
// These tests fail while a tablet tip, button, axis, or proximity is still
// delivered to the client under the pen's real position. They pass once those
// events are cancelled the same way a mouse event is: swallowed while the
// canvas is live, on its monitor, and not on a pinned window, and delivered
// otherwise. The point that decides this is the screen position Hyprland's
// warpAbsolute would give the tablet's absolute coordinate (screenForTabletAbsolute
// here), not wherever the pointer already was. A button event has no coordinate
// of its own, so it follows the latest tip, axis, or proximity.
//
// The listeners are the ones src/main.cpp registers (compiled in, not copied).
// The dispatch is Hyprland 0.56.2's tablet path, in tests/tablet_harness.hpp.
// A mouse-move cancel does not stop that path: refocus returns before it
// changes focus, then the tip is still sent to the surface that already has
// pointer focus.
//
// Left untested: tablet pads (Hyprland sends pad buttons with no cancellable
// event), tablets bound to one output (the cancel sits in front of that
// mapping), and touch (a cancelled mouse move clears the window a touch-down
// would use, so the touch is not delivered).

#include "tablet_harness.hpp"

#include "tablet_listeners_gen.inc"

#include <cstdio>
#include <string>

using namespace Expanse;

static int failures = 0;

static std::string dumpProtocol() {
    std::string out;
    for (const auto& delivery : g_seat.protocol) {
        if (!out.empty())
            out += ", ";
        out += delivery.window + ":" + delivery.event;
    }
    return out.empty() ? "(none)" : out;
}

static void expect(const char* name, bool ok, const std::string& detail) {
    if (ok) {
        std::printf("PASS %s\n", name);
        return;
    }
    ++failures;
    std::printf("FAIL %s: %s\n", name, detail.c_str());
}

static bool hasDelivery(const std::string& window, const std::string& event) {
    for (const auto& delivery : g_seat.protocol)
        if (delivery.window == window && delivery.event == event)
            return true;
    return false;
}

static void monitor1920() {
    State::monitorState()->m_monitors.clear();
    State::monitorState()->m_monitors.push_back(std::make_shared<Monitor>(Monitor{{0, 0}, {1920, 1080}, true}));
}

// Camera from CCanvas::toScreen / screenBox: drawn = monitor + (real - origin) * scale.
static CBox drawn(CBox real, Vector2D origin, double scale) {
    const Vector2D pos = (real.pos() - origin) * scale;
    return {pos.x, pos.y, real.w * scale, real.h * scale};
}

static void testModelCancelStopsDelivery() {
    const char* name = "a cancelled tablet tip is not delivered";
    g_seat.reset();
    monitor1920();
    Win* cover           = g_seat.add("cover", {0, 0, 1920, 1080});
    g_seat.pointer       = {960, 540};
    g_seat.pointerFocus  = cover;
    g_seat.keyboardFocus = cover;
    auto listener = CEventBus::bus().m_events.input.tablet.tip.listen([](CTablet::STipEvent, Event::SCallbackInfo& info) { info.cancelled = true; });
    g_seat.onTabletTip(absoluteForScreen({960, 540}), true);
    expect(name, !hasDelivery("cover", "tip-down"), "tip-down reached cover after the event was cancelled: " + dumpProtocol());
    CEventBus::bus().m_events.input.tablet.tip.clear();
    (void)listener;
}

static void testMouseSwallowed() {
    const char* name = "a mouse click is swallowed while the canvas is live";
    g_seat.reset();
    monitor1920();
    Win* cover          = g_seat.add("cover", {0, 0, 1920, 1080});
    g_seat.pointer      = {10, 10};
    g_seat.pointerFocus = cover;
    g_canvas.liveFlag   = true;
    g_seat.onMouseButton(0x110, true);
    expect(name, !hasDelivery("cover", "mouse-button"), "mouse-button reached cover: " + dumpProtocol());
}

static void testAimedPenReachesCover() {
    const char* name = "a pen aimed at a drawn window is not delivered to the covering window";
    g_seat.reset();
    monitor1920();
    // The covering window's real rectangle is the screen. The window the person
    // is aiming at lives off to the side and is drawn on screen only because
    // the camera is zoomed out.
    Win* cover = g_seat.add("cover", {0, 0, 1920, 1080});
    Win* aimed = g_seat.add("aimed", {4000, 200, 500, 400});
    const Vector2D origin{0, 0};
    const double   scale = 0.25;
    const CBox     picture = drawn(aimed->real, origin, scale);
    const Vector2D pen{1040, 80};
    if (!picture.containsPoint(pen) || !cover->real.containsPoint(pen) || aimed->real.containsPoint(pen)) {
        expect(name, false, "the fixture does not put the pen on the drawn window and inside the covering window");
        return;
    }
    g_seat.pointer        = {10, 10};
    g_seat.pointerFocus   = cover;
    g_seat.keyboardFocus  = cover;
    g_canvas.liveFlag     = true;
    const Vector2D absolute = absoluteForScreen(pen);
    g_seat.onTabletProximity(absolute, true);
    g_seat.onTabletAxis(absolute, true, 0.5);
    g_seat.onTabletTip(absolute, true);
    g_seat.onTabletButton(0x14b, true);
    const bool leaked = !g_seat.protocol.empty();
    expect(name, !leaked, "protocol events while zoomed out: " + dumpProtocol());
}

static void testTipAfterEarlierProximity() {
    const char* name = "a tip after proximity at 100% is not delivered once zoomed out";
    g_seat.reset();
    monitor1920();
    Win* cover         = g_seat.add("cover", {0, 0, 1920, 1080});
    g_seat.pointer     = {10, 10};
    g_seat.pointerFocus = cover;
    g_canvas.liveFlag  = false;
    const Vector2D absolute = absoluteForScreen({1040, 80});
    g_seat.onTabletProximity(absolute, true);
    g_seat.protocol.clear();
    g_canvas.liveFlag = true;
    g_seat.onTabletTip(absolute, true);
    g_seat.onTabletAxis(absolute, true, 0.4);
    g_seat.onTabletButton(0x14b, true);
    expect(name, g_seat.protocol.empty(), "protocol events after zooming out: " + dumpProtocol());
}

static void testRelativeTip() {
    const char* name = "a relative pen tip is not delivered while zoomed out";
    g_seat.reset();
    monitor1920();
    Win* cover            = g_seat.add("cover", {0, 0, 1920, 1080});
    g_seat.pointer        = {10, 10};
    g_seat.pointerFocus   = cover;
    g_seat.tablet->m_relativeInput = true;
    g_canvas.liveFlag     = true;
    g_seat.onTabletProximity({0, 0}, true);
    g_seat.onTabletTip({0, 0}, true);
    expect(name, g_seat.protocol.empty(), "protocol events from a relative pen: " + dumpProtocol());
}

static void testPinnedReceivesPen() {
    const char* name = "a pen on a pinned window is delivered while the canvas is live";
    g_seat.reset();
    monitor1920();
    g_seat.add("cover", {0, 0, 1920, 1080});
    Win* pinned           = g_seat.add("pinned", {100, 100, 220, 160}, true);
    const Vector2D pen{150, 140};
    g_seat.pointer        = pen;
    g_seat.pointerFocus   = pinned;
    g_canvas.liveFlag     = true;
    const Vector2D absolute = absoluteForScreen(pen);
    g_seat.onTabletProximity(absolute, true);
    g_seat.onTabletAxis(absolute, true, 0.2);
    g_seat.onTabletTip(absolute, true);
    g_seat.onTabletButton(0x14b, true);
    expect(name, hasDelivery("pinned", "tip-down") && hasDelivery("pinned", "button-down"), "pinned window did not receive the pen: " + dumpProtocol());
}

static void testStalePointerDoesNotSteal() {
    const char* name = "a pen on the canvas is not delivered to the pinned window under the old pointer";
    g_seat.reset();
    monitor1920();
    g_seat.add("cover", {0, 0, 1920, 1080});
    Win* aimed  = g_seat.add("aimed", {4000, 200, 500, 400});
    Win* pinned = g_seat.add("pinned", {100, 100, 220, 160}, true);
    const Vector2D pen{1040, 80};
    if (!drawn(aimed->real, {0, 0}, 0.25).containsPoint(pen)) {
        expect(name, false, "the fixture missed the drawn window");
        return;
    }
    // The pointer is still on the pinned window. The pen is on another
    // window's picture. Swallowing must follow the pen, not the old pointer.
    g_seat.pointer       = {150, 140};
    g_seat.pointerFocus  = pinned;
    g_seat.keyboardFocus = pinned;
    g_canvas.liveFlag    = true;
    const Vector2D absolute = absoluteForScreen(pen);
    g_seat.onTabletProximity(absolute, true);
    g_seat.onTabletAxis(absolute, true, 0.5);
    g_seat.onTabletTip(absolute, true);
    g_seat.onTabletButton(0x14b, true);
    const bool stolen = hasDelivery("pinned", "tip-down") || hasDelivery("cover", "tip-down") || hasDelivery("pinned", "proximity-in") ||
        hasDelivery("cover", "proximity-in") || hasDelivery("pinned", "button-down") || hasDelivery("cover", "button-down");
    expect(name, !stolen, "pen input went to a window the person was not aiming at: " + dumpProtocol());
}

static void testNotLiveUsesRealGeometry() {
    const char* name = "at 100% the pen is delivered to the window that really contains it";
    g_seat.reset();
    monitor1920();
    g_seat.add("cover", {0, 0, 400, 400});
    Win* aimed = g_seat.add("aimed", {500, 500, 400, 300});
    g_seat.pointer       = {10, 10};
    g_seat.pointerFocus  = g_seat.hitReal({10, 10});
    g_canvas.liveFlag    = false;
    const Vector2D pen{600, 600};
    g_seat.onTabletProximity(absoluteForScreen(pen), true);
    g_seat.onTabletTip(absoluteForScreen(pen), true);
    const bool ok = hasDelivery("aimed", "tip-down") && g_seat.keyboardFocus == aimed && !hasDelivery("cover", "tip-down");
    expect(name, ok, "tip/focus at 100%: focus=" + std::string(g_seat.keyboardFocus ? g_seat.keyboardFocus->name : "none") + " protocol " + dumpProtocol());
}

int main() {
    testModelCancelStopsDelivery();
    registerPluginListeners();
    testMouseSwallowed();
    testAimedPenReachesCover();
    testTipAfterEarlierProximity();
    testRelativeTip();
    testPinnedReceivesPen();
    testStalePointerDoesNotSteal();
    testNotLiveUsesRealGeometry();

    if (failures == 0)
        std::printf("tablet clickjack: all cases pass\n");
    else
        std::printf("tablet clickjack: %d failed\n", failures);
    return failures == 0 ? 0 : 1;
}
