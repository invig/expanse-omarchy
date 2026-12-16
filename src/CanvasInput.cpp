#define WLR_USE_UNSTABLE

#include "Canvas.hpp"
#include "Log.hpp"
#include "Later.hpp"
#include "Toast.hpp"

#include <hyprland/src/config/shared/actions/ConfigActions.hpp>
#include <hyprland/src/desktop/Workspace.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/desktop/view/LayerSurface.hpp>
#include <hyprland/src/desktop/view/WLSurface.hpp>
#include <hyprland/src/desktop/view/Window.hpp>
#include <hyprland/src/layout/LayoutManager.hpp>
#include <hyprland/src/layout/target/Target.hpp>
#include <hyprland/src/managers/SeatManager.hpp>
#include <hyprland/src/managers/input/InputManager.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/pointer/cursor/CursorShapeOverrideController.hpp>
#include <hyprland/src/state/MonitorState.hpp>
#include <hyprland/src/Compositor.hpp>

#include <wayland-server-core.h>

#include <linux/input-event-codes.h>

#include <algorithm>
#include <cmath>
#include <format>

// Pointer, keyboard, scroll and pinch on the canvas, as on the Mac.
namespace Expanse {

    constexpr double DRAG_SLOP   = 3.0; // screen px a press may move on the canvas before it's a drag
    constexpr double CLICK_SLOP  = 6.0; // at 100%, before a click on a window is a drag
    constexpr double ALT_PINCH   = 0.88; // ALT + pinching in this far anywhere opens the canvas
    constexpr double WHEEL_PAN   = 4.0;  // per unit of wheel delta (15 a notch)
    constexpr double WHEEL_ZOOM  = 0.008;
    constexpr double FINGER_ZOOM = 0.006;
    constexpr int    FOCUS_SETTLE_MS = 120;   // as on the Mac
    constexpr double PARKED_SHOWING  = 48.0;  // less of a window on screen than this, it's off-screen
    // Momentum: what's left of the speed after a millisecond (UIKit's normal
    // rate), the slowest pan that coasts, and the stretch of the gesture its
    // speed is read from.
    constexpr double COAST_DECAY  = 0.998;
    constexpr double COAST_MIN    = 60.0; // px a second
    constexpr auto   COAST_WINDOW = std::chrono::milliseconds(80);

    static uint32_t mods() {
        return g_pInputManager->getModsFromAllKBs();
    }

    static Vector2D pointer() {
        return g_pInputManager->getMouseCoordsInternal();
    }

    // The window whose surface has the pointer, as the seat sees it: a layer
    // surface or popup on top means no window.
    static PHLWINDOW windowUnderPointer() {
        const auto SURFACE = g_pSeatManager->m_state.pointerFocus.lock();
        if (!SURFACE)
            return nullptr;
        const auto WLSURFACE = Desktop::View::CWLSurface::fromResource(SURFACE);
        return WLSURFACE ? Desktop::View::CWindow::fromView(WLSURFACE->view()) : nullptr;
    }

    // Over the empty desktop: nothing, or only the wallpaper and other
    // background / bottom layers, under the pointer.
    static PHLMONITOR monitorAt(const Vector2D& pos) {
        for (const auto& monitor : State::monitorState()->monitors())
            if (monitor && monitor->m_enabled && CBox{monitor->m_position, monitor->m_size}.containsPoint(pos))
                return monitor;
        return nullptr;
    }

    static bool pointerOnDesktop() {
        const auto SURFACE = g_pSeatManager->m_state.pointerFocus.lock();
        if (!SURFACE)
            return true;
        const auto WLSURFACE = Desktop::View::CWLSurface::fromResource(SURFACE);
        const auto VIEW      = WLSURFACE ? WLSURFACE->view() : nullptr;
        if (!VIEW)
            return true;
        if (VIEW->type() != Desktop::View::VIEW_TYPE_LAYER_SURFACE)
            return false;
        const auto LAYER = Desktop::View::CLayerSurface::fromView(VIEW);
        return LAYER && LAYER->m_layer <= 1; // background, bottom
    }

    bool CCanvas::onMouseMove(const Vector2D& pos) {
        if (!live()) {
            // The workspaces bar on the desktop lights the tile under the pointer.
            const auto MONITOR = m_paused ? nullptr : monitorAt(pos);
            const auto BAR     = MONITOR && pos.y > MONITOR->m_position.y + MONITOR->m_size.y - 200 && pointerOnDesktop() ? desktopSpacesBar(MONITOR) : std::nullopt;
            const auto TILE    = BAR ? BAR->tileAt(pos) : std::nullopt;
            const auto SPACE   = TILE ? BAR->tiles[*TILE].workspace.lock() : nullptr;
            if (SPACE != m_hoverSpace.lock()) {
                m_hoverSpace = SPACE;
                damageDesktopMaps();
            }
            return false;
        }

        if (m_drag.kind != SDrag::DRAG_NONE) {
            dragMove(pos);
            return true;
        }

        // Another monitor's own, as long as no drag started here; and a window
        // pinned above the canvas is its own.
        if (!onCanvasMonitor(pos) || pinnedAt(pos))
            return false;

        const auto HOVER = windowAt(pos);
        if (HOVER != m_hover.lock()) {
            m_hover = HOVER;
            damage();
        }

        const auto BAR   = spacesBar();
        const auto TILE  = BAR ? BAR->tileAt(pos) : std::nullopt;
        const auto SPACE = TILE ? BAR->tiles[*TILE].workspace.lock() : nullptr;
        if (SPACE != m_hoverSpace.lock()) {
            m_hoverSpace = SPACE;
            damage();
        }

        // Swallowed so apps don't see a pointer over their real, off-view
        // positions and focus doesn't follow the mouse.
        return true;
    }

    void CCanvas::dragMove(const Vector2D& pos) {
        switch (m_drag.kind) {
            case SDrag::DRAG_NONE: break;
            case SDrag::DRAG_PAN:
                m_drag.moved = true;
                pan(pos - m_drag.last);
                break;
            case SDrag::DRAG_WINDOW: {
                if (!m_drag.moved && pos.distance(m_drag.start) < DRAG_SLOP)
                    return;
                m_drag.moved = true;

                // The group's bounds snap as one block against everything else.
                const Vector2D    D = (pos - m_drag.start) / scale();
                std::vector<CBox> others;
                for (const auto& window : canvasWindows())
                    if (std::ranges::none_of(m_drag.starts, [&](const auto& start) { return start.first.lock() == window; }))
                        others.push_back({window->position(Desktop::View::IGeometric::GEOMETRIC_GOAL), window->size(Desktop::View::IGeometric::GEOMETRIC_GOAL)});

                CBox bounds = m_drag.starts.front().second;
                for (const auto& [ref, box] : m_drag.starts) {
                    const double X0 = std::min(bounds.x, box.x), Y0 = std::min(bounds.y, box.y);
                    bounds          = {X0, Y0, std::max(bounds.x + bounds.w, box.x + box.w) - X0, std::max(bounds.y + bounds.h, box.y + box.h) - Y0};
                }
                const CBox PROPOSED = bounds.copy().translate(D);

                // SUPER turns snapping off, as ⌘ does on the Mac.
                Vector2D shift = D;
                m_guides.clear();
                if (!(mods() & HL_MODIFIER_META)) {
                    const auto SNAPPED = Arrange::snap(PROPOSED, others, scale(), viewCentre().pos());
                    shift              = D + (SNAPPED.box.pos() - PROPOSED.pos());
                    m_guides           = SNAPPED.guides;
                }

                for (const auto& [ref, box] : m_drag.starts)
                    if (const auto WINDOW = ref.lock())
                        moveWindow(WINDOW, box.pos() + shift);
                break;
            }
            case SDrag::DRAG_MINIMAP:
                if (const auto MAP = minimap())
                    centreOn(MAP->toCanvas(pos));
                break;
            case SDrag::DRAG_MARQUEE: {
                m_drag.moved   = true;
                m_drag.last    = pos;
                const auto BOX = *marquee();
                m_selected     = m_drag.base;
                for (const auto& window : canvasWindows())
                    if (!screenBox(window).intersection(BOX).empty() && !isSelected(window))
                        m_selected.emplace_back(window);
                damage();
                break;
            }
        }
        m_drag.last = pos;
    }

    bool CCanvas::onMouseButton(uint32_t button, bool pressed) {
        if (m_paused)
            return false;

        stopCoasting();

        if (!live()) {
            // At 100%, clicking a window that isn't fully on screen centres it,
            // unless you were already in it. The click itself goes to the app;
            // a drag (selecting, moving the window) doesn't count.
            if (button != BTN_LEFT)
                return false;

            const auto POS = pointer();
            if (pressed && pointerOnDesktop()) {
                // The desktop, as on the Mac: a workspace's tile goes there;
                // anywhere else zooms out.
                const auto MONITOR = monitorAt(POS);
                const auto BAR     = MONITOR ? desktopSpacesBar(MONITOR) : std::nullopt;
                if (BAR && BAR->box.containsPoint(POS)) {
                    if (const auto TILE = BAR->tileAt(POS))
                        if (const auto WORKSPACE = BAR->tiles[*TILE].workspace.lock(); WORKSPACE && WORKSPACE != MONITOR->m_activeWorkspace)
                            later([ref = PHLWORKSPACEREF{WORKSPACE}] {
                                if (const auto TARGET = ref.lock(); TARGET && !TARGET->inert())
                                    (void)Config::Actions::changeWorkspace(TARGET);
                            });
                    return true;
                }
                open(MONITOR);
                return live();
            }
            if (pressed) {
                const auto WINDOW = windowUnderPointer();
                m_press           = {POS, WINDOW, WINDOW && WINDOW == m_inWindow.lock()};
            } else if (const auto WINDOW = m_press.window.lock();
                       WINDOW && !m_press.wasFocused && POS.distance(m_press.pos) <= CLICK_SLOP && !fullyVisible(WINDOW) && !(m_viewPlaced && showsEnough(WINDOW)))
                glideLater(WINDOW, false);
            return false;
        }

        const auto POS = pointer();
        // A window pinned above the canvas takes its own clicks.
        if (m_drag.kind == SDrag::DRAG_NONE && pinnedAt(POS))
            return false;
        if (pressed)
            interruptDive();

        // On another monitor, the click is that monitor's, and this canvas
        // closes: it has the keyboard while it's up.
        if (!onCanvasMonitor(POS) && m_drag.kind == SDrag::DRAG_NONE) {
            if (pressed)
                close();
            return false;
        }

        if (m_state == STATE_GLIDING)
            return true;

        if (!pressed) {
            const auto DRAG = m_drag;
            m_drag          = {};
            m_guides.clear();
            damage();
            updateCursor();
            if (DRAG.kind == SDrag::DRAG_WINDOW && DRAG.moved) {
                for (const auto& [ref, box] : DRAG.starts)
                    if (const auto WINDOW = ref.lock())
                        noteUserMove(WINDOW);
                scheduleSave();
            }
            // A click (no drag) on a window dives into it.
            if (DRAG.kind == SDrag::DRAG_WINDOW && !DRAG.moved)
                if (const auto WINDOW = DRAG.window.lock())
                    glideTo(WINDOW);
            return true;
        }

        if (button == BTN_RIGHT) {
            close();
            return true;
        }

        if (button == BTN_MIDDLE || (button == BTN_LEFT && m_spaceHeld)) {
            m_drag = {.kind = SDrag::DRAG_PAN, .start = POS, .last = POS};
            updateCursor();
            return true;
        }

        if (button != BTN_LEFT)
            return true;

        // A press stops the camera where it is.
        if (m_animating)
            setCamera(m_camera);

        // On the workspaces bar: a tile goes to that workspace's canvas.
        if (const auto BAR = spacesBar(); BAR && BAR->box.containsPoint(POS)) {
            if (const auto TILE = BAR->tileAt(POS))
                switchTo(BAR->tiles[*TILE].workspace.lock());
            return true;
        }

        // On the minimap: the view centres there, and follows a drag.
        if (const auto MAP = minimap(); MAP && MAP->box.containsPoint(POS)) {
            m_drag = {.kind = SDrag::DRAG_MINIMAP, .start = POS, .last = POS};
            if (MAP->area.copy().expand(4).containsPoint(POS))
                centreOn(MAP->toCanvas(POS));
            return true;
        }

        const bool SHIFT  = mods() & HL_MODIFIER_SHIFT;
        const auto WINDOW = windowAt(POS);

        if (!WINDOW) {
            m_drag = {.kind = SDrag::DRAG_MARQUEE, .start = POS, .last = POS, .base = SHIFT ? m_selected : std::vector<PHLWINDOWREF>{}};
            if (!SHIFT)
                clearSelection();
            return true;
        }

        const bool GROUP = isSelected(WINDOW) && selection().size() > 1;

        if (showsClose(WINDOW) && closeButton(screenBox(WINDOW)).containsPoint(POS)) {
            closeWindows(GROUP ? selection() : std::vector<PHLWINDOW>{WINDOW});
            return true;
        }

        if (SHIFT) {
            // ⇧-click toggles the window in the selection.
            toggleSelected(WINDOW);
            return true;
        }

        if (!GROUP)
            clearSelection();
        const auto MOVING = GROUP ? selection() : std::vector<PHLWINDOW>{WINDOW};

        m_drag = {.kind = SDrag::DRAG_WINDOW, .start = POS, .last = POS, .window = WINDOW};
        for (const auto& window : MOVING) {
            m_drag.starts.emplace_back(window, CBox{window->position(Desktop::View::IGeometric::GEOMETRIC_GOAL), window->size(Desktop::View::IGeometric::GEOMETRIC_GOAL)});
            raise(window);
        }
        damage();
        return true;
    }

    bool CCanvas::onAxis(const IPointer::SAxisEvent& event) {
        if (m_paused || (live() && !onCanvasMonitor(pointer())))
            return false;
        // Fingers lifting (no distance) set a pan coasting, as on the Mac.
        const bool FINGERS = event.source == WL_POINTER_AXIS_SOURCE_FINGER;
        if (FINGERS && event.delta == 0) {
            if (showsCanvas() && !(mods() & HL_MODIFIER_META)) {
                const auto NOW = std::chrono::steady_clock::now();
                std::erase_if(m_coast.recent, [&](const auto& sample) { return NOW - sample.first > COAST_WINDOW; });
                Vector2D moved;
                for (const auto& [at, delta] : m_coast.recent)
                    moved = moved + delta;
                const double SPAN = m_coast.recent.empty() ? 0 : std::chrono::duration<double>(NOW - m_coast.recent.front().first).count();
                m_coast.recent.clear();
                if (SPAN > 0.008 && (moved / SPAN).size() > COAST_MIN) {
                    m_coast = {.velocity = moved / SPAN, .last = NOW, .active = true};
                    wantFrame();
                    damage();
                } else if (live())
                    scrollMayEnd(80); // no momentum to follow: the scroll is over
            }
            return live();
        }
        // Scrolling again catches a coasting canvas (the gesture's own speed is kept).
        m_coast.active = false;
        interruptDive();
        if (m_state == STATE_GLIDING)
            return true;

        if (!live()) {
            // Scrolling on the empty desktop starts moving around the canvas.
            if (!pointerOnDesktop())
                return false;
            openAt100();
            return live();
        }

        const bool WHEEL    = event.source == WL_POINTER_AXIS_SOURCE_WHEEL;
        const bool VERTICAL = event.axis == WL_POINTER_AXIS_VERTICAL_SCROLL;

        if (mods() & HL_MODIFIER_META) {
            // SUPER + scroll zooms around the pointer, as ⌘ + scroll on the Mac.
            if (VERTICAL)
                zoomBy(std::exp(-event.delta * (WHEEL ? WHEEL_ZOOM : FINGER_ZOOM)), pointer());
            return true;
        }

        const double   AMOUNT = -event.delta * (WHEEL ? WHEEL_PAN : 1.0);
        const Vector2D DELTA  = VERTICAL ? Vector2D{0.0, AMOUNT} : Vector2D{AMOUNT, 0.0};
        pan(DELTA);
        if (FINGERS) {
            m_coast.recent.emplace_back(std::chrono::steady_clock::now(), DELTA);
            scrollMayEnd(0); // over when the fingers lift
        } else
            scrollMayEnd(250); // a wheel's ticks have no end: a pause is it
        return true;
    }

    void CCanvas::scrollMayEnd(int ms) {
        // As the Mac's: a scroll that moved the view is over when its
        // momentum ends, or the fingers lift with none to follow, or a wheel
        // pauses. 0: not yet.
        if (!g_pCompositor || !g_pCompositor->m_wlEventLoop)
            return;
        if (!m_scrollEndTimer)
            m_scrollEndTimer = wl_event_loop_add_timer(
                g_pCompositor->m_wlEventLoop,
                [](void* data) {
                    sc<CCanvas*>(data)->scrollEnded();
                    return 0;
                },
                this);
        wl_event_source_timer_update(m_scrollEndTimer, ms);
    }

    void CCanvas::scrollEnded() {
        // A scroll at 100% that left windows cut off by the screen's edges:
        // the view moves on a little, to where they're whole or out of sight.
        if (!live() || m_state != STATE_OVERVIEW || m_animating || m_coast.active || std::abs(m_camera.scale - 1.0) > 0.001 || m_drag.kind != SDrag::DRAG_NONE)
            return;
        const SCamera TARGET = snappedCamera();
        if (TARGET.origin.distance(m_camera.origin) < 0.5)
            return;
        Log::info("scroll ended: view snapped by {:.0f}, {:.0f}", m_camera.origin.x - TARGET.origin.x, m_camera.origin.y - TARGET.origin.y);
        animateTo(TARGET, STATE_OVERVIEW, 0.25);
    }

    SCamera CCanvas::snappedCamera() const {
        // The view at 100%, moved by the least that leaves the fewest windows
        // cut off by the screen's edges, and at least one whole. Each move
        // tried puts the edge of a window on screen a gap in from the
        // screen's, which (windows being a gap apart) also takes the next one
        // just out of sight, or centres a window with less than that to spare
        // (one filling the screen, say). None further than half the screen:
        // you scrolled here, so the view stays near.
        const CBox        SCREEN = usableArea();
        std::vector<CBox> frames;
        for (const auto& window : canvasWindows())
            if (!Fullscreen::controller()->isFullscreen(window))
                frames.push_back(screenBox(window).translate(-SCREEN.pos()));
        const CBox VIEW{0, 0, SCREEN.w, SCREEN.h};
        const auto VISIBLE = [&](const CBox& r) { return r.intersection(VIEW); };
        const auto SEEN    = [&](const CBox& r) {
            const CBox V = VISIBLE(r);
            return V.w > 0 && V.h > 0;
        };
        const auto WHOLE = [&](const CBox& r) { return r.x >= VIEW.x && r.y >= VIEW.y && r.x + r.w <= VIEW.w && r.y + r.h <= VIEW.h; };
        std::vector<CBox> shown;
        for (const auto& r : frames)
            if (SEEN(r))
                shown.push_back(r);
        if (std::ranges::all_of(shown, WHOLE))
            return m_camera;
        // Every move tried is scored against every window it could bring on
        // screen, so both sets are kept to the few nearest the screen's
        // centre: a client mapping thousands of windows here must not stall
        // the compositor when a scroll ends.
        constexpr size_t MAX_ALIGNED = 12;
        constexpr size_t MAX_SCORED  = 64;
        const auto       NEAREST     = [&](std::vector<CBox>& boxes, size_t limit) {
            if (boxes.size() <= limit)
                return;
            const Vector2D CENTRE = VIEW.middle();
            // Those on screen first, so the ones moves are made for are scored too.
            std::ranges::sort(boxes, {}, [&](const CBox& r) { return std::pair{!SEEN(r), r.middle().distanceSq(CENTRE)}; });
            boxes.resize(limit);
        };
        NEAREST(shown, MAX_ALIGNED);
        // No move goes further than half the screen, so only these can come into sight.
        const CBox REACH{-VIEW.w / 2, -VIEW.h / 2, VIEW.w * 2, VIEW.h * 2};
        std::erase_if(frames, [&](const CBox& r) {
            const CBox V = r.intersection(REACH);
            return V.w <= 0 || V.h <= 0;
        });
        NEAREST(frames, MAX_SCORED);
        const double G = Arrange::GAP;
        // Moves along one side that line a window up with the screen (`from`, `to`: its edges).
        const auto MOVES = [G](double from, double to, double length) {
            const double SPARE = length - (to - from);
            return SPARE < 2 * G ? std::vector<double>{G - from, length - G - to, SPARE / 2 - from} : std::vector<double>{G - from, length - G - to};
        };
        std::vector<double> xs{0}, ys{0};
        for (const auto& r : shown) {
            for (const double M : MOVES(r.x, r.x + r.w, VIEW.w))
                if (std::abs(M) <= VIEW.w / 2)
                    xs.push_back(M);
            for (const double M : MOVES(r.y, r.y + r.h, VIEW.h))
                if (std::abs(M) <= VIEW.h / 2)
                    ys.push_back(M);
        }
        for (auto* moves : {&xs, &ys}) {
            std::vector<double> once;
            for (const double M : *moves)
                if (std::ranges::find(once, M) == once.end())
                    once.push_back(M);
            *moves = std::move(once);
        }
        // How cut off a window is along one side: 0 whole or out of sight,
        // 0.5 half on screen. One too big for the screen that way counts as whole.
        const auto CUT = [](double visible, double length, double screen) {
            if (length <= 0 || length > screen)
                return 0.0;
            const double F = std::max(0.0, std::min(visible / length, 1.0));
            return std::min(F, 1 - F);
        };
        // Lower is better: none whole, then how much is cut off and how far the view moves.
        const auto COST = [&](double dx, double dy) {
            bool   whole = false;
            double cuts  = 0;
            for (const auto& r : frames) {
                const CBox S = r.copy().translate({dx, dy});
                // Out of sight, just touching the screen's edge included.
                if (!SEEN(S))
                    continue;
                const CBox V = VISIBLE(S);
                whole        = whole || WHOLE(S);
                cuts += CUT(V.w, S.w, VIEW.w) + CUT(V.h, S.h, VIEW.h);
            }
            // Of two that leave as much cut off, the shorter move.
            return std::pair{!whole, cuts + 0.5 * (std::abs(dx) / VIEW.w + std::abs(dy) / VIEW.h)};
        };
        double dxBest = 0, dyBest = 0;
        auto   best   = COST(0, 0);
        for (const double DX : xs) {
            for (const double DY : ys) {
                const auto C = COST(DX, DY);
                if ((!C.first && best.first) || (C.first == best.first && C.second < best.second - 0.001)) {
                    best   = C;
                    dxBest = DX;
                    dyBest = DY;
                }
            }
        }
        // Windows moving by (dx, dy) on screen is the view moving the other way.
        return {(m_camera.origin - Vector2D{dxBest, dyBest} / m_camera.scale).round(), 1.0};
    }

    void CCanvas::coast() {
        if (!m_coast.active)
            return;
        if (!showsCanvas()) {
            stopCoasting();
            return;
        }
        const auto   NOW     = std::chrono::steady_clock::now();
        const double SECONDS = std::chrono::duration<double>(NOW - m_coast.last).count();
        m_coast.last         = NOW;
        m_coast.velocity     = m_coast.velocity * std::pow(COAST_DECAY, SECONDS * 1000.0);
        if (m_coast.velocity.size() < COAST_MIN / 3) {
            stopCoasting();
            scrollEnded();
            return;
        }
        // pan() would forget the way back, as for any pan; the camera moves here.
        cameraMovedByUser();
        setCamera({m_camera.origin - m_coast.velocity * SECONDS / m_camera.scale, m_camera.scale});
    }

    void CCanvas::stopCoasting() {
        m_coast.active = false;
        m_coast.recent.clear();
    }

    void CCanvas::updateCursor() {
        // On the canvas, as on the Mac: an arrow, an open hand while Space is
        // held, a closed one while panning. Elsewhere, the app's.
        std::string shape;
        if (showsCanvas())
            shape = m_drag.kind == SDrag::DRAG_PAN ? "grabbing" : m_spaceHeld ? "grab" : "left_ptr";
        if (shape == m_cursor)
            return;
        m_cursor = shape;
        if (shape.empty())
            Pointer::Cursor::overrideController->unsetOverride(Pointer::Cursor::CURSOR_OVERRIDE_SPECIAL_ACTION);
        else
            Pointer::Cursor::overrideController->setOverride(shape, Pointer::Cursor::CURSOR_OVERRIDE_SPECIAL_ACTION);
    }

    bool CCanvas::onPinchBegin() {
        m_pinchScale = 1.0;
        if (m_paused || (live() && !onCanvasMonitor(pointer())))
            return false;
        stopCoasting();
        interruptDive();

        if (m_state == STATE_GLIDING)
            return true;

        if (live()) {
            m_pinching = true;
            return true;
        }

        if (pointerOnDesktop()) {
            openAt100();
            m_pinching = live();
            return m_pinching;
        }

        // ALT + pinching in anywhere opens the canvas, as ⌥ + pinch on the Mac.
        m_altPinch = mods() & HL_MODIFIER_ALT;
        return m_altPinch;
    }

    bool CCanvas::onPinchUpdate(double pinchScale) {
        if (m_altPinch) {
            if (pinchScale < ALT_PINCH) {
                m_altPinch = false;
                open();
            }
            return true;
        }

        if (!m_pinching)
            return m_state == STATE_GLIDING;

        zoomBy(pinchScale / m_pinchScale, pointer());
        m_pinchScale = pinchScale;
        return true;
    }

    bool CCanvas::onPinchEnd() {
        const bool OURS = m_pinching || m_altPinch;
        m_pinching      = false;
        m_altPinch      = false;
        return OURS;
    }

    bool CCanvas::onKey(uint32_t keycode, bool pressed) {
        if (!pressed) {
            if (keycode == KEY_SPACE) {
                m_spaceHeld = false;
                updateCursor();
            }
            const auto IT = std::ranges::find(m_swallowedKeys, keycode);
            if (IT == m_swallowedKeys.end())
                return false;
            m_swallowedKeys.erase(IT);
            return true;
        }

        if (!live())
            return false;
        // A glide from 100% leaves the keyboard with apps, as on the Mac:
        // typing goes on into the window you're in.
        if (m_state == STATE_GLIDING && !m_diving)
            return false;

        stopCoasting();
        const auto MODS = mods();
        if (m_state != STATE_GLIDING && handleCanvasKey(keycode, MODS)) {
            m_swallowedKeys.push_back(keycode);
            updateCursor();
            return true;
        }

        // Other chords stay keybinds: the toggle, hops (which chain mid-glide).
        if (MODS & (HL_MODIFIER_META | HL_MODIFIER_ALT | HL_MODIFIER_CTRL))
            return false;

        m_swallowedKeys.push_back(keycode);
        return true;
    }

    bool CCanvas::handleCanvasKey(uint32_t keycode, uint32_t mods) {
        const bool SUPER = mods & HL_MODIFIER_META;
        const bool PLAIN = !(mods & (HL_MODIFIER_META | HL_MODIFIER_ALT | HL_MODIFIER_CTRL));

        if (PLAIN) {
            const double SCALE = m_animating ? m_to.scale : m_camera.scale;
            switch (keycode) {
                case KEY_ESC:
                    // The selection first, then back to 100%.
                    if (!selection().empty())
                        clearSelection();
                    else
                        close();
                    return true;
                case KEY_ENTER:
                case KEY_KPENTER: {
                    // Into the highlighted window, or the top one.
                    auto window = m_hover.lock();
                    if (!window || !isCanvasWindow(window)) {
                        const auto WINDOWS = canvasWindows();
                        window             = WINDOWS.empty() ? nullptr : WINDOWS.back();
                    }
                    if (window)
                        glideTo(window, true);
                    else
                        close();
                    return true;
                }
                case KEY_LEFT: hop(DIRECTION_LEFT); return true;
                case KEY_RIGHT: hop(DIRECTION_RIGHT); return true;
                case KEY_UP: hop(DIRECTION_UP); return true;
                case KEY_DOWN: hop(DIRECTION_DOWN); return true;
                case KEY_SPACE: m_spaceHeld = true; return true;
                case KEY_0: fit(); return true;
                case KEY_1: zoomTo(1.0); return true;
                case KEY_MINUS: zoomTo(SCALE / 1.5); return true;
                case KEY_EQUAL: zoomTo(SCALE * 1.5); return true;
                case KEY_T: tidy(); return true;
                default: return false;
            }
        }

        // SUPER plays ⌘'s part.
        if (SUPER && keycode == KEY_A) {
            selectAll();
            return true;
        }
        if (SUPER && keycode == KEY_W) {
            // The selection if there is one, otherwise the window under the pointer.
            auto windows = selection();
            if (windows.empty())
                if (const auto HOVER = m_hover.lock(); HOVER && isCanvasWindow(HOVER))
                    windows = {HOVER};
            if (!windows.empty())
                closeWindows(windows);
            return true;
        }
        return false;
    }

    void CCanvas::onFocus(PHLWINDOW window, Desktop::eFocusReason reason) {
        // Keyboard focus (binds, Alt-Tab, a window closing) centres a window
        // that isn't fully on screen, once focus settles. Clicks are handled
        // on release; focus that follows the mouse never moves the canvas.
        if (reason != Desktop::FOCUS_REASON_FFM)
            m_inWindow = window;
        if (m_paused || live() || reason == Desktop::FOCUS_REASON_FFM || reason == Desktop::FOCUS_REASON_CLICK || std::chrono::steady_clock::now() < m_settledAt ||
            !g_pCompositor || !g_pCompositor->m_wlEventLoop)
            return;
        if (!m_focusTimer)
            m_focusTimer = wl_event_loop_add_timer(
                g_pCompositor->m_wlEventLoop,
                [](void* data) {
                    sc<CCanvas*>(data)->focusSettled();
                    return 0;
                },
                this);
        wl_event_source_timer_update(m_focusTimer, FOCUS_SETTLE_MS);
    }

    bool CCanvas::pinnedAt(const Vector2D& pos) const {
        const auto MONITOR = m_monitor.lock();
        for (const auto& window : Desktop::windowState()->windows())
            if (window->m_isMapped && window->m_pinned && !window->isHidden() && window->m_monitor.lock() == MONITOR &&
                CBox{window->position(Desktop::View::IGeometric::GEOMETRIC_GOAL), window->size(Desktop::View::IGeometric::GEOMETRIC_GOAL)}.containsPoint(pos))
                return true;
        return false;
    }

    bool CCanvas::showsEnough(const PHLWINDOW& window) {
        SOnMonitor here{*this, window->m_monitor.lock()};
        const CBox SHOWING = screenBox(window).intersection(usableArea());
        return SHOWING.w >= PARKED_SHOWING && SHOWING.h >= PARKED_SHOWING;
    }

    void CCanvas::focusSettled() {
        const auto WINDOW = Desktop::focusState()->window();
        if (m_paused || live() || !WINDOW || std::chrono::steady_clock::now() < m_settledAt || !offItsScreen(WINDOW))
            return;
        // Partly on screen, in a view you put there: it's the one you clicked, not one to go to.
        if (m_viewPlaced && showsEnough(WINDOW)) {
            Log::info("view placed by you: {} focused where it is", logName(WINDOW));
            return;
        }
        if (m_autoCentre) {
            glideTo(WINDOW, true);
            return;
        }
        // Auto-centre off means the canvas stays put, even for a window
        // all but off screen; say where it went instead (once).
        bool GONE = false;
        {
            SOnMonitor here{*this, WINDOW->m_monitor.lock()};
            const CBox SHOWING = screenBox(WINDOW).intersection(usableArea());
            GONE               = SHOWING.w < PARKED_SHOWING || SHOWING.h < PARKED_SHOWING;
        }
        if (GONE && m_offscreenHint.lock() != WINDOW) {
            m_offscreenHint = WINDOW;
            Toast::show(std::format("{} is off-screen · Alt+` to find it", appName(WINDOW)));
        }
    }
}
