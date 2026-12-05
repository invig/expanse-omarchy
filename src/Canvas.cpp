#define WLR_USE_UNSTABLE

#include "Canvas.hpp"
#include "Log.hpp"
#include "HotCorner.hpp"
#include "Mode.hpp"
#include "Later.hpp"

#include <dlfcn.h>

#include <hyprland/src/Compositor.hpp>
#include <hyprland/src/desktop/rule/windowRule/WindowRuleApplicator.hpp>
#include <hyprland/src/config/shared/actions/ConfigActions.hpp>
#include <hyprland/src/config/ConfigValue.hpp>
#include <hyprland/src/debug/log/Logger.hpp>
#include <hyprland/src/desktop/Workspace.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/desktop/view/Group.hpp>
#include <hyprland/src/desktop/view/WLSurface.hpp>
#include <hyprland/src/desktop/view/Window.hpp>
#include <hyprland/src/layout/LayoutManager.hpp>
#include <hyprland/src/layout/target/Target.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/managers/input/InputManager.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/protocols/core/Compositor.hpp>
#include <hyprland/src/render/OpenGL.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/Texture.hpp>
#include <hyprland/src/state/MonitorState.hpp>

#include <wayland-server-core.h>

#include <algorithm>
#include <ctime>
#include <set>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <format>
#include <fstream>
#include <random>
#include <ranges>

namespace Expanse {

    using Desktop::View::IGeometric;

    // Timings and limits as on the Mac.
    constexpr double CAMERA_SECONDS     = 0.22; // zooming out, zoom keys, fit
    constexpr double DIVE_SECONDS       = 0.18; // from the canvas into a window, or back
    constexpr double HOP_SECONDS        = 0.30; // at 100%
    constexpr double PAN_SECONDS        = 0.25; // on the canvas, following the highlight
    constexpr int    BACK_FROM_FULLSCREEN_MS = 400; // for Hyprland to put a window back in its box
    constexpr auto   BURST              = std::chrono::seconds(3); // an app's windows opening together (a session coming back)
    constexpr int    ARRIVALS_MS        = 250; // new windows opening one after another count as one arrival
    constexpr double FIT_INSET          = 80.0; // canvas px around everything, when fitting
    constexpr double MIN_SCALE          = 0.03;
    constexpr double MAX_SCALE          = 1.5;
    constexpr double CLOSE_SIZE         = 26.0;
    constexpr double CLOSE_INSET        = 10.0;
    constexpr double CLOSE_MIN_WIDTH    = 220.0; // narrower on screen, a window shows no ×
    constexpr Vector2D MINIMAP_SIZE     = {208.0, 136.0};
    constexpr double   MINIMAP_MARGIN   = 16.0;
    constexpr auto     TEXT_SETTLE      = std::chrono::milliseconds(150); // still this long, labels are made at their size
    // A surface you could see: drawn at least this opaque, after its
    // alpha-modifier and hyprland-surface opacity, over at least one in
    // VISIBLE_SHARE of the pixels sampled from SAMPLED_ROWS of its buffer,
    // and over MIN_VISIBLE_PIXELS of it in all.
    constexpr float    MIN_VISIBLE_ALPHA  = 0.2F;
    constexpr size_t   VISIBLE_SHARE      = 64;
    constexpr double   MIN_VISIBLE_PIXELS = 16.0 * 16.0;
    constexpr int      SAMPLED_ROWS       = 128;

    // Omarchy's theme says whether it's light (colors.toml's mode, or the
    // older light.mode marker beside it).
    static bool themeIsLight() {
        const char* STATE = std::getenv("XDG_STATE_HOME");
        const char* HOME  = std::getenv("HOME");
        const std::string THEME = STATE && *STATE ? std::string{STATE} + "/omarchy/current/theme" : HOME ? std::string{HOME} + "/.local/state/omarchy/current/theme" : "";
        if (THEME.empty())
            return false;
        if (std::ifstream{THEME + "/light.mode"})
            return true;
        std::ifstream colors{THEME + "/colors.toml"};
        for (std::string line; std::getline(colors, line);) {
            std::erase_if(line, [](char c) { return c == ' ' || c == '\t' || c == '\'' || c == '"'; });
            if (line == "mode=light")
                return true;
        }
        return false;
    }

    static double easeOutCubic(double t) {
        return 1.0 - std::pow(1.0 - t, 3.0);
    }

    // Moves the canvas point at the centre of the view in a straight line while
    // the scale changes geometrically, so a zoom feels the same at every depth.
    static SCamera mix(const SCamera& a, const SCamera& b, double t, const Vector2D& view) {
        const double   scale   = std::exp(std::lerp(std::log(a.scale), std::log(b.scale), t));
        const Vector2D centreA = a.origin + view / (2.0 * a.scale);
        const Vector2D centreB = b.origin + view / (2.0 * b.scale);
        const Vector2D centre  = centreA + (centreB - centreA) * t;
        return {centre - view / (2.0 * scale), scale};
    }

    // Where the window is on the canvas: its goal, so a window still animating
    // in (or moving) is arranged by where it's going.
    static CBox canvasBox(const PHLWINDOW& window) {
        return {window->position(IGeometric::GEOMETRIC_GOAL), window->size(IGeometric::GEOMETRIC_GOAL)};
    }

    // Where it's drawn this frame, mid-animation included.
    static CBox drawnBox(const PHLWINDOW& window) {
        return {window->position(IGeometric::GEOMETRIC_CURRENT), window->size(IGeometric::GEOMETRIC_CURRENT)};
    }

    static CBox unite(const CBox& a, const CBox& b) {
        const double X0 = std::min(a.x, b.x), Y0 = std::min(a.y, b.y);
        return {X0, Y0, std::max(a.x + a.w, b.x + b.w) - X0, std::max(a.y + a.h, b.y + b.h) - Y0};
    }

    static std::string jsonEscape(const std::string& text) {
        std::string out;
        out.reserve(text.size());
        for (const char c : text) {
            if (c == '"' || c == '\\')
                out += '\\';
            if (sc<unsigned char>(c) < 0x20)
                continue;
            out += c;
        }
        return out;
    }

    // Keyboard glides replace Hyprland's movefocus, which carries the pointer
    // onto the window it focuses (unless cursor:no_warps), so focus that
    // follows the mouse doesn't snap back to whatever slid under the pointer.
    // Mirrors its switchToWindow(), which plugins can't call.
    static void focusLikeMoveFocus(PHLWINDOW window) {
        static auto PNOWARPS     = CConfigValue<Config::INTEGER>("cursor:no_warps");
        static auto PFOLLOWMOUSE = CConfigValue<Config::INTEGER>("input:follow_mouse");

        if (const auto LAST = Desktop::focusState()->window(); LAST && !*PNOWARPS)
            LAST->m_relativeCursorCoordsOnLastWarp = g_pInputManager->getMouseCoordsInternal() - LAST->layoutBox().pos();

        Desktop::focusState()->fullWindowFocus(window, Desktop::FOCUS_REASON_KEYBIND);
        window->warpCursor();

        if (*PNOWARPS == 0 || *PFOLLOWMOUSE < 2) {
            g_pInputManager->m_forcedFocus = window;
            g_pInputManager->simulateMouseMovement();
            g_pInputManager->m_forcedFocus.reset();
        }
    }

    // What Hyprland draws of a surface: the part of its buffer (in buffer
    // pixels) left by the viewport's crop and the hyprland-surface visible
    // region, and how opaque. None when it draws none of it.
    struct SDrawn {
        SP<::Render::ITexture> texture;
        CRegion                region;
        float                  alpha = 1.F;
    };

    static std::optional<SDrawn> drawnPart(const SP<CWLSurfaceResource>& surface) {
        const auto HL = surface ? Desktop::View::CWLSurface::fromResource(surface) : nullptr;
        if (!HL || !surface->m_mapped || !surface->m_current.texture || !surface->m_current.texture->ok())
            return std::nullopt;

        SDrawn drawn{.texture = surface->m_current.texture, .alpha = HL->m_alphaModifier * HL->m_overallOpacity};
        if (drawn.alpha < MIN_VISIBLE_ALPHA)
            return std::nullopt;

        const auto&    STATE = surface->m_current;
        const Vector2D SIZE  = drawn.texture->m_size;
        drawn.region         = CBox{{}, SIZE};
        if (STATE.viewport.hasSource) {
            const Vector2D TRANSFORMED = STATE.transform % 2 == 1 ? Vector2D{SIZE.y, SIZE.x} : SIZE;
            drawn.region.intersect(
                CRegion{STATE.viewport.source}.scale(STATE.scale).transform(Math::wlTransformToHyprutils(Math::invertTransform(STATE.transform)), TRANSFORMED.x, TRANSFORMED.y));
        }
        if (!HL->m_visibleRegion.empty())
            drawn.region.intersect(HL->m_visibleRegion);
        if (drawn.region.empty())
            return std::nullopt;
        return drawn;
    }

    // Whether enough of `drawn` has pixels you could see. The buffer's alpha
    // is read back from the texture Hyprland draws, which 0.56 makes a
    // GL_TEXTURE_2D for shm and dmabuf buffers alike, a row at a time over
    // SAMPLED_ROWS rows, placed afresh each time so a client can't paint
    // only the rows that are read. Any doubt counts as not drawn.
    static bool paintsPixels(const SDrawn& drawn) {
        const auto& TEXTURE = drawn.texture;
        const int   W = sc<int>(std::lround(TEXTURE->m_size.x)), H = sc<int>(std::lround(TEXTURE->m_size.y));
        if (W <= 0 || H <= 0)
            return false;
        if (TEXTURE->m_opaque || TEXTURE->m_type == ::Render::TEXTURE_RGBX) {
            double area = 0.0;
            for (const auto& rect : drawn.region.getRects())
                area += sc<double>(rect.x2 - rect.x1) * (rect.y2 - rect.y1);
            return area >= MIN_VISIBLE_PIXELS;
        }
        if (TEXTURE->m_type != ::Render::TEXTURE_RGBA || !::Render::GL::g_pHyprOpenGL || !TEXTURE->m_texID)
            return false;

        static std::minstd_rand                                       random{std::random_device{}()};
        const double                                                  JITTER = std::uniform_real_distribution<double>{0.0, 1.0}(random);
        std::vector<std::pair<int, std::vector<std::pair<int, int>>>> rows; // y, and the spans of it drawn
        size_t                                                        sampled = 0;
        const int                                                     ROWS    = std::min(H, SAMPLED_ROWS);
        for (int k = 0; k < ROWS; ++k) {
            const int                        Y = std::min(H - 1, sc<int>((k + JITTER) * H / ROWS));
            std::vector<std::pair<int, int>> spans;
            for (const auto& rect : drawn.region.copy().intersect(CBox{0.0, sc<double>(Y), sc<double>(W), 1.0}).getRects()) {
                const int X0 = std::clamp<int>(rect.x1, 0, W), X1 = std::clamp<int>(rect.x2, 0, W);
                if (X1 <= X0)
                    continue;
                spans.emplace_back(X0, X1);
                sampled += X1 - X0;
            }
            if (!spans.empty())
                rows.emplace_back(Y, std::move(spans));
        }
        if (sampled == 0)
            return false;
        // Each sampled row stands for H / ROWS of them.
        const size_t NEEDED = std::max({sc<size_t>(1), sampled / VISIBLE_SHARE, sc<size_t>(std::ceil(MIN_VISIBLE_PIXELS * ROWS / H))});
        if (NEEDED > sampled)
            return false;

        const auto clearErrors = [] {
            for (int i = 0; i < 16 && glGetError() != GL_NO_ERROR; ++i) {}
        };

        ::Render::GL::g_pHyprOpenGL->makeEGLCurrent();
        clearErrors();

        GLint readFramebuffer = 0, packBuffer = 0, packAlignment = 4, packRowLength = 0;
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFramebuffer);
        glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &packBuffer);
        glGetIntegerv(GL_PACK_ALIGNMENT, &packAlignment);
        glGetIntegerv(GL_PACK_ROW_LENGTH, &packRowLength);

        GLuint framebuffer = 0;
        glGenFramebuffers(1, &framebuffer);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, TEXTURE->m_texID, 0);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glPixelStorei(GL_PACK_ROW_LENGTH, 0);

        size_t seen = 0;
        if (glGetError() == GL_NO_ERROR && glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
            GLint componentType = GL_UNSIGNED_NORMALIZED;
            glGetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &componentType);
            const bool           FLOAT = componentType == GL_FLOAT;
            std::vector<uint8_t> bytes(FLOAT ? 0 : sc<size_t>(W) * 4);
            std::vector<float>   floats(FLOAT ? sc<size_t>(W) * 4 : 0);
            for (const auto& [Y, spans] : rows) {
                if (FLOAT)
                    glReadPixels(0, Y, W, 1, GL_RGBA, GL_FLOAT, floats.data());
                else
                    glReadPixels(0, Y, W, 1, GL_RGBA, GL_UNSIGNED_BYTE, bytes.data());
                if (glGetError() != GL_NO_ERROR) {
                    seen = 0;
                    break;
                }
                for (const auto& [X0, X1] : spans)
                    for (int x = X0; x < X1; ++x)
                        if ((FLOAT ? floats[x * 4 + 3] : bytes[x * 4 + 3] / 255.F) * drawn.alpha >= MIN_VISIBLE_ALPHA)
                            ++seen;
                if (seen >= NEEDED)
                    break;
            }
        }

        glBindFramebuffer(GL_READ_FRAMEBUFFER, readFramebuffer);
        glDeleteFramebuffers(1, &framebuffer);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, packBuffer);
        glPixelStorei(GL_PACK_ALIGNMENT, packAlignment);
        glPixelStorei(GL_PACK_ROW_LENGTH, packRowLength);
        clearErrors();
        return seen >= NEEDED;
    }

    static bool drawsVisibly(const SP<CWLSurfaceResource>& surface) {
        const auto DRAWN = drawnPart(surface);
        return DRAWN && paintsPixels(*DRAWN);
    }

    bool takesFocus(const PHLWINDOW& window) {
        const auto ROOT = window ? window->resource() : nullptr;
        if (!ROOT)
            return false;
        bool takes = false;
        ROOT->breadthfirst(
            [&takes](SP<CWLSurfaceResource> surface, const Vector2D&, void*) {
                takes = takes || (!surface->m_current.effectiveInputRegion().empty() && drawsVisibly(surface));
            },
            nullptr);
        return takes;
    }

    std::string appName(const PHLWINDOW& window) {
        std::string name = window->m_class;
        if (const auto DOT = name.rfind('.'); DOT != std::string::npos && DOT + 1 < name.size())
            name = name.substr(DOT + 1);
        if (!name.empty())
            name[0] = std::toupper(sc<unsigned char>(name[0]));
        return name.empty() ? window->m_title : name;
    }

    bool sizesItself(const PHLWINDOW& window) {
        // Apps whose window follows a display somewhere else (a VM, a remote
        // desktop): they size it to match, and resizing it makes them change
        // that display's resolution. Their size is left alone, and whatever
        // size they choose is theirs.
        static const std::set<std::string> APPS = {
            "virt-manager", "remote-viewer", "virt-viewer", "org.gnome.boxes", "virtualbox machine", "virtualboxvm", "vmware", "vmplayer", "org.remmina.remmina",
            "org.gnome.connections", "com.moonlight_stream.moonlight", "xfreerdp", "wlfreerdp", "sdl-freerdp", "vncviewer", "org.kde.krdc", "rustdesk", "anydesk",
            "looking-glass-client",
        };
        std::string app = window->m_initialClass;
        std::ranges::transform(app, app.begin(), [](unsigned char c) { return std::tolower(c); });
        return APPS.contains(app) || app.starts_with("qemu");
    }

    std::string logName(const PHLWINDOW& window) {
        return window ? std::format("{}[0x{:x}]", window->m_initialClass, reinterpret_cast<uintptr_t>(window.get())) : "-";
    }

    bool isDialog(const PHLWINDOW& window) {
        // The canvas never covers these, as on the Mac it never covers
        // another app's dialog: a dialog, a password prompt (a polkit agent's,
        // pinentry's, the keyring's), or a window pinned above every other.
        if (window->parent() || window->isModal() || window->m_pinned)
            return true;
        std::string app = window->m_initialClass;
        std::ranges::transform(app, app.begin(), [](unsigned char c) { return std::tolower(c); });
        return app.contains("polkit") || app.contains("pinentry") || app == "gcr-prompter";
    }

    std::optional<eDirection> parseDirection(const std::string& text) {
        if (text == "left" || text == "l")
            return DIRECTION_LEFT;
        if (text == "right" || text == "r")
            return DIRECTION_RIGHT;
        if (text == "up" || text == "u")
            return DIRECTION_UP;
        if (text == "down" || text == "d")
            return DIRECTION_DOWN;
        return std::nullopt;
    }

    // MARK: Modes

    void CCanvas::toggle() {
        if (m_paused) {
            resume();
            return;
        }
        switch (m_state) {
            case STATE_IDLE: open(); break;
            case STATE_OPENING:
            case STATE_OVERVIEW: close(); break;
            case STATE_GLIDING: break;
        }
    }

    bool CCanvas::begin(PHLMONITOR monitor) {
        if (m_paused)
            return false;
        const auto MONITOR = monitor ? monitor : Desktop::focusState()->monitor();
        // Only a workspace in Expanse's layout is a canvas; any other keeps its own.
        if (!MONITOR || !MONITOR->m_activeWorkspace || !Mode::isExpanse(MONITOR->m_activeWorkspace))
            return false;

        m_monitor   = MONITOR;
        m_workspace = MONITOR->m_activeWorkspace;
        m_light     = themeIsLight();
        m_diving    = false;
        m_target.reset();
        m_hoverSpace.reset();
        m_selected.clear();
        m_drag = {};
        m_guides.clear();
        leaveFullscreen();
        floatTiledWindows();
        m_camera = homeCamera();
        return true;
    }

    void CCanvas::open(PHLMONITOR monitor) {
        if (m_state == STATE_OVERVIEW) {
            animateTo(fitCamera(OVERVIEW_MAX_SCALE), STATE_OVERVIEW, CAMERA_SECONDS);
            return;
        }
        if (live() || !begin(monitor))
            return;

        // As on the Mac, only the window the pointer moves onto is ringed.
        m_hover.reset();
        m_returnCamera = m_camera;
        animateTo(fitCamera(OVERVIEW_MAX_SCALE), STATE_OPENING, CAMERA_SECONDS);
    }

    void CCanvas::openAt100() {
        if (live() || !begin())
            return;

        m_hover.reset();
        m_returnCamera.reset();
        m_animating = false;
        m_state     = STATE_OVERVIEW;
        damage();
    }

    void CCanvas::close() {
        if (m_state != STATE_OPENING && m_state != STATE_OVERVIEW)
            return;

        m_target.reset();
        m_selected.clear();
        // Straight back where you were, unless you've moved around since zooming out.
        m_diving = true;
        animateTo(m_returnCamera.value_or(centredOn(viewCentre().pos(), 1.0)), STATE_GLIDING, DIVE_SECONDS);
    }

    void CCanvas::glideTo(PHLWINDOW window, bool fromKeyboard) {
        if (!window)
            return;

        const bool FROMIDLE = !live();
        // On the window's own monitor, which isn't always the focused one,
        // until the glide has started there.
        std::optional<SOnMonitor> here;
        if (FROMIDLE) {
            here.emplace(*this, window->m_monitor.lock());
            if (!begin(window->m_monitor.lock()))
                return;
        }

        if (!isCanvasWindow(window))
            return;

        const double SECONDS = FROMIDLE || m_state == STATE_GLIDING ? HOP_SECONDS : DIVE_SECONDS;

        // Too big for the screen, it shrinks to fit; it grows back on a bigger one.
        fitToScreen(window);

        m_target       = window;
        m_hover        = window;
        m_fromKeyboard = fromKeyboard;
        // From the canvas, it stays drawn as you dive in; a hop on from a
        // glide is a hop.
        m_diving = !FROMIDLE && m_state != STATE_GLIDING;
        m_selected.clear();
        // On top for the whole glide, not only once it lands.
        raise(window);

        ++m_glides;
        if (!FROMIDLE && m_viewPlaced && std::abs(m_camera.scale - 1.0) < 0.001 && showsEnough(window)) {
            // You put the view here: the window you picked is on screen, and the view stays.
            Log::info("view placed by you: diving into {} where it is", logName(window));
            animateTo({m_camera.origin.round(), 1.0}, STATE_GLIDING, SECONDS);
            return;
        }
        m_viewPlaced = false;
        Log::info("glide to {}{}", logName(window), FROMIDLE ? (fromKeyboard ? " (keyboard focus)" : "") : " (picked on the canvas)");
        animateTo(cameraFor(window), STATE_GLIDING, SECONDS);
    }

    void CCanvas::glideLater(PHLWINDOW window, bool fromKeyboard) {
        // Out of the event that asked for it: gliding floats and moves windows.
        later([this, ref = PHLWINDOWREF{window}, fromKeyboard] {
            if (const auto WINDOW = ref.lock(); WINDOW && !live() && m_autoCentre && offItsScreen(WINDOW))
                glideTo(WINDOW, fromKeyboard);
        });
    }

    void CCanvas::centreCurrent() {
        // The window you're in, to the middle of the screen, with a hop's
        // glide. Zoomed out, back to 100% on it.
        if (m_paused)
            return;
        if (const auto WINDOW = Desktop::focusState()->window(); WINDOW && isCanvasWindow(WINDOW))
            glideTo(WINDOW, true);
    }

    void CCanvas::hop(eDirection direction) {
        // On a workspace with another layout, or paused, the keys do what
        // they did before Expanse took them: focus the window that way.
        const auto FOCUSED_MONITOR = Desktop::focusState()->monitor();
        if (m_paused || (!live() && (!FOCUSED_MONITOR || !Mode::isExpanse(FOCUSED_MONITOR->m_activeWorkspace)))) {
            static constexpr Math::eDirection WAYS[] = {Math::DIRECTION_LEFT, Math::DIRECTION_RIGHT, Math::DIRECTION_UP, Math::DIRECTION_DOWN};
            (void)Config::Actions::moveFocus(WAYS[direction]);
            return;
        }
        switch (m_state) {
            case STATE_GLIDING: {
                // Mid-glide: hop on from the window it's heading to, straight away.
                const auto CURRENT = m_target.lock();
                if (const auto NEXT = CURRENT ? nearest(direction, canvasBox(CURRENT), CURRENT) : nullptr)
                    glideTo(NEXT, true);
                return;
            }
            case STATE_OPENING:
            case STATE_OVERVIEW: {
                // On the canvas: the highlight moves and the view follows,
                // from the highlighted window, or the top one.
                auto FROM = m_hover.lock();
                if (!FROM || !isCanvasWindow(FROM)) {
                    const auto WINDOWS = canvasWindows();
                    FROM               = WINDOWS.empty() ? nullptr : WINDOWS.back();
                }
                const bool HAS  = FROM != nullptr;
                const auto NEXT = nearest(direction, HAS ? canvasBox(FROM) : viewCentre(), HAS ? FROM : nullptr);
                if (!NEXT)
                    return;
                m_hover = NEXT;
                cameraMovedByUser();
                animateTo(centredOn(canvasBox(NEXT).middle(), m_animating ? m_to.scale : m_camera.scale), STATE_OVERVIEW, PAN_SECONDS);
                return;
            }
            case STATE_IDLE: {
                // Every hop centres its window: one that only moved focus to a
                // window already on screen looked like nothing happened.
                const auto FOCUSED = Desktop::focusState()->window();
                const bool HAS     = isCanvasWindow(FOCUSED);
                // From a full-screen window, the way is measured from its spot
                // on the canvas, which it goes back to as the hop starts.
                const bool FULLSCREEN = HAS && Fullscreen::controller()->isFullscreen(FOCUSED);
                if (FULLSCREEN) {
                    // Nothing that way from where it was: it stays full screen, untouched.
                    if (const auto* ENTRY = tracked(FOCUSED);
                        ENTRY && !nearest(direction, CBox{ENTRY->home - scrolledFor(FOCUSED->m_workspace), ENTRY->preferred}, FOCUSED))
                        return;
                    if (!begin())
                        return;
                }
                const auto NEXT = nearest(direction, HAS ? canvasBox(FOCUSED) : viewCentre(), HAS ? FOCUSED : nullptr);
                if (NEXT && !m_autoCentre && !FULLSCREEN && fullyVisible(NEXT)) {
                    // Auto-centre off, as on the Mac: a window already on
                    // screen is focused where it is.
                    raise(NEXT);
                    focusLikeMoveFocus(NEXT);
                } else if (NEXT)
                    glideTo(NEXT, true);
                else if (FULLSCREEN)
                    restoreFullscreen();
                return;
            }
        }
    }

    bool CCanvas::pickAt(const Vector2D& pos) {
        if (m_state != STATE_OVERVIEW && m_state != STATE_OPENING)
            return false;

        const auto WINDOW = windowAt(pos);
        if (WINDOW && takesFocus(WINDOW))
            glideTo(WINDOW);
        return WINDOW != nullptr;
    }

    PHLWINDOW CCanvas::nearest(eDirection direction, const CBox& from, PHLWINDOW exclude) const {
        // The keyboard goes only where Hyprland's pointer could: to a window
        // with a surface that takes input (its effective input region, as
        // Hyprland's hit test reads it) and that you can see.
        std::vector<PHLWINDOW>                           windows;
        std::vector<CBox>                                boxes;
        std::vector<std::vector<SP<CWLSurfaceResource>>> inputs;
        for (const auto& window : canvasWindows()) {
            if (window == exclude)
                continue;
            std::vector<SP<CWLSurfaceResource>> surfaces;
            if (const auto ROOT = window->resource())
                ROOT->breadthfirst(
                    [&surfaces](SP<CWLSurfaceResource> surface, const Vector2D&, void*) {
                        const auto HL = Desktop::View::CWLSurface::fromResource(surface);
                        if (HL && surface->m_mapped && !surface->m_current.effectiveInputRegion().empty() && HL->m_alphaModifier * HL->m_overallOpacity >= MIN_VISIBLE_ALPHA)
                            surfaces.push_back(surface);
                    },
                    nullptr);
            windows.push_back(window);
            boxes.push_back(canvasBox(window));
            inputs.push_back(std::move(surfaces));
        }

        std::vector<uint8_t> hittable(windows.size());
        for (size_t i = 0; i < windows.size(); ++i)
            hittable[i] = !inputs[i].empty();

        // Pixels are read back from the GPU, so only for the window that would win.
        while (true) {
            const auto INDEX = hopTarget(direction, from, boxes, hittable);
            if (!INDEX)
                return nullptr;
            if (std::ranges::any_of(inputs[*INDEX], drawsVisibly))
                return windows[*INDEX];
            hittable[*INDEX] = 0;
        }
    }

    // MARK: Camera

    void CCanvas::animateTo(const SCamera& to, eState state, double seconds) {
        m_from        = m_camera;
        m_to          = to;
        m_animStart   = std::chrono::steady_clock::now();
        m_animSeconds = seconds;
        m_animating   = true;
        m_state       = state;
        m_animFrames  = {};
        damage();

        // Animations advance with the monitor's frames. One that stops
        // drawing (asleep, or headless) would leave the canvas up and holding
        // the pointer: once the time is up, it ends anyway.
        if (!g_pCompositor || !g_pCompositor->m_wlEventLoop)
            return;
        if (!m_animationTimer)
            m_animationTimer = wl_event_loop_add_timer(
                g_pCompositor->m_wlEventLoop,
                [](void* data) {
                    sc<CCanvas*>(data)->advance(true);
                    return 0;
                },
                this);
        wl_event_source_timer_update(m_animationTimer, sc<int>(seconds * 1000) + 250);
    }

    void CCanvas::advance(bool late) {
        if (!m_animating)
            return;
        const auto   MONITOR = m_monitor.lock();
        const auto   NOW     = std::chrono::steady_clock::now();
        const double ELAPSED = std::chrono::duration<double>(NOW - m_animStart).count();
        const double T       = late || m_animSeconds <= 0.0 ? 1.0 : std::clamp(ELAPSED / m_animSeconds, 0.0, 1.0);
        if (!late) {
            m_cameraChangedAt = NOW;
            if (m_animFrames.frames++ == 0)
                m_animFrames.first = NOW;
            else
                m_animFrames.maxGap = std::max(m_animFrames.maxGap, std::chrono::duration<double>(NOW - m_animFrames.last).count());
            m_animFrames.last = NOW;
        }

        m_camera = mix(m_from, m_to, easeOutCubic(T), MONITOR ? MONITOR->m_size : Vector2D{1, 1});
        if (T < 1.0)
            return;

        m_camera    = m_to;
        m_animating = false;
        const double FIRST = m_animFrames.frames ? std::chrono::duration<double>(m_animFrames.first - m_animStart).count() : ELAPSED;
        m_lastAnimation    = std::format("first frame after {}ms, {} frames, max gap {}ms{}", sc<int>(FIRST * 1000), m_animFrames.frames,
                                         sc<int>(m_animFrames.maxGap * 1000), late ? ", ended by the timer" : "");
        if (late || m_animFrames.maxGap > 0.034 || FIRST > 0.034)
            Log::info("slow: animation {}", m_lastAnimation);
        if (m_state == STATE_OPENING)
            m_state = STATE_OVERVIEW;
        else if (m_state == STATE_GLIDING) {
            // Moving windows from inside a frame is unsafe; the camera holds
            // the final view until the move lands.
            later([this] {
                if (m_state == STATE_GLIDING && !m_animating)
                    commit();
            });
        }
        damage();
    }

    void CCanvas::setCamera(const SCamera& camera) {
        m_camera          = camera;
        m_camera.scale    = std::clamp(camera.scale, MIN_SCALE, MAX_SCALE);
        m_animating       = false;
        m_diving          = false;
        m_cameraChangedAt = std::chrono::steady_clock::now();
        if (m_state == STATE_OPENING)
            m_state = STATE_OVERVIEW;
        damage();
    }

    void CCanvas::cameraMovedByUser() {
        m_returnCamera.reset();
    }

    void CCanvas::damage() const {
        if (const auto MONITOR = m_monitor.lock())
            g_pHyprRenderer->damageMonitor(MONITOR);
    }

    bool CCanvas::cameraMoving() const {
        return m_animating || m_coast.active || std::chrono::steady_clock::now() - m_cameraChangedAt < TEXT_SETTLE;
    }

    void CCanvas::wantFrame() {
        m_frameWanted = true;
    }

    bool CCanvas::takeFrameRequest(const PHLMONITOR& monitor) {
        if (!live() || monitor != m_monitor.lock()) {
            m_frameWanted = m_frameWanted && live();
            return false;
        }
        // Moving, one more once it's still (labels at their size), and any asked for.
        const bool WANT = m_animating || m_coast.active || m_frameWanted || cameraMoving();
        m_frameWanted   = false;
        return WANT;
    }

    bool CCanvas::interruptDive() {
        // As on the Mac: a click, scroll or pinch while diving in stops the
        // camera where it is, still on the canvas.
        if (m_state != STATE_GLIDING || !m_diving || !m_animating)
            return false;
        m_target.reset();
        m_state = STATE_OVERVIEW;
        setCamera(m_camera);
        return true;
    }

    void CCanvas::pan(const Vector2D& screenDelta) {
        if (m_state != STATE_OVERVIEW && m_state != STATE_OPENING)
            return;
        cameraMovedByUser();
        m_viewPlaced = std::abs(m_camera.scale - 1.0) < 0.001;
        setCamera({m_camera.origin - screenDelta / m_camera.scale, m_camera.scale});
    }

    void CCanvas::zoomBy(double factor, const Vector2D& anchor) {
        if (m_state != STATE_OVERVIEW && m_state != STATE_OPENING)
            return;
        cameraMovedByUser();
        m_viewPlaced = false;
        setCamera(zoomedAround(m_camera, m_camera.scale * factor, anchor));
    }

    void CCanvas::zoomTo(double scale) {
        if (m_state != STATE_OVERVIEW && m_state != STATE_OPENING)
            return;
        const auto MONITOR = monitor();
        if (!MONITOR)
            return;
        cameraMovedByUser();
        m_viewPlaced       = false;
        const SCamera FROM = m_animating ? m_to : m_camera;
        animateTo(zoomedAround(FROM, scale, MONITOR->m_position + MONITOR->m_size / 2.0), STATE_OVERVIEW, CAMERA_SECONDS);
    }

    void CCanvas::fit() {
        if (m_state != STATE_OVERVIEW && m_state != STATE_OPENING)
            return;
        cameraMovedByUser();
        animateTo(fitCamera(1.0), STATE_OVERVIEW, CAMERA_SECONDS);
    }

    void CCanvas::centreOn(const Vector2D& canvasPoint) {
        if (m_state != STATE_OVERVIEW && m_state != STATE_OPENING)
            return;
        cameraMovedByUser();
        setCamera(centredOn(canvasPoint, m_camera.scale));
    }

    void CCanvas::onPreRender(PHLMONITOR monitor) {
        if (!m_paused)
            followWorkspaces();
        checkReserved(monitor);
        if (!m_paused && !m_left.empty() && monitor->m_activeWorkspace && m_left.contains(monitor->m_activeWorkspace->m_name))
            enterWorkspace(monitor->m_activeWorkspace);
        if (!live() || monitor != m_monitor.lock())
            return;

        advance(false);
        coast();
        updateCursor();

        // Hyprland reports damage in untransformed coordinates, so while the
        // camera is in use the whole monitor is redrawn every frame.
        g_pHyprRenderer->damageMonitor(monitor);
    }

    void CCanvas::settle(const SCamera& camera) {
        // The real windows move so the camera's view (at 100%) is the screen.
        const auto MONITOR = m_monitor.lock();
        if (!MONITOR)
            return;

        const Vector2D DELTA = camera.origin - MONITOR->m_position;
        if (DELTA.size() <= 0.5)
            return;

        for (const auto& window : canvasWindows()) {
            if (Fullscreen::controller()->isFullscreen(window))
                continue;

            const auto TARGET = window->layoutTarget();
            if (!TARGET || !TARGET->floating())
                continue;

            noteOriginal(window);
            CBox box = TARGET->position();
            box.translate(-DELTA);
            g_layoutManager->setTargetGeom(box, TARGET);
            TARGET->warpPositionSize();
        }
        if (const auto WORKSPACE = m_workspace.lock())
            m_scrolled[WORKSPACE->m_name] = scrolledFor(WORKSPACE) + DELTA;
    }

    void CCanvas::commit() {
        const auto MONITOR = m_monitor.lock();
        if (!MONITOR) {
            reset();
            return;
        }

        settle(m_camera);

        // You went to another workspace as the glide ended (before the canvas
        // could follow): focusing the window would take you back.
        if (MONITOR->m_activeWorkspace != m_workspace.lock()) {
            reset();
            scheduleSave();
            return;
        }

        m_camera = homeCamera();
        m_state  = STATE_IDLE;
        m_diving = false;
        m_drag   = {};
        m_guides.clear();
        m_selected.clear();

        const auto TARGET     = m_target.lock();
        const auto FULLSCREEN = m_fullscreen.window.lock();
        if ((!TARGET || !TARGET->m_isMapped || TARGET == FULLSCREEN) && FULLSCREEN && FULLSCREEN->m_isMapped) {
            // Back to the full-screen window you zoomed out from.
            Desktop::focusState()->fullWindowFocus(FULLSCREEN, Desktop::FOCUS_REASON_CLICK);
            restoreFullscreen();
        } else if (!TARGET || !TARGET->m_isMapped) {
            // Back without picking one: the focused window if it's in view,
            // else the top one that is.
            const auto FOCUSED = Desktop::focusState()->window();
            const CBox AREA    = usableArea();
            const auto SHOWN   = [&](const PHLWINDOW& w) { return !canvasBox(w).intersection(AREA).empty(); };
            if (!(FOCUSED && isCanvasWindow(FOCUSED) && SHOWN(FOCUSED))) {
                for (const auto& window : canvasWindows() | std::views::reverse) {
                    if (SHOWN(window) && takesFocus(window)) {
                        Desktop::focusState()->fullWindowFocus(window, Desktop::FOCUS_REASON_CLICK);
                        break;
                    }
                }
            }
        } else {
            if (m_fromKeyboard)
                focusLikeMoveFocus(TARGET);
            else
                Desktop::focusState()->fullWindowFocus(TARGET, Desktop::FOCUS_REASON_CLICK);
            raise(TARGET);
        }

        m_fullscreen = {};
        m_target.reset();
        m_hover.reset();
        g_pHyprRenderer->damageMonitor(MONITOR);
        updateCursor();
        scheduleSave();
        placeUnplaced();

        // A dialog that opened during the glide.
        if (const auto DIALOG = m_dialog.lock(); DIALOG && DIALOG->m_isMapped) {
            m_dialog.reset();
            later([this, ref = PHLWINDOWREF{DIALOG}] {
                const auto WINDOW = ref.lock();
                if (!WINDOW || !WINDOW->m_isMapped || live())
                    return;
                Desktop::focusState()->fullWindowFocus(WINDOW, Desktop::FOCUS_REASON_CLICK);
                if (offItsScreen(WINDOW))
                    glideTo(WINDOW, false);
            });
        }
        m_dialog.reset();
    }

    void CCanvas::makeWay(const PHLWINDOW& dialog) {
        // Zoomed out, the canvas goes to the dialog (on the canvas, it glides
        // there; above it, back to 100%). Mid-glide, it does once it lands.
        if (!live())
            return;
        if (m_state == STATE_GLIDING) {
            m_dialog = dialog;
            return;
        }
        Log::info("making way for {}: a dialog, prompt or pinned window opened with the canvas up", logName(dialog));
        if (isCanvasWindow(dialog))
            glideTo(dialog, false);
        else
            close();
    }

    void CCanvas::placeUnplaced() {
        // Windows that opened while the canvas couldn't place them.
        const auto WAITING = std::move(m_unplaced);
        m_unplaced.clear();
        for (const auto& ref : WAITING)
            later([this, ref] {
                if (const auto WINDOW = ref.lock(); WINDOW && !m_paused)
                    placeNewWindow(WINDOW, nullptr);
            });
    }

    // MARK: Windows

    void CCanvas::floatTiledWindows() {
        // Record every tiled box first: floating one window makes the layout
        // re-tile the rest.
        std::vector<std::pair<SP<Layout::ITarget>, CBox>> tiled;
        for (const auto& window : canvasWindows()) {
            const auto TARGET = window->layoutTarget();
            if (TARGET && !TARGET->floating() && !Fullscreen::controller()->isFullscreen(window)) {
                noteOriginal(window);
                // Tiled since the canvas first saw it (you tiled it): that's where it goes back to.
                if (auto* entry = tracked(window)) {
                    entry->wasTiled = true;
                    entry->box      = TARGET->position();
                }
                tiled.emplace_back(TARGET, TARGET->position());
            }
        }

        for (const auto& [target, box] : tiled)
            g_layoutManager->changeFloatingMode(target);

        for (const auto& [target, box] : tiled) {
            g_layoutManager->setTargetGeom(box, target);
            target->warpPositionSize();
        }
    }

    void CCanvas::adoptTiled(SP<::Layout::ITarget> target, const CBox& box) {
        const auto WINDOW = target ? target->window() : nullptr;
        if (!WINDOW || !WINDOW->m_isMapped || target->floating() || Fullscreen::controller()->isFullscreen(WINDOW) || !Mode::isExpanse(WINDOW->m_workspace))
            return;
        const CBox BOX = box.w >= 2 && box.h >= 2 ? box : target->position();
        if (!m_paused) {
            // Tiled as it arrived: if the workspace takes another layout, or
            // Expanse is paused or unloaded, it tiles again.
            SLookAt    here{*this, WINDOW->m_workspace};
            const bool KNOWN = tracked(WINDOW);
            noteOriginal(WINDOW);
            if (auto* entry = tracked(WINDOW)) {
                entry->wasTiled = true;
                if (!KNOWN)
                    entry->box = BOX;
            }
            scheduleSave();
        }
        g_layoutManager->changeFloatingMode(target);
        g_layoutManager->setTargetGeom(BOX, target);
        target->warpPositionSize();
    }

    void CCanvas::leaveFloating(const STracked& entry) {
        // On screen, it stays where it is. Off on the canvas, it goes back
        // where Hyprland had it, or (that off screen too) to the middle.
        const auto WINDOW  = entry.window.lock();
        const auto TARGET  = WINDOW && WINDOW->m_isMapped ? WINDOW->layoutTarget() : nullptr;
        const auto MONITOR = WINDOW && WINDOW->m_workspace ? WINDOW->m_workspace->m_monitor.lock() : nullptr;
        if (!TARGET || !TARGET->floating() || !MONITOR || Fullscreen::controller()->isFullscreen(WINDOW))
            return;
        const CBox SCREEN{MONITOR->m_position, MONITOR->m_size};
        const CBox NOW = TARGET->position();
        if (SCREEN.containsPoint(NOW.middle()))
            return;
        CBox box = entry.box;
        if (box.w < 2 || box.h < 2 || !SCREEN.containsPoint(box.middle())) {
            const CBox AREA = usableAreaOf(MONITOR);
            box             = {AREA.middle() - NOW.size() / 2.0, NOW.size()};
        }
        g_layoutManager->setTargetGeom(box, TARGET);
        TARGET->warpPositionSize();
    }

    void CCanvas::rememberCanvas(const PHLWORKSPACE& workspace, bool away) {
        SLeft left{.scroll = scrolledFor(workspace), .fitted = m_fitted.contains(workspace->m_name) ? std::optional{m_fitted[workspace->m_name]} : std::nullopt, .away = away};
        for (const auto& entry : m_originals) {
            const auto WINDOW = entry.window.lock();
            if (WINDOW && WINDOW->m_isMapped && WINDOW->m_workspace == workspace && !Fullscreen::controller()->isFullscreen(WINDOW))
                left.windows.emplace_back(entry, canvasBox(WINDOW));
        }
        m_left[workspace->m_name] = std::move(left);
    }

    std::optional<CBox> CCanvas::spotBeforeLeaving(const PHLWINDOW& window) const {
        const auto IT = window && window->m_workspace ? m_left.find(window->m_workspace->m_name) : m_left.end();
        if (IT != m_left.end())
            for (const auto& [entry, box] : IT->second.windows)
                if (entry.window.lock() == window)
                    return box;
        return std::nullopt;
    }

    void CCanvas::enterWorkspace(const PHLWORKSPACE& workspace) {
        // Back in Expanse: each window that was on the canvas goes back to its
        // spot there, with the canvas's scroll, as if it had never left.
        // Windows opened meanwhile stay where they are.
        const auto IT = workspace ? m_left.find(workspace->m_name) : m_left.end();
        if (IT == m_left.end() || !IT->second.away || !Mode::isExpanse(workspace))
            return;
        const SLeft LEFT = std::move(IT->second);
        m_left.erase(IT);
        int back = 0;
        if (LEFT.fromStore) {
            // Kept across a reload: its windows' spots are in the saved layout,
            // found by their exact address (the scroll came back with it).
            for (const auto& window : Desktop::windowState()->windows())
                if (window->m_isMapped && window->m_workspace == workspace && !window->m_pinned && !Fullscreen::controller()->isFullscreen(window) &&
                    placeFromSaved(window, true))
                    ++back;
            Log::info("workspace {} back in Expanse: {} windows back to their saved spots on the canvas", workspace->m_name, back);
            damage();
            scheduleSave();
            return;
        }
        m_scrolled[workspace->m_name] = LEFT.scroll;
        if (LEFT.fitted)
            m_fitted[workspace->m_name] = *LEFT.fitted;
        for (const auto& [entry, box] : LEFT.windows) {
            const auto WINDOW = entry.window.lock();
            if (!WINDOW || !WINDOW->m_isMapped || WINDOW->m_workspace != workspace || Fullscreen::controller()->isFullscreen(WINDOW))
                continue;
            if (auto* known = tracked(WINDOW))
                *known = entry;
            else
                m_originals.push_back(entry);
            // One still tiled floats there as the layout takes it (adoptTiled).
            if (const auto TARGET = WINDOW->layoutTarget(); TARGET && TARGET->floating()) {
                g_layoutManager->setTargetGeom(box, TARGET);
                TARGET->warpPositionSize();
            }
            ++back;
        }
        Log::info("workspace {} back in Expanse: {} windows back to their spots on the canvas", workspace->m_name, back);
        damage();
        scheduleSave();
    }

    void CCanvas::leaveWorkspace(const PHLWORKSPACE& workspace) {
        // The workspace took another layout: the canvas leaves it, what
        // arrived tiled tiles again, and the rest stays in view. The canvas
        // is kept, for when it comes back.
        if (live() && workspace == m_workspace.lock())
            reset();
        // Kept already if its windows went to Omarchy's floating first.
        if (const auto IT = m_left.find(workspace->m_name); IT != m_left.end() && !IT->second.away)
            IT->second.away = true;
        else
            rememberCanvas(workspace, true);
        int dropped = 0, tiled = 0;
        std::erase_if(m_originals, [&](const STracked& entry) {
            const auto WINDOW = entry.window.lock();
            if (!WINDOW || WINDOW->m_workspace != workspace)
                return false;
            const auto TARGET = WINDOW->m_isMapped ? WINDOW->layoutTarget() : nullptr;
            ++dropped;
            if (entry.wasTiled && TARGET && TARGET->floating() && !Fullscreen::controller()->isFullscreen(WINDOW)) {
                g_layoutManager->changeFloatingMode(TARGET);
                ++tiled;
            } else
                leaveFloating(entry);
            return true;
        });
        Log::info("workspace {} took another layout: dropped {} windows, {} tiled again", workspace->m_name, dropped, tiled);
        scheduleSave();
    }

    void CCanvas::adoptFloated(const PHLWORKSPACE& workspace) {
        SLookAt here{*this, workspace};
        for (const auto& window : Desktop::windowState()->windows()) {
            const auto TARGET = window->m_isMapped && window->m_workspace == workspace ? window->layoutTarget() : nullptr;
            if (!TARGET || !TARGET->floating() || !window->m_ruleApplicator->m_tagKeeper.isTagged("omarchy-mode-floated"))
                continue;
            noteOriginal(window);
            if (auto* entry = tracked(window)) {
                entry->wasTiled = true;
                entry->box      = TARGET->position();
                Log::info("took over {} from Omarchy's floating", logName(window));
            }
        }
        scheduleSave();
    }

    std::vector<PHLWINDOW> CCanvas::releaseTiled(const PHLWORKSPACE& workspace) {
        if (live() && workspace == m_workspace.lock())
            reset();
        rememberCanvas(workspace, false);
        std::vector<PHLWINDOW> released;
        std::erase_if(m_originals, [&](const STracked& entry) {
            const auto WINDOW = entry.window.lock();
            if (!WINDOW || WINDOW->m_workspace != workspace)
                return false;
            if (entry.wasTiled)
                released.push_back(WINDOW);
            leaveFloating(entry);
            return true;
        });
        Log::info("workspace {} to Omarchy's floating: {} windows handed over where they are", workspace->m_name, released.size());
        scheduleSave();
        return released;
    }

    void CCanvas::onWindowMoved(PHLWINDOW window) {
        // Carried to a workspace with another layout, a window that arrived
        // tiled tiles again there (into an Expanse one, the layout floats it).
        if (!window || !window->m_isMapped || !window->m_workspace || window->m_workspace->m_isSpecialWorkspace || Mode::isExpanse(window->m_workspace))
            return;
        const auto IT = std::ranges::find_if(m_originals, [&](const STracked& entry) { return entry.window.lock() == window; });
        if (IT == m_originals.end())
            return;
        const auto TARGET = window->layoutTarget();
        if (IT->wasTiled && TARGET && TARGET->floating() && !Fullscreen::controller()->isFullscreen(window))
            g_layoutManager->changeFloatingMode(TARGET);
        m_originals.erase(IT);
        Log::info("dropped {}: moved to workspace {}, whose layout is {}", logName(window), window->m_workspace->m_name, Mode::layoutName(window->m_workspace));
        scheduleSave();
    }

    void CCanvas::leaveFullscreen() {
        const auto WORKSPACE = m_workspace.lock();
        const auto WINDOW    = WORKSPACE ? Fullscreen::controller()->getFullscreenWindow(WORKSPACE) : nullptr;
        if (!WINDOW)
            return;
        // Through the handler that has it, which put it there: that one knows the size and spot to go back to.
        m_fullscreen          = {WINDOW, Fullscreen::controller()->getFullscreenModes(WINDOW), Fullscreen::controller()->layoutManagedFS(WINDOW)};
        m_ownFullscreenChange = true;
        Fullscreen::controller()->setFullscreenMode(WINDOW, Fullscreen::FSMODE_NONE, Fullscreen::FSMODE_NONE, m_fullscreen.layoutAware);
        m_ownFullscreenChange = false;
    }

    void CCanvas::restoreFullscreen() {
        const auto WINDOW = m_fullscreen.window.lock();
        const auto SAVED  = m_fullscreen;
        m_fullscreen      = {};
        if (WINDOW && WINDOW->m_isMapped && WINDOW->m_workspace == m_workspace.lock()) {
            m_ownFullscreenChange = true;
            Fullscreen::controller()->setFullscreenMode(WINDOW, SAVED.mode.internal, SAVED.mode.client, SAVED.layoutAware);
            m_ownFullscreenChange = false;
        }
    }

    void CCanvas::onFullscreen(PHLWINDOW window) {
        // A window back from full screen (or maximised) is what you're
        // looking at, with the keyboard, wherever the view has got to
        // meanwhile: the view goes to it, as on the Mac, once it's back in its
        // box. Not when the canvas takes it out of full screen or back, nor
        // for a request Hyprland didn't carry out.
        if (!window)
            return;
        std::erase_if(m_wentFullscreen, [](const PHLWINDOWREF& ref) { return !ref.lock(); });
        const bool WAS = std::erase_if(m_wentFullscreen, [&](const PHLWINDOWREF& ref) { return ref.lock() == window; }) > 0;
        if (Fullscreen::controller()->isFullscreen(window)) {
            m_wentFullscreen.emplace_back(window);
            return;
        }
        if (!WAS || m_paused || m_ownFullscreenChange || live() || !g_pCompositor || !g_pCompositor->m_wlEventLoop)
            return;
        m_backFromFullscreen = window;
        if (!m_fullscreenTimer)
            m_fullscreenTimer = wl_event_loop_add_timer(
                g_pCompositor->m_wlEventLoop,
                [](void* data) {
                    auto*      canvas = sc<CCanvas*>(data);
                    const auto WINDOW = canvas->m_backFromFullscreen.lock();
                    canvas->m_backFromFullscreen.reset();
                    if (WINDOW && !canvas->m_paused && !canvas->live() && WINDOW->m_isMapped && !Fullscreen::controller()->isFullscreen(WINDOW) && WINDOW->m_workspace &&
                        WINDOW->m_workspace->isVisible())
                        canvas->glideTo(WINDOW);
                    return 0;
                },
                this);
        wl_event_source_timer_update(m_fullscreenTimer, BACK_FROM_FULLSCREEN_MS);
    }

    PHLWINDOW CCanvas::topWindowInView(PHLWINDOW excluding) const {
        const CBox VIEW = live() ? viewInCanvas() : usableArea();
        for (const auto& window : canvasWindows() | std::views::reverse)
            if (window != excluding && !canvasBox(window).intersection(VIEW).empty())
                return window;
        return nullptr;
    }

    PHLWINDOW CCanvas::sourceOf(PHLWINDOW window) const {
        // The window a new one came from: its app's front window in view,
        // else the window in front.
        const CBox VIEW = live() ? viewInCanvas() : usableArea();
        for (const auto& other : canvasWindows() | std::views::reverse)
            if (other != window && other->m_initialClass == window->m_initialClass && !canvasBox(other).intersection(VIEW).empty())
                return other;
        return topWindowInView(window);
    }

    void CCanvas::onWindowOpen(PHLWINDOW window) {
        // A dialog opening while the canvas is up would wait unseen, the
        // canvas having the keyboard: the canvas makes way for it.
        if (!m_paused && window && live() && !window->isX11OverrideRedirect() && isDialog(window))
            later([this, ref = PHLWINDOWREF{window}] {
                if (const auto WINDOW = ref.lock(); WINDOW && WINDOW->m_isMapped)
                    makeWay(WINDOW);
            });

        // A new standard window opens in free space beside the window it came
        // from, instead of on top of it. Dialogs keep the spot their app gives
        // them.
        if (m_paused || !window || window->parent() || window->isModal() || window->isX11OverrideRedirect() || !window->m_workspace ||
            !Mode::isExpanse(window->m_workspace))
            return;

        // An app's first window, or one opening in a burst with it (a browser
        // bringing its session back), may be one back from last time, with a
        // saved spot. Apps here seldom bring windows back, so one opened later,
        // with others of its app open, is new: a second terminal goes beside
        // the first, not to where some old terminal was.
        const auto NOW   = std::chrono::steady_clock::now();
        const bool ALONE = std::ranges::none_of(Desktop::windowState()->windows(), [&](const PHLWINDOW& other) {
            return other != window && other->m_isMapped && other->m_initialClass == window->m_initialClass;
        });
        auto&      last  = m_appOpened[window->m_initialClass];
        if (!ALONE && NOW - last > BURST)
            m_fresh.emplace_back(window);
        last = NOW;

        // On its own workspace, showing or not (a rule or an app can open it
        // on another). With the canvas up on another workspace there's no
        // view there to open it beside; it waits (placeNewWindow).
        PHLWINDOW ANCHOR;
        if (!live() || window->m_workspace == m_workspace.lock()) {
            SLookAt here{*this, window->m_workspace};
            ANCHOR = sourceOf(window);
        }
        // Out of the event: Hyprland is still mapping the window.
        later([this, ref = PHLWINDOWREF{window}, anchor = PHLWINDOWREF{ANCHOR}] {
            if (const auto WINDOW = ref.lock())
                placeNewWindow(WINDOW, anchor.lock());
        });
    }

    void CCanvas::placeNewWindow(PHLWINDOW window, PHLWINDOW anchor) {
        if (!window->m_isMapped || !window->m_workspace || window->m_workspace->m_isSpecialWorkspace || !Mode::isExpanse(window->m_workspace))
            return;
        // Mid-glide, or with the canvas up on another workspace: once the
        // canvas is back at 100% (or showing its workspace).
        if (m_state == STATE_GLIDING || (live() && window->m_workspace != m_workspace.lock())) {
            m_unplaced.emplace_back(window);
            return;
        }

        const auto TARGET = window->layoutTarget();
        if (!TARGET)
            return;

        SLookAt    here{*this, window->m_workspace};
        const bool SHOWING = window->m_workspace->isVisible();
        const bool FRESH   = std::ranges::any_of(m_fresh, [&](const PHLWINDOWREF& ref) { return ref.lock() == window; });
        std::erase_if(m_fresh, [&](const PHLWINDOWREF& ref) { return !ref.lock() || ref.lock() == window; });
        // One that waited (opened mid-glide) goes beside its source as it is now.
        if (!anchor)
            anchor = sourceOf(window);

        // A new tab in a group (Hyprland's tabbed windows) already has the
        // group's spot: placed as a new window it would move the whole group.
        if (window->m_group && window->m_group->size() > 1)
            return;

        // A window that had a spot last time (an app opened again, or after a
        // restart, on any workspace) goes back to it.
        if (placeFromSaved(window, FRESH)) {
            Log::info("back to its spot: {}", logName(window));
            // Its spot was for the screen it closed on: fitted to this one
            // from its home spot, the rest staying where they are.
            if (isCanvasWindow(window))
                fitLayoutToScreen(false, std::vector<PHLWINDOW>{window});
            scheduleSave();
            if (SHOWING && isCanvasWindow(window) && !live() && !fullyVisible(window))
                glideToArrival(window);
            return;
        }

        if (!isCanvasWindow(window))
            return;

        noteOriginal(window);
        // examples/expanse.lua floats windows from their first frame, at their
        // own size; without it, a new window floats here.
        if (!TARGET->floating())
            g_layoutManager->changeFloatingMode(TARGET);

        std::vector<CBox> others;
        for (const auto& other : canvasWindows())
            if (other != window)
                others.push_back(canvasBox(other));

        const CBox     BOX     = canvasBox(window);
        const auto     SOURCE  = anchor && anchor != window && isCanvasWindow(anchor) ? std::optional<CBox>{canvasBox(anchor)} : std::nullopt;
        const Vector2D NEAR    = SOURCE ? SOURCE->middle() : viewCentre().pos();
        const CBox     VISIBLE = live() ? viewInCanvas() : usableArea();
        const auto     SPOT    = Arrange::freeSpot(BOX.size(), others, SOURCE, NEAR, VISIBLE, !m_autoCentre);
        if (!SPOT)
            return; // the first window, or nowhere free: where Hyprland put it

        moveWindow(window, *SPOT);
        scheduleSave();

        // Off screen: the canvas glides to it, as to any window you go to.
        if (SHOWING && !live() && !fullyVisible(window))
            glideToArrival(window);
    }

    void CCanvas::glideToArrival(PHLWINDOW window) {
        // Windows opening together (a session coming back, an app opening
        // several) get one glide, as on the Mac, once they've all arrived: to
        // the one in focus among them, else the newest.
        m_arrivals.emplace_back(window);
        if (!g_pCompositor || !g_pCompositor->m_wlEventLoop)
            return;
        if (!m_arrivalTimer)
            m_arrivalTimer = wl_event_loop_add_timer(
                g_pCompositor->m_wlEventLoop,
                [](void* data) {
                    sc<CCanvas*>(data)->glideToArrivals();
                    return 0;
                },
                this);
        wl_event_source_timer_update(m_arrivalTimer, ARRIVALS_MS);
    }

    void CCanvas::glideToArrivals() {
        const auto WAITING = std::move(m_arrivals);
        m_arrivals.clear();
        if (m_paused || live())
            return;
        const auto FOCUSED = Desktop::focusState()->window();
        PHLWINDOW  target;
        for (const auto& ref : WAITING) {
            const auto WINDOW = ref.lock();
            if (!WINDOW || !WINDOW->m_isMapped || !WINDOW->m_workspace || !WINDOW->m_workspace->isVisible())
                continue;
            target = WINDOW;
            if (WINDOW == FOCUSED)
                break;
        }
        if (target)
            glideTo(target);
    }

    void CCanvas::raise(PHLWINDOW window) {
        Desktop::windowState()->raise(window);
        if (const auto TARGET = window->layoutTarget())
            g_layoutManager->bringTargetToTop(TARGET); // the current tab, for a group
    }

    void CCanvas::moveWindow(PHLWINDOW window, const Vector2D& canvasPos) {
        const auto TARGET = window ? window->layoutTarget() : nullptr;
        if (!TARGET || !TARGET->floating())
            return;

        noteOriginal(window);
        // The layout box includes the border; keep its offset from the window.
        CBox       box    = TARGET->position();
        const auto OFFSET = box.pos() - canvasBox(window).pos();
        box.x             = std::round(canvasPos.x + OFFSET.x);
        box.y             = std::round(canvasPos.y + OFFSET.y);
        g_layoutManager->setTargetGeom(box, TARGET);
        TARGET->warpPositionSize();
        damage();
    }

    void CCanvas::tidy() {
        if (m_state == STATE_GLIDING)
            return;
        if (!live()) {
            openAt100();
            if (!live())
                return;
        }

        const auto WINDOWS = canvasWindows();
        if (WINDOWS.empty())
            return;

        // As on the Mac: sizes back to what you chose (capped at the screen),
        // overlaps pushed apart, groups pulled back to the standard gap.
        for (const auto& window : WINDOWS)
            noteOriginal(window);
        noteSizes();
        updateHome();
        fitLayoutToScreen(true);

        cameraMovedByUser();
        animateTo(fitCamera(1.0), STATE_OVERVIEW, CAMERA_SECONDS);
        scheduleSave();
    }

    bool CCanvas::restoreLayout(size_t index) {
        // Every window on this canvas back where a snapshot had it, fitted to
        // this screen (it may have been taken on another); windows it doesn't
        // know stay where they are. The layout it replaces becomes a snapshot
        // itself, so this can be undone. Shown zoomed out, as Tidy Up.
        if (m_paused || m_state == STATE_GLIDING)
            return false;
        const auto ALL    = Store::snapshots();
        const auto LAYOUT = index < ALL.size() ? Store::load(ALL[index]) : std::nullopt;
        if (!LAYOUT)
            return false;
        if (!live()) {
            openAt100();
            if (!live())
                return false;
        }
        const auto WORKSPACE = workspace();
        const auto WINDOWS   = canvasWindows();
        if (!WORKSPACE || WINDOWS.empty())
            return false;

        saveNow();
        if (m_lastLayout) {
            Store::saveSnapshot(*m_lastLayout);
            m_lastSnapshotAt = std::time(nullptr);
        }

        // This workspace's windows, from this workspace's in the snapshot.
        std::vector<Store::SWindow> pool;
        for (const auto& entry : LAYOUT->windows)
            if (entry.workspace == WORKSPACE->m_name)
                pool.push_back(entry);
        std::set<uint64_t> open;
        for (const auto& window : Desktop::windowState()->windows())
            open.insert(reinterpret_cast<uint64_t>(window.get()));

        noteSizes();
        for (const auto& window : WINDOWS) {
            noteOriginal(window);
            const auto MATCH = Store::takeMatch(window->m_initialClass, window->m_initialTitle, reinterpret_cast<uint64_t>(window.get()), window->getPID(), open, pool);
            auto*      entry = tracked(window);
            if (!MATCH || !entry)
                continue;
            // Its home spot and chosen size; fitting works out where it goes on this screen.
            entry->home         = MATCH->home.value_or(MATCH->frame.pos());
            entry->homeKnown    = true;
            const Vector2D SIZE = MATCH->preferred.value_or(MATCH->frame.size());
            if (SIZE.x > 0 && SIZE.y > 0 && !sizesItself(window))
                entry->preferred = SIZE;
            // At its home spot to start from, as the Mac's: fitting then finds
            // nothing out of place to re-home.
            moveWindow(window, entry->home - scrolledFor(WORKSPACE));
        }
        Log::info("restoring a layout from {} windows' spots", pool.size());
        fitLayoutToScreen(false);

        cameraMovedByUser();
        animateTo(fitCamera(1.0), STATE_OVERVIEW, CAMERA_SECONDS);
        scheduleSave();
        return true;
    }

    void CCanvas::selectAll() {
        if (m_state != STATE_OVERVIEW && m_state != STATE_OPENING)
            return;
        m_selected.clear();
        for (const auto& window : canvasWindows())
            m_selected.emplace_back(window);
        damage();
    }

    void CCanvas::closeWindows(const std::vector<PHLWINDOW>& windows) {
        // Each window's own close request, so apps ask about unsaved changes as usual.
        for (const auto& window : windows)
            if (window)
                window->sendClose();
        m_selected.clear();
        damage();
    }

    void CCanvas::setAutoCentre(bool on) {
        m_autoCentre = on;
        scheduleSave();
    }

    bool CCanvas::autoCentre() const {
        return m_autoCentre;
    }

    void CCanvas::setWallpaper(std::optional<bool> on) {
        m_wallpaper = on;
        damage();
        scheduleSave();
    }

    bool CCanvas::wallpaper() const {
        static auto PWALLPAPER = CConfigValue<Config::BOOL>("plugin:expanse:wallpaper");
        return m_wallpaper.value_or(*PWALLPAPER);
    }

    void CCanvas::setNames(std::optional<bool> on) {
        m_names = on;
        damage();
        scheduleSave();
    }

    bool CCanvas::names() const {
        // App names above the windows (and the hovered one's title), as on
        // the Mac: off unless turned on.
        static auto PNAMES = CConfigValue<Config::BOOL>("plugin:expanse:window_names");
        return m_names.value_or(*PNAMES);
    }

    void CCanvas::setHotCorner(std::optional<std::string> corner) {
        g_hotCorner.choice = std::move(corner);
        scheduleSave();
    }

    std::vector<PHLWINDOW> CCanvas::selection() const {
        std::vector<PHLWINDOW> out;
        for (const auto& ref : m_selected)
            if (const auto WINDOW = ref.lock(); WINDOW && isCanvasWindow(WINDOW))
                out.push_back(WINDOW);
        return out;
    }

    void CCanvas::clearSelection() {
        m_selected.clear();
        damage();
    }

    void CCanvas::toggleSelected(PHLWINDOW window) {
        const auto IT = std::ranges::find_if(m_selected, [&](const PHLWINDOWREF& ref) { return ref.lock() == window; });
        if (IT != m_selected.end())
            m_selected.erase(IT);
        else
            m_selected.emplace_back(window);
        damage();
    }

    // MARK: Queries

    bool CCanvas::live() const {
        return m_state != STATE_IDLE;
    }

    bool CCanvas::showsCanvas() const {
        return m_state == STATE_OPENING || m_state == STATE_OVERVIEW;
    }

    bool CCanvas::decorated() const {
        return showsCanvas() || (m_state == STATE_GLIDING && m_diving);
    }

    bool CCanvas::lightTheme() const {
        return m_light;
    }

    PHLMONITOR CCanvas::monitor() const {
        if (live())
            return m_monitor.lock();
        if (const auto LAYOUT = m_layoutMonitor.lock())
            return LAYOUT;
        if (const auto LOOKING = m_layoutWorkspace.lock())
            return LOOKING->m_monitor.lock();
        return Desktop::focusState()->monitor();
    }

    PHLWORKSPACE CCanvas::workspace() const {
        if (live())
            return m_workspace.lock();
        if (const auto LOOKING = m_layoutWorkspace.lock())
            return LOOKING;
        const auto MONITOR = monitor();
        return MONITOR ? MONITOR->m_activeWorkspace : nullptr;
    }

    bool CCanvas::isCanvasWindow(PHLWINDOW window) const {
        if (!window || !window->m_isMapped || window->isHidden() || window->m_pinned)
            return false;

        const auto WORKSPACE = workspace();
        return WORKSPACE && window->m_workspace == WORKSPACE;
    }

    bool CCanvas::drawsOn(PHLMONITOR monitor) const {
        return live() && monitor && monitor == m_monitor.lock();
    }

    PHLWINDOW CCanvas::hovered() const {
        return m_hover.lock();
    }

    double CCanvas::zoomedOut() const {
        return live() ? std::clamp((1.0 - m_camera.scale) / 0.25, 0.0, 1.0) : 0.0;
    }

    double CCanvas::scale() const {
        return live() ? m_camera.scale : 1.0;
    }

    bool CCanvas::isSelected(PHLWINDOW window) const {
        return std::ranges::any_of(m_selected, [&](const PHLWINDOWREF& ref) { return ref.lock() == window; });
    }

    bool CCanvas::showsClose(PHLWINDOW window) const {
        // Hovering a window in a selection shows × on every selected window: it closes them all.
        if ((m_state != STATE_OVERVIEW && !(m_state == STATE_GLIDING && m_diving)) || m_drag.moved || screenBox(window).w < CLOSE_MIN_WIDTH)
            return false;
        const auto HOVER = m_hover.lock();
        if (!HOVER)
            return false;
        if (window == HOVER)
            return true;
        return selection().size() > 1 && isSelected(HOVER) && isSelected(window);
    }

    std::optional<CBox> CCanvas::selectionBounds() const {
        const auto SELECTED = selection();
        if (SELECTED.size() <= 1)
            return std::nullopt;
        CBox out = canvasBox(SELECTED.front());
        for (const auto& window : SELECTED)
            out = unite(out, canvasBox(window));
        return out;
    }

    std::optional<CBox> CCanvas::marquee() const {
        if (m_drag.kind != SDrag::DRAG_MARQUEE || !m_drag.moved)
            return std::nullopt;
        const Vector2D A = m_drag.start, B = m_drag.last;
        return CBox{std::min(A.x, B.x), std::min(A.y, B.y), std::abs(B.x - A.x), std::abs(B.y - A.y)};
    }

    const std::vector<Arrange::SGuide>& CCanvas::guides() const {
        return m_guides;
    }

    CBox SMinimap::toScreen(const CBox& canvas) const {
        return {offset.x + (canvas.x - bounds.x) * scale, offset.y + (canvas.y - bounds.y) * scale, std::max(canvas.w * scale, 1.0), std::max(canvas.h * scale, 1.0)};
    }

    Vector2D SMinimap::toCanvas(const Vector2D& screen) const {
        return {(screen.x - offset.x) / scale + bounds.x, (screen.y - offset.y) / scale + bounds.y};
    }

    static SMinimap makeMinimap(const PHLMONITOR& monitor, const CBox& viewport, std::vector<CBox> windows) {
        SMinimap map;
        map.box      = {monitor->m_position.x + monitor->m_size.x - MINIMAP_MARGIN - MINIMAP_SIZE.x, monitor->m_position.y + monitor->m_size.y - MINIMAP_MARGIN - MINIMAP_SIZE.y,
                        MINIMAP_SIZE.x, MINIMAP_SIZE.y};
        map.area     = {map.box.x + 10, map.box.y + 10, map.box.w - 20, map.box.h - 36};
        map.viewport = viewport;
        map.windows  = std::move(windows);
        CBox bounds  = map.viewport;
        for (const auto& window : map.windows)
            bounds = unite(bounds, window);
        map.bounds = {bounds.x - bounds.w * 0.04, bounds.y - bounds.h * 0.04, bounds.w * 1.08, bounds.h * 1.08};
        map.scale  = std::min(map.area.w / std::max(map.bounds.w, 1.0), map.area.h / std::max(map.bounds.h, 1.0));
        map.offset = {map.area.x + (map.area.w - map.bounds.w * map.scale) / 2, map.area.y + (map.area.h - map.bounds.h * map.scale) / 2};
        return map;
    }

    std::optional<SMinimap> CCanvas::minimap() const {
        const auto MONITOR = monitor();
        if (!MONITOR || !decorated())
            return std::nullopt;
        std::vector<CBox> windows;
        for (const auto& window : canvasWindows())
            windows.push_back(canvasBox(window));
        return makeMinimap(MONITOR, viewInCanvas(), std::move(windows));
    }

    std::optional<SMinimap> CCanvas::desktopMinimap(const PHLMONITOR& monitor) const {
        const auto WORKSPACE = monitor ? monitor->m_activeWorkspace : nullptr;
        if (m_paused || !WORKSPACE || !Mode::isExpanse(WORKSPACE) || (live() && monitor == m_monitor.lock() && decorated()))
            return std::nullopt;
        std::vector<CBox> windows;
        for (const auto& window : Desktop::windowState()->windows())
            if (window->m_isMapped && !window->m_pinned && window->m_workspace == WORKSPACE && !Fullscreen::controller()->isFullscreen(window))
                windows.push_back(canvasBox(window));
        // Mid-glide, the view moves over it.
        const bool GLIDING = live() && monitor == m_monitor.lock();
        return makeMinimap(monitor, GLIDING ? viewInCanvas() : CBox{monitor->m_position, monitor->m_size}, std::move(windows));
    }

    std::optional<SSpacesBar> CCanvas::desktopSpacesBar(const PHLMONITOR& monitor) const {
        const auto MAP = desktopMinimap(monitor);
        return MAP ? spacesBarBeside(monitor, monitor->m_activeWorkspace, *MAP) : std::nullopt;
    }

    void CCanvas::damageDesktopMaps() const {
        for (const auto& monitor : State::monitorState()->monitors()) {
            const auto MAP = monitor && monitor->m_enabled ? desktopMinimap(monitor) : std::nullopt;
            if (!MAP)
                continue;
            CBox area = MAP->box;
            if (const auto BAR = spacesBarBeside(monitor, monitor->m_activeWorkspace, *MAP))
                area = unite(area, BAR->box.copy().expand(20));
            g_pHyprRenderer->damageBox(area);
        }
    }

    std::vector<PHLWINDOW> CCanvas::canvasWindows() const {
        std::vector<PHLWINDOW> windows;
        for (const auto& window : Desktop::windowState()->windows()) {
            if (isCanvasWindow(window))
                windows.push_back(window);
        }
        return windows;
    }

    CBox CCanvas::usableArea() const {
        return usableAreaOf(monitor());
    }

    CBox CCanvas::usableAreaOf(const PHLMONITOR& monitor) const {
        if (!monitor)
            return {};
        CBox area = monitor->logicalBoxMinusReserved();
        if (m_screenOverride) {
            area.w = m_screenOverride->x;
            area.h = m_screenOverride->y;
        }
        return area;
    }

    bool CCanvas::onCanvasMonitor(const Vector2D& pos) const {
        const auto MONITOR = m_monitor.lock();
        return live() && MONITOR && CBox{MONITOR->m_position, MONITOR->m_size}.containsPoint(pos);
    }

    bool CCanvas::offItsScreen(const PHLWINDOW& window) {
        // Judged on its own monitor: a window parked over another monitor
        // takes Hyprland's monitor focus there with it.
        if (!window)
            return false;
        SOnMonitor here{*this, window->m_monitor.lock()};
        return isCanvasWindow(window) && !fullyVisible(window);
    }

    bool CCanvas::fullyVisible(PHLWINDOW window) const {
        // Full screen covers the bar's strip too, and is on screen by definition.
        if (Fullscreen::controller()->isFullscreen(window))
            return true;
        const CBox AREA = usableArea().expand(1);
        const CBox BOX  = screenBox(window);
        return BOX.x >= AREA.x && BOX.y >= AREA.y && BOX.x + BOX.w <= AREA.x + AREA.w && BOX.y + BOX.h <= AREA.y + AREA.h;
    }

    SCamera CCanvas::homeCamera() const {
        const auto MONITOR = monitor();
        return {MONITOR ? MONITOR->m_position : Vector2D{}, 1.0};
    }

    SCamera CCanvas::centredOn(const Vector2D& point, double scale) const {
        const auto MONITOR = monitor();
        if (!MONITOR)
            return homeCamera();
        return {point - (usableArea().middle() - MONITOR->m_position) / scale, scale};
    }

    SCamera CCanvas::zoomedAround(const SCamera& camera, double scale, const Vector2D& anchor) const {
        const auto MONITOR = monitor();
        if (!MONITOR)
            return camera;
        // The canvas point under the anchor stays put.
        const double   S     = std::clamp(scale, MIN_SCALE, MAX_SCALE);
        const Vector2D LOCAL = anchor - MONITOR->m_position;
        const Vector2D POINT = camera.origin + LOCAL / camera.scale;
        return {POINT - LOCAL / S, S};
    }

    CBox CCanvas::viewCentre() const {
        const auto    MONITOR = monitor();
        const SCamera CAMERA  = live() ? m_camera : homeCamera();
        if (!MONITOR)
            return {};
        return {CAMERA.origin + (usableArea().middle() - MONITOR->m_position) / CAMERA.scale, Vector2D{}};
    }

    CBox CCanvas::viewInCanvas() const {
        const auto MONITOR = monitor();
        if (!MONITOR)
            return {};
        const Vector2D A = toCanvas(MONITOR->m_position), B = toCanvas(MONITOR->m_position + MONITOR->m_size);
        return {A, B - A};
    }

    SCamera CCanvas::fitCamera(double maxScale) const {
        const auto WINDOWS = canvasWindows();
        if (WINDOWS.empty())
            return centredOn(viewCentre().pos(), 0.5);

        CBox bounds = canvasBox(WINDOWS.front());
        for (const auto& window : WINDOWS)
            bounds = unite(bounds, canvasBox(window));
        bounds.expand(FIT_INSET);

        const CBox   AREA  = usableArea();
        const double SCALE = std::max(std::min({AREA.w / std::max(bounds.w, 1.0), AREA.h / std::max(bounds.h, 1.0), maxScale}), MIN_SCALE);
        return centredOn(bounds.middle(), SCALE);
    }

    SCamera CCanvas::cameraFor(PHLWINDOW window) const {
        const auto MONITOR = monitor();
        if (!MONITOR)
            return homeCamera();

        const CBox WINDOW = canvasBox(window);
        const CBox AREA   = usableArea();

        // Centred in the usable area; a window too big for it lines up with
        // the area's top-left corner instead.
        const double SCREENX = WINDOW.w <= AREA.w ? AREA.x + (AREA.w - WINDOW.w) / 2.0 : AREA.x;
        const double SCREENY = WINDOW.h <= AREA.h ? AREA.y + (AREA.h - WINDOW.h) / 2.0 : AREA.y;

        return {Vector2D{std::round(WINDOW.x - (SCREENX - MONITOR->m_position.x)), std::round(WINDOW.y - (SCREENY - MONITOR->m_position.y))}, 1.0};
    }

    Vector2D CCanvas::toScreen(const Vector2D& canvasPoint) const {
        const auto MONITOR = monitor();
        if (!MONITOR || !live())
            return canvasPoint;
        return MONITOR->m_position + (canvasPoint - m_camera.origin) * m_camera.scale;
    }

    Vector2D CCanvas::toCanvas(const Vector2D& screenPoint) const {
        const auto MONITOR = monitor();
        if (!MONITOR || !live())
            return screenPoint;
        return m_camera.origin + (screenPoint - MONITOR->m_position) / m_camera.scale;
    }

    CBox CCanvas::screenBox(PHLWINDOW window) const {
        if (!window)
            return {};
        const CBox BOX = drawnBox(window);
        return {toScreen(BOX.pos()), BOX.size() * scale()};
    }

    CBox CCanvas::closeButton(const CBox& screen) {
        return {screen.x + screen.w - CLOSE_INSET - CLOSE_SIZE, screen.y + CLOSE_INSET, CLOSE_SIZE, CLOSE_SIZE};
    }

    PHLWINDOW CCanvas::windowAt(const Vector2D& pos) const {
        if (const auto MAP = minimap(); MAP && MAP->box.containsPoint(pos))
            return nullptr;
        if (const auto BAR = spacesBar(); BAR && BAR->box.containsPoint(pos))
            return nullptr;
        // As Hyprland's pointer at 100%: through a window where none of it
        // takes input, or where what takes it isn't drawn.
        const auto WINDOWS = canvasWindows();
        for (const auto& window : WINDOWS | std::views::reverse) {
            const CBox BOX  = screenBox(window);
            const auto ROOT = window->resource();
            if (!BOX.containsPoint(pos) || !ROOT)
                continue;
            if (drawnPart(ROOT->at((pos - BOX.pos()) / scale(), true).first))
                return window;
        }
        return nullptr;
    }

    // The file this plugin was loaded from, so its Omarchy plugin can tell its
    // own build from one loaded another way: hyprctl plugin list doesn't say.
    static std::string library() {
        Dl_info info;
        return dladdr(reinterpret_cast<void*>(&library), &info) && info.dli_fname ? info.dli_fname : "";
    }

    std::string CCanvas::stateJson() const {
        static constexpr const char* STATES[] = {"idle", "opening", "overview", "gliding"};

        std::string windows;
        for (const auto& window : canvasWindows()) {
            const CBox CANVAS = canvasBox(window);
            const CBox SCREEN = screenBox(window);
            if (!windows.empty())
                windows += ",";
            windows += std::format(R"({{"title":"{}","class":"{}","floating":{},"selected":{},"canvas":[{:.0f},{:.0f},{:.0f},{:.0f}],"screen":[{:.0f},{:.0f},{:.0f},{:.0f}]}})",
                                   jsonEscape(window->m_title), jsonEscape(window->m_class), window->m_isFloating, isSelected(window), CANVAS.x + scrolledFor(window->m_workspace).x,
                                   CANVAS.y + scrolledFor(window->m_workspace).y, CANVAS.w, CANVAS.h, SCREEN.x, SCREEN.y, SCREEN.w, SCREEN.h);
        }

        std::string spaces;
        if (const auto BAR = spacesBar())
            for (const auto& tile : BAR->tiles)
                spaces += std::format(R"({}{{"name":"{}","windows":{},"current":{},"hovered":{},"tile":[{:.0f},{:.0f},{:.0f},{:.0f}]}})", spaces.empty() ? "" : ",",
                                      jsonEscape(tile.name), tile.windows.size(), tile.current, tile.hovered, tile.box.x, tile.box.y, tile.box.w, tile.box.h);

        const auto HOVER     = m_hover.lock();
        const auto TARGET    = m_target.lock();
        const auto WORKSPACE = workspace();
        const auto MARQUEE   = marquee();
        const auto MAP       = minimap();
        const auto HINT      = m_offscreenHint.lock();
        const auto SCROLLED  = scrolledFor(WORKSPACE);
        return std::format(R"({{"state":"{}","paused":{},"workspace":"{}","scale":{:.3f},"origin":[{:.1f},{:.1f}],"scrolled":[{:.1f},{:.1f}],"autoCentre":{},"wallpaper":{},"names":{},"logging":{},"viewPlaced":{},"hotCorner":"{}","hover":"{}","target":"{}","marquee":{},"minimap":{},"offscreenNotice":"{}","lastAnimation":"{}","glides":{},"library":"{}","windows":[{}],"spaces":[{}]}})",
                           STATES[m_state], m_paused, WORKSPACE ? jsonEscape(WORKSPACE->m_name) : "", m_camera.scale, m_camera.origin.x, m_camera.origin.y, SCROLLED.x,
                           SCROLLED.y, m_autoCentre, wallpaper(), names(), Log::fileOn(), m_viewPlaced, jsonEscape(g_hotCorner.corner()), HOVER ? jsonEscape(HOVER->m_title) : "", TARGET ? jsonEscape(TARGET->m_title) : "",
                           MARQUEE ? std::format("[{:.1f},{:.1f},{:.1f},{:.1f}]", MARQUEE->x, MARQUEE->y, MARQUEE->w, MARQUEE->h) : "null",
                           MAP ? std::format("[{:.0f},{:.0f},{:.0f},{:.0f}]", MAP->box.x, MAP->box.y, MAP->box.w, MAP->box.h) : "null", HINT ? jsonEscape(HINT->m_class) : "", m_lastAnimation, m_glides, jsonEscape(library()),
                           windows, spaces) +
            "\n";
    }

    void CCanvas::reset() {
        // Leaving any other way than picking a window: a full-screen window
        // gets full screen back.
        if (live())
            restoreFullscreen();
        m_state     = STATE_IDLE;
        m_animating = false;
        m_target.reset();
        m_hover.reset();
        m_hoverSpace.reset();
        m_selected.clear();
        m_drag = {};
        m_guides.clear();
        m_swallowedKeys.clear();
        m_spaceHeld = false;
        m_pinching  = false;
        m_diving    = false;
        m_camera    = homeCamera();
        stopCoasting();
        updateCursor();
    }
}
