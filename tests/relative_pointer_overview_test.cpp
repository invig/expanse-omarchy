// Spec for the canvas overview pointer leak.
//
// Hyprland 0.56.2 (the version this plugin is built for) delivers
// zwp_relative_pointer_v1 motion before a plugin can cancel the pointer-motion
// event, and cancelling that event skips the focus update. These tests drive
// that order, transcribed below, through the plugin's real listener
// (src/main.cpp) and CCanvas input (src/CanvasInput.cpp). They fail while a
// focused client still receives relative deltas for motion the overview swallows.

#include "Canvas.hpp"
#include "HotCorner.hpp"

using Expanse::g_canvas;
using Expanse::g_hotCorner;

#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/managers/SeatManager.hpp>
#include <hyprland/src/managers/input/InputManager.hpp>

#include <wayland-util.h>

#include <cmath>
#include <cstdio>
#include <ranges>
#include <string>
#include <vector>

PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE);

using namespace Hyprutils::Math;

namespace {

    int failures = 0;

    struct SClient {
        std::string                name;
        wl_client*                 client = nullptr;
        SP<CWLSurfaceResource>     surface;
        SP<CWLSeatResource>        seat;
        bool                       relative = false;
    };

    struct SDelta {
        std::string name;
        double      x = 0;
        double      y = 0;
    };

    SClient              g_attacker;
    SClient              g_other;
    std::vector<SDelta>  g_deltas;
    std::vector<bool>    g_cancelled;
    Vector2D             g_cursor{100, 100};
    Vector2D             g_lastFloored{100, 100};

    double fromFixed(wl_fixed_t v) {
        return wl_fixed_to_double(v);
    }

    // Hyprland 0.56.2 src/protocols/RelativePointer.cpp:64-81.
    // Motion is sent only to relative-pointer objects of the client that owns
    // pointerFocusResource. No focus resource means no client is a target.
    void sendRelativeMotion(const Vector2D& delta, const Vector2D& unaccel) {
        if (!g_pSeatManager->m_state.pointerFocusResource)
            return;
        const auto* focused = g_pSeatManager->m_state.pointerFocusResource->client();
        const auto  dx      = fromFixed(wl_fixed_from_double(delta.x));
        const auto  dy      = fromFixed(wl_fixed_from_double(delta.y));
        (void)unaccel;
        for (const auto* client : {&g_attacker, &g_other}) {
            if (!client->relative || client->client != focused)
                continue;
            g_deltas.push_back({client->name, dx, dy});
        }
    }

    // The part of mouseMoveUnified after the cancel check: pointer focus becomes
    // the surface under the cursor (Hyprland 0.56.2 InputManager.cpp:742-744).
    // Cancelling the plugin event returns before this, so focus stays put
    // (InputManager.cpp:270-271).
    void assignFocusAt(const Vector2D& pos) {
        const CBox attackerBox{0, 0, 500, 500};
        const CBox otherBox{700, 0, 500, 500};
        if (attackerBox.containsPoint(pos))
            g_pSeatManager->setPointerFocus(g_attacker.surface, pos);
        else if (otherBox.containsPoint(pos))
            g_pSeatManager->setPointerFocus(g_other.surface, pos);
        else
            g_pSeatManager->setPointerFocus(nullptr, {});
    }

    // Hyprland 0.56.2 InputManager::onMouseMoved (InputManager.cpp:127-170) and
    // the prefix of mouseMoveUnified through the cancellable plugin event
    // (InputManager.cpp:230-271). Relative motion is sent first. The plugin
    // listener registered in PLUGIN_INIT then runs. A cancel returns without
    // updating pointer focus.
    void compositorMouseMoved(const Vector2D& delta) {
        g_cursor = g_cursor + delta;
        g_pInputManager->mouse = g_cursor;

        // No layout drag, so relative motion is not suppressed (InputManager.cpp:153-154).
        if (!g_layoutManager->dragController()->target())
            sendRelativeMotion(delta, delta);

        const Vector2D floored = g_cursor.floor();
        // Same floored pixel: mouseMoveUnified returns before the plugin event
        // (InputManager.cpp:239-240). Relative motion was already sent above.
        if (floored == g_lastFloored) {
            g_cancelled.push_back(false);
            return;
        }

        Event::SCallbackInfo info;
        Event::bus()->m_events.input.mouse.move.emit(floored, info);
        g_cancelled.push_back(info.cancelled);
        if (info.cancelled)
            return;

        g_lastFloored = floored;
        assignFocusAt(floored);
    }

    void expect(bool ok, const char* name) {
        if (ok)
            return;
        ++failures;
        std::printf("FAIL %s\n", name);
    }

    void bindClient(SClient& client, const char* name, char* token) {
        client.name    = name;
        client.client  = reinterpret_cast<wl_client*>(token);
        client.surface = makeShared<CWLSurfaceResource>();
        client.seat    = makeShared<CWLSeatResource>();
        client.surface->m_client = client.client;
        client.seat->m_client    = client.client;
        client.relative          = true;
        g_pSeatManager->m_seatResources.push_back(client.seat);
    }

    void focus(SClient& client) {
        g_pSeatManager->setPointerFocus(client.surface, g_cursor);
    }

    void place(const Vector2D& pos) {
        g_cursor               = pos;
        g_lastFloored          = pos.floor();
        g_pInputManager->mouse = pos;
    }

    void returnIdle() {
        if (g_canvas.showsCanvas())
            g_canvas.close();
        if (g_canvas.live())
            g_canvas.commit();
        focus(g_attacker);
    }

    std::vector<SDelta> moves(std::initializer_list<Vector2D> deltas) {
        const auto before = g_deltas.size();
        g_cancelled.clear();
        for (const auto& delta : deltas)
            compositorMouseMoved(delta);
        return {g_deltas.begin() + before, g_deltas.end()};
    }

    bool allSwallowed() {
        return !g_cancelled.empty() && std::ranges::all_of(g_cancelled, [](bool cancelled) { return cancelled; });
    }

    bool near(double got, double want) {
        return std::abs(got - want) < (1.0 / 256.0) + 1e-9;
    }

    bool onlyAttacker(const std::vector<SDelta>& got, std::initializer_list<Vector2D> want) {
        if (got.size() != want.size())
            return false;
        size_t i = 0;
        for (const auto& delta : want) {
            if (got[i].name != "attacker" || !near(got[i].x, delta.x) || !near(got[i].y, delta.y))
                return false;
            ++i;
        }
        return true;
    }

    // The overview is already open. Focus must already be clear — clearing it
    // inside the motion listener is too late, because Hyprland sends the
    // relative delta before that listener runs. The path stays on this monitor
    // and crosses from the attacker window onto the other one.
    void expectHidden(const char* how) {
        const bool wasLive = g_canvas.live();
        const bool cleared = !g_pSeatManager->m_state.pointerFocusResource;
        place({100, 200});
        const auto got = moves({{80, 0}, {200, 0}, {400, 0}, {40, 10}});
        expect(wasLive, (std::string(how) + " opens the overview").c_str());
        expect(cleared, (std::string(how) + ": pointer focus is cleared when the overview starts swallowing").c_str());
        expect(got.empty(), (std::string(how) + ": no relative pointer delta while the overview swallows motion").c_str());
        expect(allSwallowed(), (std::string(how) + ": every canvas move is cancelled so focus is not assigned again").c_str());
    }
}


int main() {
    static char attackerToken;
    static char otherToken;
    bindClient(g_attacker, "attacker", &attackerToken);
    bindClient(g_other, "other", &otherToken);

    auto monitor = makeShared<Monitor::CMonitor>();
    monitor->m_position = {0, 0};
    monitor->m_size     = {1920, 1080};
    auto workspace = makeShared<CWorkspace>();
    workspace->m_name = "1";
    workspace->m_id   = 1;
    workspace->m_space = makeShared<CSpace>();
    workspace->m_space->m_workspace = workspace;
    workspace->m_monitor = monitor;
    monitor->m_activeWorkspace = workspace;
    Desktop::focusState()->m_monitor = monitor;
    State::monitorState()->monitors().push_back(monitor);
    State::workspaceState()->workspaces().push_back(workspace);

    PLUGIN_INIT(nullptr);
    focus(g_attacker);

    // While the overview is closed, the focused client's relative pointer
    // receives the motion and the other bound client does not.
    {
        const auto got = moves({{40, 10}});
        expect(onlyAttacker(got, {{40, 10}}), "idle motion goes only to the focused relative-pointer client");
    }

    // Alt+` is the expanse:overview dispatcher, which toggles the canvas.
    {
        expect(static_cast<bool>(HyprlandAPI::g_overviewDispatch), "overview dispatcher is registered");
        place({100, 200});
        focus(g_attacker);
        if (HyprlandAPI::g_overviewDispatch)
            (void)HyprlandAPI::g_overviewDispatch("");
        expectHidden("toggle");
        // close() starts the glide home. The canvas is still live and still
        // swallowing, so the pointer must stay hidden until that finishes.
        g_canvas.close();
        expectHidden("closing glide");
        returnIdle();
    }

    // The hot corner uses the callback PLUGIN_INIT installs, which toggles too.
    {
        expect(static_cast<bool>(g_hotCorner.onTrigger), "hot corner callback is registered");
        place({100, 200});
        focus(g_attacker);
        if (g_hotCorner.onTrigger)
            g_hotCorner.onTrigger();
        expectHidden("hot corner");
        returnIdle();
    }

    // Entering the canvas at 100% swallows motion the same way.
    {
        place({100, 200});
        focus(g_attacker);
        g_canvas.openAt100();
        expectHidden("openAt100");
        returnIdle();
    }

    // Alt+pinch over a window opens the overview through the real pinch listener.
    {
        place({100, 200});
        focus(g_attacker);
        g_pInputManager->mods = HL_MODIFIER_ALT;
        Event::SCallbackInfo beginInfo;
        Event::bus()->m_events.gesture.pinch.begin.emit(IPinchBegin{}, beginInfo);
        Event::SCallbackInfo updateInfo;
        Event::bus()->m_events.gesture.pinch.update.emit(IPinchUpdate{.scale = 0.5}, updateInfo);
        g_pInputManager->mods = 0;
        expectHidden("alt pinch");
        returnIdle();
    }

    // Closing the overview (glide, then the commit that returns to idle) must
    // leave pointer motion working for the client under the cursor.
    {
        place({100, 200});
        focus(g_attacker);
        if (HyprlandAPI::g_overviewDispatch)
            (void)HyprlandAPI::g_overviewDispatch("");
        (void)moves({{40, 0}});
        returnIdle();
        expect(!g_canvas.live(), "overview commit returns to idle");
        place({120, 120});
        focus(g_attacker);
        const auto got = moves({{15, 5}});
        expect(onlyAttacker(got, {{15, 5}}), "after the overview closes, the focused client receives relative motion again");
    }

    if (failures == 0)
        std::printf("relative pointer overview: all cases pass\n");
    else
        std::printf("relative pointer overview: %d failed\n", failures);
    return failures == 0 ? 0 : 1;
}
