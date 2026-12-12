// Clicks, scrolls and pinches while the canvas is up must not be taken from a
// top or overlay layer surface. The handlers under test are Expanse's; the
// Hyprland types they call are the stand-in in tests/support/shim, which
// hit-tests layer surfaces the way Hyprland 0.56.2 does.
#include "../src/Canvas.hpp"
#include "../src/Mode.hpp"

#include <linux/input-event-codes.h>
#include <wayland-server-core.h>

#include <cstdio>
#include <string>

using namespace Hyprutils::Math;

static int failures = 0;

static void fail(const char* name, const std::string& detail) {
    ++failures;
    std::printf("FAIL %s: %s\n", name, detail.c_str());
}

static void expect(const char* name, bool ok, const std::string& detail) {
    if (!ok)
        fail(name, detail);
}

// Same rule as the plugin's button, axis and pinch listeners: a true return
// cancels the event before Hyprland delivers it.
static bool delivered(bool swallowed) {
    Event::SCallbackInfo info;
    if (swallowed)
        info.cancelled = true;
    return !info.cancelled;
}

static std::string jsonState() {
    const auto JSON = Expanse::g_canvas.stateJson();
    const auto KEY  = std::string{"\"state\":\""};
    const auto AT   = JSON.find(KEY);
    if (AT == std::string::npos)
        return {};
    const auto END = JSON.find('"', AT + KEY.size());
    return JSON.substr(AT + KEY.size(), END - AT - KEY.size());
}

static double jsonScale() {
    const auto JSON = Expanse::g_canvas.stateJson();
    const auto KEY  = std::string{"\"scale\":"};
    const auto AT   = JSON.find(KEY);
    return AT == std::string::npos ? -1 : std::strtod(JSON.c_str() + AT + KEY.size(), nullptr);
}

static Vector2D jsonOrigin() {
    const auto JSON = Expanse::g_canvas.stateJson();
    const auto KEY  = std::string{"\"origin\":["};
    const auto AT   = JSON.find(KEY);
    if (AT == std::string::npos)
        return {};
    const char* p = JSON.c_str() + AT + KEY.size();
    char*       end = nullptr;
    const double x = std::strtod(p, &end);
    const double y = end && *end == ',' ? std::strtod(end + 1, nullptr) : 0;
    return {x, y};
}

struct SDesk {
    PHLMONITOR                  monitor;
    PHLWORKSPACE                workspace;
    PHLWINDOW                   window;
    SP<CFloatingTarget>         target;
    Desktop::CFocusState*       focus = Desktop::focusState();
};

static void pointAt(const Vector2D& pos) {
    g_pInputManager->m_pointer = pos;
}

static SDesk openDesk() {
    g_pInputManager     = makeUnique<CInputManager>();
    g_pCompositor       = makeUnique<CCompositor>();
    g_pHyprRenderer     = makeUnique<CHyprRenderer>();
    g_pSeatManager      = makeUnique<CSeatManager>();
    g_pEventLoopManager = makeUnique<CEventLoopManager>();
    g_layoutManager     = makeUnique<Layout::CLayoutManager>();

    Expanse::g_canvas.reset();
    Expanse::Mode::add(nullptr);

    SDesk desk;
    desk.monitor   = makeShared<CMonitor>();
    desk.workspace = makeShared<CWorkspace>();
    desk.window    = makeShared<Desktop::View::CWindow>();
    desk.target    = makeShared<CFloatingTarget>(desk.window);

    desk.monitor->m_position = {0, 0};
    desk.monitor->m_size     = {1920, 1080};
    desk.monitor->m_enabled  = true;
    desk.monitor->m_activeWorkspace = desk.workspace;
    desk.workspace->m_name          = "1";
    desk.workspace->m_id            = 1;
    desk.workspace->m_monitor       = desk.monitor;

    auto space = makeShared<Layout::CSpace>();
    auto algo  = makeShared<Layout::CAlgorithm>();
    algo->setTiled(HyprlandAPI::g_tiledFactory());
    algo->setSpace(space);
    space->setAlgorithm(algo);
    space->setWorkspace(desk.workspace);
    space->m_workArea = {desk.monitor->m_position, desk.monitor->m_size};
    desk.workspace->m_space = space;

    desk.window->m_isMapped = true;
    desk.window->m_class = desk.window->m_initialClass = "victim";
    desk.window->m_title = desk.window->m_initialTitle = "Victim";
    desk.window->m_workspace = desk.workspace;
    desk.window->m_monitor   = desk.monitor;
    desk.window->m_target    = desk.target;
    desk.window->setBox({560, 240, 800, 600});
    desk.target->setPositionGlobal(desk.window->geometricBox(Desktop::View::IGeometric::GEOMETRIC_GOAL));

    Desktop::focusState()->setMonitor(desk.monitor);
    Desktop::windowState()->setWindows({desk.window});
    State::monitorState()->setMonitors({desk.monitor});
    State::workspaceState()->setWorkspaces({desk.workspace});

    Expanse::g_canvas.openAt100();
    const Vector2D CENTRE = desk.monitor->m_position + desk.monitor->m_size / 2.0;
    pointAt(CENTRE);
    Expanse::g_canvas.zoomBy(0.5, CENTRE);
    return desk;
}

static PHLLS cover(SDesk& desk, uint32_t layer, const CBox& screenBox, bool acceptsInput) {
    auto resource = makeShared<CWLSurfaceResource>();
    resource->m_self = resource;
    resource->m_current.size = screenBox.size();
    resource->m_current.inputIsInfinite = acceptsInput;
    if (!acceptsInput)
        resource->m_current.input = {};

    auto shell = makeShared<Desktop::View::CLayerShellResource>();
    shell->m_surface = resource;

    auto surface = makeShared<Desktop::View::CLayerSurface>();
    surface->m_self = surface;
    surface->m_mapped = true;
    surface->m_layer = layer;
    surface->m_geometry = screenBox;
    surface->m_layerSurface = shell;

    auto hl = makeShared<Desktop::View::CWLSurface>();
    hl->m_view = surface;
    hl->m_resource = resource;
    resource->m_hlSurface = hl;

    desk.monitor->m_aliveLayers.push_back(surface);
    desk.monitor->m_layerSurfaceLayers[layer].push_back(surface);
    return surface;
}

static void clearLayers(SDesk& desk) {
    for (auto& layer : desk.monitor->m_layerSurfaceLayers)
        layer.clear();
    desk.monitor->m_aliveLayers.clear();
    g_pSeatManager->m_state.pointerFocus.reset();
}

static Vector2D inside(const CBox& box) {
    return {box.x + box.w / 2.0, box.y + box.h / 2.0};
}

static IPointer::SAxisEvent wheel(double delta) {
    IPointer::SAxisEvent event;
    event.source = WL_POINTER_AXIS_SOURCE_WHEEL;
    event.axis   = WL_POINTER_AXIS_VERTICAL_SCROLL;
    event.delta  = delta;
    return event;
}

static void testClickDoesNotClose(const char* name, uint32_t layer) {
    auto desk = openDesk();
    expect(name, jsonState() == "overview", "canvas did not open into the overview");
    const CBox SCREEN = Expanse::g_canvas.screenBox(desk.window);
    const CBox CLOSE  = Expanse::CCanvas::closeButton(SCREEN);
    const auto AT     = inside(CLOSE);
    cover(desk, layer, CLOSE, true);
    // Seat focus stays wherever it was. Overview swallows moves, so Hyprland
    // does not retarget the pointer onto a layer mapped while the canvas is up.
    pointAt(AT);
    const bool MOVE = Expanse::g_canvas.onMouseMove(AT);
    const int  BEFORE = desk.window->m_closeRequests;
    const bool PRESS = Expanse::g_canvas.onMouseButton(BTN_LEFT, true);
    expect(name, delivered(MOVE) && delivered(PRESS), "move or press was cancelled");
    expect(name, desk.window->m_closeRequests == BEFORE, "window received a close request");
    expect(name, jsonState() == "overview", "overview left after the press");
}

static void testClickDoesNotFocusOrDrag(const char* name, uint32_t layer, bool staleFocus) {
    auto desk = openDesk();
    const CBox SCREEN = Expanse::g_canvas.screenBox(desk.window);
    const auto AT     = inside(SCREEN);
    cover(desk, layer, SCREEN, true);
    if (!staleFocus) {
        const auto SURFACE = desk.monitor->m_aliveLayers.back()->m_layerSurface->m_surface;
        g_pSeatManager->setPointerFocus(SURFACE, {});
    }
    pointAt(AT);
    const CBox  BEFORE = desk.window->geometricBox(Desktop::View::IGeometric::GEOMETRIC_GOAL);
    const bool  MOVE   = Expanse::g_canvas.onMouseMove(AT);
    const bool  PRESS  = Expanse::g_canvas.onMouseButton(BTN_LEFT, true);
    pointAt(AT + Vector2D{40, 30});
    const bool DRAG = Expanse::g_canvas.onMouseMove(AT + Vector2D{40, 30});
    const bool RELEASE = Expanse::g_canvas.onMouseButton(BTN_LEFT, false);
    const CBox AFTER   = desk.window->geometricBox(Desktop::View::IGeometric::GEOMETRIC_GOAL);
    expect(name, delivered(MOVE) && delivered(PRESS) && delivered(DRAG) && delivered(RELEASE), "pointer event was cancelled");
    expect(name, AFTER.pos() == BEFORE.pos() && AFTER.size() == BEFORE.size(), "window was moved");
    expect(name, jsonState() == "overview", "click started a glide into the window");
    expect(name, desk.focus->fullFocuses() == 0, "window took keyboard focus");
}

static void testClickDoesNotDive(const char* name, uint32_t layer, bool staleFocus) {
    auto desk = openDesk();
    const CBox SCREEN = Expanse::g_canvas.screenBox(desk.window);
    const auto AT     = inside(SCREEN);
    cover(desk, layer, SCREEN, true);
    if (!staleFocus) {
        const auto SURFACE = desk.monitor->m_aliveLayers.back()->m_layerSurface->m_surface;
        g_pSeatManager->setPointerFocus(SURFACE, {});
    }
    // One compositor loop for every case: the canvas keeps its arrival timer
    // on the loop it first armed, which is what Hyprland does too.
    static wl_event_loop* loop = wl_event_loop_create();
    g_pCompositor->m_wlEventLoop = loop;
    pointAt(AT);
    Expanse::g_canvas.onMouseMove(AT);
    const bool PRESS   = Expanse::g_canvas.onMouseButton(BTN_LEFT, true);
    const bool RELEASE = Expanse::g_canvas.onMouseButton(BTN_LEFT, false);
    expect(name, delivered(PRESS) && delivered(RELEASE), "click was cancelled");
    expect(name, jsonState() == "overview", "click left the overview for the window underneath");
    if (jsonState() != "overview")
        wl_event_loop_dispatch(g_pCompositor->m_wlEventLoop, 1000);
    expect(name, desk.focus->fullFocuses() == 0, "window took keyboard focus");
    expect(name, jsonState() == "overview", "overview ended after the click");
}

static void testScrollAndPinch(const char* name, uint32_t layer) {
    auto desk = openDesk();
    const CBox SCREEN = Expanse::g_canvas.screenBox(desk.window);
    const auto AT     = inside(SCREEN);
    cover(desk, layer, SCREEN, true);
    pointAt(AT);
    const auto ORIGIN = jsonOrigin();
    const auto SCALE  = jsonScale();
    const bool AXIS   = Expanse::g_canvas.onAxis(wheel(15));
    const bool BEGIN  = Expanse::g_canvas.onPinchBegin();
    const bool UPDATE = Expanse::g_canvas.onPinchUpdate(0.8);
    const bool END    = Expanse::g_canvas.onPinchEnd();
    expect(name, delivered(AXIS) && delivered(BEGIN) && delivered(UPDATE) && delivered(END), "scroll or pinch was cancelled");
    expect(name, jsonOrigin() == ORIGIN && jsonScale() == SCALE, "camera moved");
    expect(name, jsonState() == "overview", "overview ended");
}

static void testOtherButtons(const char* name) {
    auto desk = openDesk();
    const auto AT = inside(Expanse::g_canvas.screenBox(desk.window));
    cover(desk, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, Expanse::g_canvas.screenBox(desk.window), true);
    pointAt(AT);
    const bool RIGHT = Expanse::g_canvas.onMouseButton(BTN_RIGHT, true);
    expect(name, delivered(RIGHT) && jsonState() == "overview", "right click left the overview");
    const auto ORIGIN = jsonOrigin();
    const bool MIDDLE = Expanse::g_canvas.onMouseButton(BTN_MIDDLE, true);
    pointAt(AT + Vector2D{80, 0});
    const bool MOVED = Expanse::g_canvas.onMouseMove(AT + Vector2D{80, 0});
    expect(name, delivered(MIDDLE) && delivered(MOVED) && jsonOrigin() == ORIGIN, "middle click panned the canvas");
}

static void testCanvasStillOwnsEmptyDesktop(const char* name) {
    auto desk = openDesk();
    const CBox SCREEN = Expanse::g_canvas.screenBox(desk.window);
    const auto AT     = inside(SCREEN);
    // Wallpaper and a bottom bar sit under the canvas. They are not the surface
    // the user is aiming at while zoomed out.
    cover(desk, ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, {desk.monitor->m_position, desk.monitor->m_size}, true);
    cover(desk, ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM, {0, 1040, 1920, 40}, true);
    pointAt(AT);
    Expanse::g_canvas.onMouseMove(AT);
    const auto ORIGIN = jsonOrigin();
    const bool AXIS   = Expanse::g_canvas.onAxis(wheel(15));
    expect(name, !delivered(AXIS) && jsonOrigin() != ORIGIN, "scroll on the canvas did not pan");
    const bool PRESS   = Expanse::g_canvas.onMouseButton(BTN_LEFT, true);
    const bool RELEASE = Expanse::g_canvas.onMouseButton(BTN_LEFT, false);
    expect(name, !delivered(PRESS) && !delivered(RELEASE), "click on the canvas was not taken");
    expect(name, jsonState() == "gliding", "click did not dive into the window");
}

static void testClickThroughEmptyInput(const char* name) {
    auto desk = openDesk();
    const CBox SCREEN = Expanse::g_canvas.screenBox(desk.window);
    const auto AT     = inside(SCREEN);
    // A layer that does not accept input is not under the pointer, same as
    // Hyprland's hit test. The canvas still owns that click.
    cover(desk, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, SCREEN, false);
    pointAt(AT);
    Expanse::g_canvas.onMouseMove(AT);
    const bool PRESS = Expanse::g_canvas.onMouseButton(BTN_LEFT, true);
    const bool RELEASE = Expanse::g_canvas.onMouseButton(BTN_LEFT, false);
    expect(name, !delivered(PRESS) && !delivered(RELEASE), "click-through layer was treated as a hit");
    expect(name, jsonState() == "gliding", "click did not dive into the window");
}

int main() {
    testClickDoesNotClose("overlay click does not close the window", ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY);
    testClickDoesNotClose("top layer click does not close the window", ZWLR_LAYER_SHELL_V1_LAYER_TOP);
    testClickDoesNotFocusOrDrag("overlay click does not focus or drag", ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, true);
    testClickDoesNotFocusOrDrag("top layer click does not focus or drag when focus is already the layer", ZWLR_LAYER_SHELL_V1_LAYER_TOP, false);
    testClickDoesNotDive("overlay click does not dive into the window", ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, true);
    testClickDoesNotDive("top layer click does not dive when focus is already the layer", ZWLR_LAYER_SHELL_V1_LAYER_TOP, false);
    testScrollAndPinch("overlay scroll and pinch stay with the layer", ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY);
    testScrollAndPinch("top layer scroll and pinch stay with the layer", ZWLR_LAYER_SHELL_V1_LAYER_TOP);
    testOtherButtons("other buttons over an overlay stay with the layer");
    testCanvasStillOwnsEmptyDesktop("canvas still takes clicks over background and bottom layers");
    testClickThroughEmptyInput("overlay with an empty input region is not a hit");

    if (failures == 0)
        std::printf("layer click: all cases pass\n");
    return failures == 0 ? 0 : 1;
}
