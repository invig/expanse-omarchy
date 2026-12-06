#define WLR_USE_UNSTABLE

#include <algorithm>
#include <chrono>
#include <cctype>
#include <charconv>
#include <cmath>
#include <ctime>
#include <format>
#include <initializer_list>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include <hyprland/src/config/values/types/BoolValue.hpp>
#include <hyprland/src/config/values/types/StringValue.hpp>
#include <hyprland/src/desktop/Workspace.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/desktop/view/Window.hpp>
#include <hyprland/src/devices/Tablet.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/managers/input/InputManager.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/state/MonitorState.hpp>
#include <hyprland/src/state/WorkspaceState.hpp>

#include <lua.hpp>

#include "Canvas.hpp"
#include "Log.hpp"
#include "HotCorner.hpp"
#include "Mode.hpp"
#include "Later.hpp"
#include "Perf.hpp"
#include "Render.hpp"
#include "Toast.hpp"
#include "globals.hpp"

using namespace Expanse;

static std::vector<CHyprSignalListener> g_listeners;
static SP<SHyprCtlCommand>              g_ctlCommand;

// Lua: each function returns its action, as hl.dsp.* do, for hl.bind and
// hyprctl dispatch alike.

static int luaPush(lua_State* L, lua_CFunction action) {
    lua_pushcfunction(L, action);
    return 1;
}

static int luaOverview(lua_State* L) {
    return luaPush(L, [](lua_State*) {
        g_canvas.toggle();
        return 0;
    });
}

static int luaTidy(lua_State* L) {
    return luaPush(L, [](lua_State*) {
        g_canvas.tidy();
        return 0;
    });
}

static int luaRestoreLayout(lua_State* L) {
    lua_pushinteger(L, luaL_optinteger(L, 1, 0));
    lua_pushcclosure(
        L,
        [](lua_State* L) {
            g_canvas.restoreLayout(sc<size_t>(std::max<lua_Integer>(0, lua_tointeger(L, lua_upvalueindex(1)))));
            return 0;
        },
        1);
    return 1;
}

static int luaCentre(lua_State* L) {
    return luaPush(L, [](lua_State*) {
        g_canvas.centreCurrent();
        return 0;
    });
}

static int luaAutoCentre(lua_State* L) {
    return luaPush(L, [](lua_State*) {
        g_canvas.setAutoCentre(!g_canvas.autoCentre());
        Toast::show(g_canvas.autoCentre() ? "Auto-centre on" : "Auto-centre off: windows stay put");
        return 0;
    });
}

static int luaPause(lua_State* L) {
    return luaPush(L, [](lua_State*) {
        if (g_canvas.paused())
            g_canvas.resume();
        else
            g_canvas.pause();
        Toast::show(g_canvas.paused() ? "Expanse paused: windows are back where they were" : "Expanse resumed");
        return 0;
    });
}

static int luaRestore(lua_State* L) {
    return luaPush(L, [](lua_State*) {
        g_canvas.restoreOffscreen();
        return 0;
    });
}

static int luaHop(lua_State* L) {
    const auto DIRECTION = parseDirection(luaL_checkstring(L, 1));
    if (!DIRECTION)
        return luaL_error(L, "hl.plugin.expanse.hop: expected \"left\", \"right\", \"up\" or \"down\"");
    lua_pushinteger(L, *DIRECTION);
    lua_pushcclosure(
        L,
        [](lua_State* L) {
            g_canvas.hop(sc<eDirection>(lua_tointeger(L, lua_upvalueindex(1))));
            return 0;
        },
        1);
    return 1;
}

static constexpr const char* USAGE =
    "usage: hyprctl expanse [state | toggle | open | close | hop <left|right|up|down> | focus <app> | pick <x> <y> | space <name> | tidy | fit | zoom <scale> | "
    "pan <dx> <dy> | select all | restore | pause [toggle] | resume | autocentre <on|off|toggle> | wallpaper <on|off|toggle|default> | names <on|off|toggle|default> | log | logging [on|off|toggle] | "
    "corner [off|all|bottom|top_left|top_right|bottom_left|bottom_right|default] | keys | screen [<w> <h>] | pinch <scale>... | perf [start [gpu]|stop]]\n";

// The canvas's own keys (binds are in Omarchy's key guide), for the menu's Shortcuts.
static constexpr const char* KEYS = R"(Expanse
  Alt + `                  zoom out to every window, and back
  Super + arrows           glide to the nearest window that way
  Ctrl + Alt + C           centre the window you're in
  rest in a bottom corner  zoom out (hyprctl expanse corner ...)

Zoomed out
  click a window           glide to it at 100%
  arrows, Return           move the highlight, dive into it
  scroll, middle-drag      pan;  Space + drag pans too
  Super + scroll, pinch    zoom around the pointer
  0  1  -  =               fit everything, 100%, zoom out, zoom in
  drag a window            move it (snaps; hold Super to stop snapping)
  drag empty canvas        select; Shift-click adds; Super + A selects all
  T                        tidy up
  Super + W, hover x       close the hovered or selected windows
  minimap, workspaces bar  click to go there
  Esc, right-click         clear the selection, then back to 100%
)";

// The layout snapshots, newest first, as JSON: when each was taken.
static std::string snapshotList() {
    const int64_t NOW = std::time(nullptr);
    std::string   out = "[";
    const auto    ALL = Store::snapshots();
    for (size_t i = 0; i < ALL.size(); ++i) {
        const int64_t AGE = NOW - ALL[i].taken;
        const auto    AGO = AGE < 60 ? std::string{"just now"} :
               AGE < 3600         ? std::format("{} minute{} ago", AGE / 60, AGE / 60 == 1 ? "" : "s") :
               AGE < 86400        ? std::format("{} hour{} ago", AGE / 3600, AGE / 3600 == 1 ? "" : "s") :
                                    std::format("{} day{} ago", AGE / 86400, AGE / 86400 == 1 ? "" : "s");
        const time_t TAKEN = ALL[i].taken;
        char         at[32] = {};
        std::strftime(at, sizeof(at), "%H:%M", std::localtime(&TAKEN));
        out += std::format("{}{{\"snapshot\": {}, \"taken\": {}, \"ago\": \"{}\", \"at\": \"{}\"}}", i ? ", " : "", i, ALL[i].taken, AGO, at);
    }
    return out + "]\n";
}

static std::string ctlCommand(eHyprCtlOutputFormat, std::string request) {
    std::istringstream words{request};
    std::string        name, verb;
    words >> name >> verb;

    if (verb.empty() || verb == "state")
        ;
    else if (verb == "perf") {
        // Frame timing, to find jank: start, do something, stop for the frames as JSON.
        std::string word;
        words >> word;
        if (word == "start") {
            std::string gpu;
            words >> gpu;
            Perf::start(gpu == "gpu");
        }
        else if (word == "stop")
            return Perf::stop();
        else
            return std::format("perf: {}\n", Perf::recording() ? "recording" : "off");
        return "ok\n";
    } else if (verb == "toggle")
        g_canvas.toggle();
    else if (verb == "open")
        g_canvas.open();
    else if (verb == "close")
        g_canvas.close();
    else if (verb == "tidy")
        g_canvas.tidy();
    else if (verb == "centre" || verb == "center")
        g_canvas.centreCurrent();
    else if (verb == "adopt" || verb == "release") {
        // From omarchy/expanse, switching a workspace between Omarchy's
        // floating mode and Expanse with its windows left in place: adopt
        // takes over the windows Omarchy floated; release prints the windows
        // Expanse floated, for Omarchy to take over, and lets them go.
        std::string name;
        words >> name;
        PHLWORKSPACE match;
        for (const auto& ref : State::workspaceState()->workspaces())
            if (const auto WORKSPACE = ref.lock(); WORKSPACE && WORKSPACE->m_name == name)
                match = WORKSPACE;
        if (!match)
            return std::format("no workspace {}\n", name);
        if (verb == "adopt") {
            g_canvas.adoptFloated(match);
            return "ok\n";
        }
        std::string out;
        for (const auto& window : g_canvas.releaseTiled(match))
            out += std::format("0x{:x}\n", reinterpret_cast<uintptr_t>(window.get()));
        return out;
    }
    else if (verb == "layout") {
        // Restore Layout: no number lists the snapshots; 0 is the newest.
        std::string word;
        words >> word;
        if (word.empty() || word == "list")
            return snapshotList();
        size_t index = 0;
        if (std::from_chars(word.data(), word.data() + word.size(), index).ec != std::errc{})
            return "layout: expected a snapshot number (hyprctl expanse layout lists them)\n";
        return g_canvas.restoreLayout(index) ? "ok\n" : "layout: no such snapshot, or the canvas is paused or busy\n";
    }
    else if (verb == "restore")
        g_canvas.restoreOffscreen();
    else if (verb == "pause") {
        std::string word;
        words >> word;
        if (word == "toggle" && g_canvas.paused())
            g_canvas.resume();
        else
            g_canvas.pause();
    } else if (verb == "resume")
        g_canvas.resume();
    else if (verb == "keys")
        return KEYS;
    else if (verb == "log")
        // This run's lines (omarchy/expanse's bug report reads them).
        return Expanse::Log::recent(1 << 20);
    else if (verb == "logging") {
        // Detailed Logging: every line to the log file too; saved.
        std::string word;
        words >> word;
        if (word == "on" || word == "off")
            Expanse::Log::setFile(word == "on");
        else if (word == "toggle")
            Expanse::Log::setFile(!Expanse::Log::fileOn());
        else if (word.empty())
            return std::format("{{\"on\":{},\"file\":\"{}\"}}\n", Expanse::Log::fileOn(), Expanse::Log::filePath());
        else
            return USAGE;
        g_canvas.scheduleSave();
    }
    else if (verb == "corner") {
        // Which corners zoom out, as the Mac's menu: saved, and over the config value until "default".
        std::string word;
        words >> word;
        static const std::vector<std::string> CORNERS = {"off", "all", "bottom", "top_left", "top_right", "bottom_left", "bottom_right"};
        if (word == "default")
            g_canvas.setHotCorner(std::nullopt);
        else if (std::ranges::contains(CORNERS, word))
            g_canvas.setHotCorner(word);
        else if (!word.empty())
            return USAGE;
    } else if (verb == "wallpaper") {
        // The desktop picture behind the canvas, or a plain background; saved, as "corner".
        std::string word;
        words >> word;
        if (word == "on" || word == "off")
            g_canvas.setWallpaper(word == "on");
        else if (word == "toggle")
            g_canvas.setWallpaper(!g_canvas.wallpaper());
        else if (word == "default")
            g_canvas.setWallpaper(std::nullopt);
        else
            return USAGE;
    } else if (verb == "names") {
        // App names above the windows on the canvas; saved, as "wallpaper".
        std::string word;
        words >> word;
        if (word == "on" || word == "off")
            g_canvas.setNames(word == "on");
        else if (word == "toggle")
            g_canvas.setNames(!g_canvas.names());
        else if (word == "default")
            g_canvas.setNames(std::nullopt);
        else
            return USAGE;
        Expanse::Render::prepareLabels();
    }
    else if (verb == "focus") {
        // The newest window whose app matches, as expanse://focus?app= on the
        // Mac; or, as ?id=, one window by its address (from hyprctl clients).
        std::string app;
        std::getline(words >> std::ws, app);
        const bool ADDRESS = app.starts_with("address:");
        const auto LOWER = [](std::string text) {
            std::ranges::transform(text, text.begin(), [](unsigned char c) { return std::tolower(c); });
            return text;
        };
        PHLWINDOW match;
        for (const auto& window : g_canvas.canvasWindows())
            if (ADDRESS ? app == std::format("address:0x{:x}", reinterpret_cast<uintptr_t>(window.get())) :
                          !app.empty() && (LOWER(window->m_class).contains(LOWER(app)) || LOWER(window->m_initialClass).contains(LOWER(app))))
                match = window;
        if (!match)
            return std::format("no window of {} on this canvas\n", app);
        g_canvas.glideTo(match);
    }
    else if (verb == "fit")
        g_canvas.fit();
    else if (verb == "hop") {
        std::string word;
        words >> word;
        const auto DIRECTION = parseDirection(word);
        if (!DIRECTION)
            return USAGE;
        g_canvas.hop(*DIRECTION);
    } else if (verb == "pick") {
        double x = 0, y = 0;
        if (!(words >> x >> y))
            return USAGE;
        g_canvas.pickAt({x, y});
    } else if (verb == "zoom") {
        double scale = 0;
        if (!(words >> scale) || scale <= 0)
            return USAGE;
        g_canvas.zoomTo(scale);
    } else if (verb == "pan") {
        double dx = 0, dy = 0;
        if (!(words >> dx >> dy))
            return USAGE;
        g_canvas.pan({-dx, -dy});
    } else if (verb == "screen") {
        // Debugging, as expanse://screen on the Mac: pretend the screen is
        // this size (no size: the real one again).
        double w = 0, h = 0;
        if (words >> w >> h && w > 0 && h > 0)
            g_canvas.simulateScreen(Vector2D{w, h});
        else
            g_canvas.simulateScreen(std::nullopt);
    } else if (verb == "space") {
        // As clicking its tile on the workspaces bar: that workspace's canvas, zoomed out.
        std::string name;
        std::getline(words >> std::ws, name);
        PHLWORKSPACE match;
        for (const auto& workspace : State::workspaceState()->workspaces())
            if (workspace && !workspace->inert() && !workspace->m_isSpecialWorkspace && workspace->m_name == name)
                match = workspace.lock();
        if (!match)
            return std::format("no workspace named {}\n", name);
        if (!g_canvas.switchTo(match))
            return std::format("workspace {} isn't on the canvas's monitor\n", name);
    } else if (verb == "pinch") {
        // Debugging: a two-finger pinch through Hyprland's own input path, as
        // a touchpad's arrives from libinput, through these scales.
        std::vector<double> scales;
        for (double scale = 0; words >> scale;)
            scales.push_back(scale);
        if (scales.empty())
            return USAGE;
        const auto NOW = [] { return sc<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); };
        g_pInputManager->onPinchBegin({.timeMs = NOW(), .fingers = 2});
        for (const double scale : scales)
            g_pInputManager->onPinchUpdate({.timeMs = NOW(), .fingers = 2, .scale = scale});
        g_pInputManager->onPinchEnd({.timeMs = NOW()});
    } else if (verb == "select") {
        g_canvas.selectAll();
    } else if (verb == "autocentre" || verb == "autocenter") {
        std::string word;
        words >> word;
        if (word == "toggle")
            g_canvas.setAutoCentre(!g_canvas.autoCentre());
        else if (word == "on" || word == "off")
            g_canvas.setAutoCentre(word == "on");
        else
            return USAGE;
        // As the Mac's menu item does.
        Toast::show(g_canvas.autoCentre() ? "Auto-centre on" : "Auto-centre off: windows stay put");
    } else
        return USAGE;

    if (verb == "corner")
        return g_hotCorner.describe() + "\n";
    return g_canvas.stateJson();
}

static void fail(const std::string& reason) {
    HyprlandAPI::addNotification(PHANDLE, "[expanse] " + reason, CHyprColor{1.F, 0.2F, 0.2F, 1.F}, 8000);
    throw std::runtime_error("[expanse] " + reason);
}

static constexpr const char* VERSION = "0.5.0";

APICALL EXPORT std::string PLUGIN_API_VERSION() {
    return HYPRLAND_API_VERSION;
}

APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE handle) {
    PHANDLE = handle;

    if (std::string{__hyprland_api_get_hash()} != __hyprland_api_get_client_hash())
        fail("built for a different Hyprland version; rebuild it (make, or hyprpm update)");

    const auto CANCEL = [](bool swallow, Event::SCallbackInfo& info) {
        if (swallow)
            info.cancelled = true;
    };

    HyprlandAPI::addConfigValueV2(PHANDLE,
                                  makeShared<Config::Values::CBoolValue>("plugin:expanse:wallpaper", "the desktop picture behind the canvas; off: a plain background",
                                                                         Config::BOOL{true}));
    HyprlandAPI::addConfigValueV2(PHANDLE,
                                  makeShared<Config::Values::CBoolValue>("plugin:expanse:window_names", "app names above the windows on the canvas", Config::BOOL{false}));
    HyprlandAPI::addConfigValueV2(PHANDLE,
                                  makeShared<Config::Values::CStringValue>("plugin:expanse:hot_corner",
                                                                           "rest the pointer here to zoom out: off, all, bottom, top_left, top_right, bottom_left or bottom_right",
                                                                           Config::STRING{"bottom"}));
    g_hotCorner.onTrigger = [] { g_canvas.toggle(); };

    auto& events = Event::bus()->m_events;
    g_listeners.push_back(events.render.pre.listen([](PHLMONITOR monitor) {
        Perf::frameStart(monitor);
        Perf::CPluginTime timed;
        Expanse::Render::updateParking(!g_canvas.paused(), g_pInputManager->getMouseCoordsInternal());
        g_canvas.onPreRender(monitor);
        Expanse::Render::beforeFrame(monitor);
        // While the canvas is up it swallows pointer moves, so Hyprland's
        // record of the last one stays put and it doesn't report moving back
        // to that spot; the corner reads the pointer each frame instead.
        if (g_canvas.live())
            g_hotCorner.onMouseMove(g_pInputManager->getMouseCoordsInternal());
    }));
    g_listeners.push_back(events.render.stage.listen([](eRenderStage stage) { Expanse::Render::onStage(stage); }));
    g_listeners.push_back(events.input.mouse.move.listen([CANCEL](Vector2D pos, Event::SCallbackInfo& info) {
        // Before Hyprland picks the window under the pointer.
        Expanse::Render::updateParking(!g_canvas.paused(), pos);
        g_hotCorner.onMouseMove(pos);
        CANCEL(g_canvas.onMouseMove(pos), info);
    }));
    g_listeners.push_back(events.input.mouse.button.listen([CANCEL](IPointer::SButtonEvent event, Event::SCallbackInfo& info) {
        g_hotCorner.onButton(event.state == WL_POINTER_BUTTON_STATE_PRESSED);
        CANCEL(g_canvas.onMouseButton(event.button, event.state == WL_POINTER_BUTTON_STATE_PRESSED), info);
    }));
    g_listeners.push_back(events.input.mouse.axis.listen([CANCEL](IPointer::SAxisEvent event, Event::SCallbackInfo& info) { CANCEL(g_canvas.onAxis(event), info); }));
    g_listeners.push_back(events.gesture.pinch.begin.listen([CANCEL](IPointer::SPinchBeginEvent, Event::SCallbackInfo& info) { CANCEL(g_canvas.onPinchBegin(), info); }));
    g_listeners.push_back(
        events.gesture.pinch.update.listen([CANCEL](IPointer::SPinchUpdateEvent event, Event::SCallbackInfo& info) { CANCEL(g_canvas.onPinchUpdate(event.scale), info); }));
    g_listeners.push_back(events.gesture.pinch.end.listen([CANCEL](IPointer::SPinchEndEvent, Event::SCallbackInfo& info) { CANCEL(g_canvas.onPinchEnd(), info); }));
    g_listeners.push_back(events.input.keyboard.key.listen(
        [CANCEL](IKeyboard::SKeyEvent event, Event::SCallbackInfo& info) { CANCEL(g_canvas.onKey(event.keycode, event.state == WL_KEYBOARD_KEY_STATE_PRESSED), info); }));

    // A pen's tip, buttons, moves and coming into range are Hyprland's own
    // events, not mouse ones: a cancelled mouse move only stops Hyprland
    // refocusing, and the pen still goes to the window that had the pointer.
    // So, zoomed out, a pen event is swallowed as a click would be wherever
    // the pen is, and wherever the pointer is (where Hyprland sends the pen
    // when it doesn't move the pointer first).
    //
    // Where the pen puts the pointer, as Hyprland's warpAbsolute
    // (pointer/PointerManager.cpp) and transformToActiveRegion
    // (managers/input/Tablets.cpp) work it out; a relative pen moves the
    // pointer from where it is. Axes not reported are `fallback`'s. NAN for a
    // tablet bound to an output: that's found by Hyprland's monitor rules.
    const auto PEN_AT = [](const auto& tablet, Vector2D abs, Vector2D fallback) {
        const Vector2D POINTER  = g_pInputManager->getMouseCoordsInternal();
        const auto&    MONITORS = State::monitorState()->monitors();
        if (!tablet || tablet->m_relativeInput || MONITORS.empty())
            return POINTER;
        if (!tablet->m_boundOutput.empty())
            return Vector2D{NAN, NAN};
        const CBox ACTIVE = tablet->m_activeArea;
        if (!ACTIVE.empty()) {
            if (!std::isnan(abs.x))
                abs.x = (abs.x - ACTIVE.x) / (ACTIVE.w - ACTIVE.x);
            if (!std::isnan(abs.y))
                abs.y = (abs.y - ACTIVE.y) / (ACTIVE.h - ACTIVE.y);
        }
        if (!std::isnan(abs.x))
            abs.x = std::clamp(abs.x, 0.0, 1.0);
        if (!std::isnan(abs.y))
            abs.y = std::clamp(abs.y, 0.0, 1.0);
        Vector2D topLeft = MONITORS.at(0)->m_position, bottomRight = MONITORS.at(0)->m_position + MONITORS.at(0)->m_size;
        for (size_t i = 1; i < MONITORS.size(); ++i) {
            const CBox BOX = MONITORS[i]->logicalBox();
            bottomRight.x  = std::max(bottomRight.x, BOX.x + BOX.w);
            bottomRight.y  = std::max(bottomRight.y, BOX.y + BOX.h);
            topLeft.x      = std::min(topLeft.x, BOX.x);
            topLeft.y      = std::min(topLeft.y, BOX.y);
        }
        CBox area{topLeft.x, topLeft.y, bottomRight.x - topLeft.x, bottomRight.y - topLeft.y};
        if (tablet->m_absolutePos) {
            area.x = tablet->m_boundBox.x;
            area.y = tablet->m_boundBox.y;
        } else {
            area.x += tablet->m_boundBox.x;
            area.y += tablet->m_boundBox.y;
        }
        if (!tablet->m_boundBox.empty()) {
            area.w = tablet->m_boundBox.w;
            area.h = tablet->m_boundBox.h;
        }
        return Vector2D{std::isnan(abs.x) ? fallback.x : area.x + area.w * abs.x, std::isnan(abs.y) ? fallback.y : area.y + area.h * abs.y};
    };
    // The pointer is judged last, so the canvas's hover and any drag stay the mouse's.
    const auto PEN_SWALLOWED = [](std::initializer_list<Vector2D> spots) {
        if (!g_canvas.live())
            return false;
        bool swallow = false;
        for (const auto& spot : spots)
            if (std::isnan(spot.x) || std::isnan(spot.y) || g_canvas.onMouseMove(spot))
                swallow = true;
        const bool AT_POINTER = g_canvas.onMouseMove(g_pInputManager->getMouseCoordsInternal());
        return swallow || AT_POINTER;
    };
    // Where the pen was last seen, and whether that event went through: a
    // button or pressure has no position of its own and goes to the window
    // Hyprland last gave the pen, which only an event that went through moved.
    struct SPen {
        Vector2D at{NAN, NAN};
        bool     delivered = false;
    };
    const auto PEN          = std::make_shared<SPen>();
    const auto PEN_STALE    = [PEN_SWALLOWED](const SPen& pen) { return g_canvas.live() && (!pen.delivered || PEN_SWALLOWED({pen.at})); };
    g_listeners.push_back(events.input.tablet.proximity.listen([CANCEL, PEN_AT, PEN_SWALLOWED, PEN](CTablet::SProximityEvent event, Event::SCallbackInfo& info) {
        // Going out of range only takes the pen from the window that has it.
        if (!event.in)
            return;
        PEN->at        = PEN_AT(event.tablet, event.proximity, g_pInputManager->getMouseCoordsInternal());
        PEN->delivered = !PEN_SWALLOWED({PEN->at});
        CANCEL(!PEN->delivered, info);
    }));
    g_listeners.push_back(events.input.tablet.tip.listen([CANCEL, PEN_AT, PEN_SWALLOWED, PEN](CTablet::STipEvent event, Event::SCallbackInfo& info) {
        PEN->at        = PEN_AT(event.tablet, event.tip, g_pInputManager->getMouseCoordsInternal());
        PEN->delivered = !PEN_SWALLOWED({PEN->at});
        CANCEL(!PEN->delivered, info);
    }));
    g_listeners.push_back(events.input.tablet.axis.listen([CANCEL, PEN_AT, PEN_SWALLOWED, PEN_STALE, PEN](CTablet::SAxisEvent event, Event::SCallbackInfo& info) {
        const bool X = event.updatedAxes & CTablet::HID_TABLET_TOOL_AXIS_X;
        const bool Y = event.updatedAxes & CTablet::HID_TABLET_TOOL_AXIS_Y;
        if (!X && !Y) {
            CANCEL(PEN_STALE(*PEN), info);
            return;
        }
        // An axis not reported keeps the pointer's for Hyprland, and the pen's for the person.
        const Vector2D ABS{X ? event.axis.x : NAN, Y ? event.axis.y : NAN};
        const Vector2D POINTER_TO = PEN_AT(event.tablet, ABS, g_pInputManager->getMouseCoordsInternal());
        PEN->at                   = PEN_AT(event.tablet, ABS, PEN->at);
        PEN->delivered            = !PEN_SWALLOWED({POINTER_TO, PEN->at});
        CANCEL(!PEN->delivered, info);
    }));
    g_listeners.push_back(events.input.tablet.button.listen(
        [CANCEL, PEN_STALE, PEN](CTablet::SButtonEvent, Event::SCallbackInfo& info) { CANCEL(PEN_STALE(*PEN), info); }));

    g_listeners.push_back(events.window.active.listen([](PHLWINDOW window, Desktop::eFocusReason reason) { g_canvas.onFocus(window, reason); }));
    g_listeners.push_back(events.window.openLate.listen([](PHLWINDOW window) {
        g_canvas.onWindowOpen(window);
        g_canvas.damageDesktopMaps();
        Expanse::Render::prepareLabels();
    }));
    // Carried to another workspace: once the move has landed (Hyprland is still
    // committing it now).
    g_listeners.push_back(events.window.moveToWorkspace.listen([](PHLWINDOW window, PHLWORKSPACE) {
        later([ref = PHLWINDOWREF{window}] {
            if (const auto WINDOW = ref.lock())
                g_canvas.onWindowMoved(WINDOW);
        });
    }));
    g_listeners.push_back(events.window.close.listen([](PHLWINDOW window) {
        g_canvas.onWindowClose(window);
        g_canvas.damageDesktopMaps();
    }));
    g_listeners.push_back(events.window.fullscreen.listen([](PHLWINDOW window) { g_canvas.onFullscreen(window); }));
    g_listeners.push_back(events.monitor.layoutChanged.listen([] {
        g_hotCorner.disarm();
        g_canvas.onScreenChanged();
        Expanse::Render::prepareLabels(); // a new scale, new sizes
    }));
    for (auto* event : {&events.monitor.preAdded, &events.monitor.added, &events.monitor.preRemoved, &events.monitor.removed})
        g_listeners.push_back(event->listen([](PHLMONITOR) {
            g_hotCorner.disarm();
            g_canvas.onScreenChanged();
        }));
    g_listeners.push_back(events.workspace.active.listen([](PHLWORKSPACE workspace) {
        g_canvas.onWorkspaceChanged(workspace);
        g_canvas.damageDesktopMaps();
    }));

    HyprlandAPI::addLuaFunction(PHANDLE, "expanse", "overview", luaOverview);
    HyprlandAPI::addLuaFunction(PHANDLE, "expanse", "hop", luaHop);
    HyprlandAPI::addLuaFunction(PHANDLE, "expanse", "tidy", luaTidy);
    HyprlandAPI::addLuaFunction(PHANDLE, "expanse", "centre", luaCentre);
    HyprlandAPI::addLuaFunction(PHANDLE, "expanse", "restore_layout", luaRestoreLayout);
    HyprlandAPI::addLuaFunction(PHANDLE, "expanse", "auto_centre", luaAutoCentre);
    HyprlandAPI::addLuaFunction(PHANDLE, "expanse", "pause", luaPause);
    HyprlandAPI::addLuaFunction(PHANDLE, "expanse", "restore", luaRestore);
    HyprlandAPI::addDispatcherV2(PHANDLE, "expanse:overview", [](std::string) {
        g_canvas.toggle();
        return SDispatchResult{};
    });
    g_ctlCommand = HyprlandAPI::registerHyprCtlCommand(PHANDLE, SHyprCtlCommand{.name = "expanse", .exact = false, .fn = ctlCommand});

    // A workspace whose layout is "expanse" is a canvas: Omarchy's workspace
    // mode of that name, a workspace rule, or general.layout.
    if (!Expanse::Mode::add(PHANDLE))
        fail("couldn't add the expanse layout");

    // The canvas comes back where it was, once Hyprland has finished loading us.
    later([] {
        g_canvas.restoreCanvas();
        Expanse::Render::prepareLabels();
    });

    Expanse::Log::info("Expanse {} loaded", VERSION);
    return {"expanse", "Expanse: an infinite, zoomable canvas for your windows", "Matthew Salmon", VERSION};
}

APICALL EXPORT void PLUGIN_EXIT() {
    Expanse::Log::info("unloading: windows back where Hyprland had them");
    // Nothing of ours may run once the plugin is gone: no more events first
    // (putting windows back raises some), then nothing left waiting.
    g_listeners.clear();
    g_hotCorner.stop();
    Expanse::Render::shutdown();
    // As quitting does on the Mac: the layout is saved, and windows go back.
    // Saved first, while the workspaces are Expanse's; then they fall back to
    // Hyprland's default layout, so putting windows back tiles the ones that
    // arrived tiled.
    g_canvas.save();
    Expanse::Mode::remove(PHANDLE);
    g_canvas.shutdown();
    cancelLater();
    if (g_ctlCommand)
        HyprlandAPI::unregisterHyprCtlCommand(PHANDLE, g_ctlCommand);
    g_ctlCommand.reset();
}
