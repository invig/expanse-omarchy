// End-of-scroll alignment must not stall the compositor when a client has
// mapped thousands of windows into the current view.
//
// scrollEnded() is the compositor-thread timer callback (and the coasting
// stop) that runs this search. The bodies under test are copied from the
// plugin sources at build time, so a fix in those functions is what this
// binary runs.

#include "../src/Arrange.hpp"
#include "../src/Log.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <csignal>
#include <memory>
#include <string>
#include <sys/time.h>
#include <vector>

namespace Fullscreen {
    // Window geometry is supplied by the harness. Nothing here is fullscreen
    // unless the test says so; the real controller is what the plugin calls.
    struct CController {
        template <typename T>
        bool isFullscreen(const T& window) const {
            return window && window->fullscreen;
        }
    };

    inline CController* controller() {
        static CController instance;
        return &instance;
    }
}

namespace Expanse::Log {
    void line(const std::string&) {}
}

namespace Expanse {

    struct SCamera {
        Vector2D origin;
        double   scale = 1.0;
    };

    // A mapped window as screenBox() would report it: global logical pixels.
    struct SClientWindow {
        CBox screen;
        bool fullscreen = false;
    };

    using PHLWINDOW = std::shared_ptr<SClientWindow>;

    class CCanvas {
      public:
        enum eState : uint8_t { STATE_IDLE, STATE_OPENING, STATE_OVERVIEW, STATE_GLIDING };

        struct SDrag {
            enum eKind : uint8_t { DRAG_NONE, DRAG_PAN, DRAG_WINDOW, DRAG_MARQUEE, DRAG_MINIMAP } kind = DRAG_NONE;
        };

        bool live() const {
            return m_state != STATE_IDLE;
        }

        CBox usableArea() const {
            return m_screen;
        }

        std::vector<PHLWINDOW> canvasWindows() const {
            return m_windows;
        }

        CBox screenBox(PHLWINDOW window) const {
            return window ? window->screen : CBox{};
        }

        void animateTo(const SCamera& to, eState, double) {
            m_settled = to;
            m_snapped = true;
        }

        eState m_state     = STATE_OVERVIEW;
        bool   m_animating = false;
        struct {
            bool active = false;
        } m_coast;
        SCamera              m_camera;
        SDrag                m_drag;
        CBox                 m_screen{0, 0, 1920, 1080};
        std::vector<PHLWINDOW> m_windows;
        bool                 m_snapped = false;
        SCamera              m_settled{};

        void scrollEnded();
        SCamera snappedCamera() const;
    };
}

#include "snap_extracted.inc"

namespace {

    int failures = 0;

    void expect(bool ok, const char* name, const char* detail) {
        if (ok)
            return;
        ++failures;
        std::fprintf(stderr, "FAIL %s: %s\n", name, detail);
    }

    Expanse::PHLWINDOW windowAt(double x, double y, double w, double h) {
        auto window    = std::make_shared<Expanse::SClientWindow>();
        window->screen = CBox{x, y, w, h};
        return window;
    }

    // One wheel tick pans by tens of pixels (WHEEL_PAN). A window that then
    // straddles the screen edge is the case scrollEnded exists for, and it is
    // the case that disables the all-whole early return.
    void cutOffByTheLeftEdge(Expanse::CCanvas& canvas, int count) {
        canvas.m_windows.clear();
        canvas.m_windows.reserve(count);
        for (int i = 0; i < count; ++i)
            canvas.m_windows.push_back(windowAt(-10, 100, 80, 80));
        canvas.m_state        = Expanse::CCanvas::STATE_OVERVIEW;
        canvas.m_animating    = false;
        canvas.m_coast.active = false;
        canvas.m_drag.kind    = Expanse::CCanvas::SDrag::DRAG_NONE;
        canvas.m_camera       = {.origin = {0, 0}, .scale = 1};
        canvas.m_snapped      = false;
    }

    void onBudget(int) {
        std::fprintf(stderr, "FAIL thousands of in-view windows stall end-of-scroll alignment\n");
        _exit(1);
    }

    void armBudget() {
        struct sigaction action{};
        action.sa_handler = onBudget;
        sigaction(SIGALRM, &action, nullptr);
        itimerval timer{};
        timer.it_value.tv_usec = 750000;
        setitimer(ITIMER_REAL, &timer, nullptr);
    }

    void disarmBudget() {
        itimerval timer{};
        setitimer(ITIMER_REAL, &timer, nullptr);
    }

}

int main() {
    using clock = std::chrono::steady_clock;

    {
        Expanse::CCanvas canvas;
        cutOffByTheLeftEdge(canvas, 1);
        canvas.scrollEnded();
        const double moved = canvas.m_snapped ? canvas.m_settled.origin.distance(canvas.m_camera.origin) : 0;
        expect(canvas.m_snapped && moved > 0.5, "one cut-off window still snaps when the scroll ends",
               "alignment did not move the view");
    }

    {
        // A few thousand windows stacked on the same cut-off spot. Candidates
        // are not deduplicated, and every candidate pair walks every window.
        constexpr int COUNT = 2000;
        Expanse::CCanvas canvas;
        cutOffByTheLeftEdge(canvas, COUNT);
        armBudget();
        const auto start = clock::now();
        canvas.scrollEnded();
        const auto ms = std::chrono::duration<double, std::milli>(clock::now() - start).count();
        disarmBudget();
        std::printf("end-of-scroll alignment with %d in-view windows: %.1f ms\n", COUNT, ms);
        expect(ms < 750, "thousands of in-view windows do not stall end-of-scroll alignment",
               "the search outran the compositor budget");
    }

    if (failures == 0)
        std::printf("scroll snap: bounded\n");
    return failures == 0 ? 0 : 1;
}
