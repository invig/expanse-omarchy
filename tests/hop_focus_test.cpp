// Directional hop must not focus a window the user cannot click or see.
//
// Super+arrow calls CCanvas::hop, and every state of hop (idle, overview,
// gliding) asks CCanvas::nearest. nearest forwards every canvas window's
// rectangle to nearestBox and focuses whatever that returns
// (src/Canvas.cpp, CCanvas::nearest). nearestBox scores row overlap and gap
// only (src/Nearest.cpp). An empty wl_surface input region and a surface
// that paints nothing are invisible to that choice.
//
// These tests are the spec for the fix. They fail while hop will focus such
// a window, and they pass once it will not.
//
// A window is not a hop target when either of these is true:
//   * its committed input region is empty (wl_surface.set_input_region of an
//     empty region: inputIsInfinite is false and effectiveInputRegion() is
//     empty). The default infinite region is a normal window and stays eligible.
//   * it covers no opaque pixels. wp_alpha_modifier_v1 multiplier 0
//     (m_alphaModifier) does that for the whole surface. A buffer whose pixels
//     are all transparent does too, with the multiplier left at 1.
//     wl_surface's opaque region is not that test: Hyprland starts it empty
//     for every surface, including ordinary windows that do paint.
//
// CCanvas::nearest must call Expanse::hopTarget and must decide the hittable
// bit from those two facts. A strong definition of hopTarget replaces the
// weak one below; do not define it inline in a header.
//
// Build and run from the repository root, against Hyprland 0.56's hyprutils:
//
//   g++ -std=c++2b -O1 -g tests/hop_focus_test.cpp src/Nearest.cpp src/Arrange.cpp \
//     -o .build/hop_focus_test $(pkg-config --cflags --libs hyprutils)
//   .build/hop_focus_test
//
// The command exits non-zero while the vulnerability is present.

#include "../src/Arrange.hpp"
#include "../src/Nearest.hpp"

#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

using namespace Expanse;

namespace Expanse {
    // `hittable[i]` is 0 when window i must not take focus (empty input region
    // or no opaque pixels), and 1 when it may. The result is an index into
    // `boxes`, or none. `hittable.size()` must equal `boxes.size()`.
    std::optional<size_t> hopTarget(eDirection direction, const CBox& from, const std::vector<CBox>& boxes, const std::vector<uint8_t>& hittable);
}

// The current hop rule: every rectangle is a candidate. A strong hopTarget
// in the program replaces this.
__attribute__((weak)) std::optional<size_t> Expanse::hopTarget(eDirection direction, const CBox& from, const std::vector<CBox>& boxes, const std::vector<uint8_t>& hittable) {
    (void)hittable;
    return nearestBox(direction, from, boxes);
}

static int failures = 0;

static void fail(const std::string& name, const std::string& detail) {
    ++failures;
    std::cerr << "FAIL " << name << ": " << detail << "\n";
}

static std::string readFile(const std::string& path) {
    std::ifstream in(path);
    if (!in)
        return {};
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

static std::string stripComments(const std::string& src) {
    std::string out;
    out.reserve(src.size());
    for (size_t i = 0; i < src.size(); ++i) {
        if (src[i] == '/' && i + 1 < src.size() && src[i + 1] == '/') {
            i += 2;
            while (i < src.size() && src[i] != '\n')
                ++i;
            if (i < src.size())
                out += '\n';
            continue;
        }
        if (src[i] == '/' && i + 1 < src.size() && src[i + 1] == '*') {
            i += 2;
            while (i + 1 < src.size() && !(src[i] == '*' && src[i + 1] == '/'))
                ++i;
            if (i + 1 < src.size())
                ++i;
            continue;
        }
        out += src[i];
    }
    return out;
}

static std::string functionBody(const std::string& src, const std::string& signature) {
    const auto POS = src.find(signature);
    if (POS == std::string::npos)
        return {};
    const auto OPEN = src.find('{', POS);
    if (OPEN == std::string::npos)
        return {};
    int depth = 0;
    for (size_t i = OPEN; i < src.size(); ++i) {
        if (src[i] == '{')
            ++depth;
        else if (src[i] == '}') {
            --depth;
            if (depth == 0)
                return src.substr(OPEN, i - OPEN + 1);
        }
    }
    return {};
}

static std::string indexText(const std::optional<size_t>& index) {
    return index ? std::to_string(*index) : "none";
}

// Geometry-only selection must pick `attacker`. hopTarget must not: it must
// pick `want` (none, when no hittable window lies that way).
static void expectSkips(const std::string& name, eDirection direction, const CBox& from, const std::vector<CBox>& boxes, const std::vector<uint8_t>& hittable, size_t attacker,
                        std::optional<size_t> want) {
    const auto GEOMETRY = nearestBox(direction, from, boxes);
    if (GEOMETRY != attacker) {
        fail(name, "the layout is not an attack: nearestBox picked " + indexText(GEOMETRY) + ", not the unhittable window " + std::to_string(attacker));
        return;
    }
    const auto GOT = hopTarget(direction, from, boxes, hittable);
    if (GOT != want)
        fail(name, "hop target is " + indexText(GOT) + ", want " + indexText(want));
}

static void expectHittableStillWins(const std::string& name, eDirection direction, const CBox& from, const std::vector<CBox>& boxes, size_t want) {
    std::vector<uint8_t> hittable(boxes.size(), 1);
    const auto           GOT = hopTarget(direction, from, boxes, hittable);
    if (GOT != want)
        fail(name, "a visible window was not the hop target: got " + indexText(GOT) + ", want " + std::to_string(want));
}

int main() {
    const CBox SCREEN{0, 0, 1920, 1080};
    const CBox FRONT{200, 200, 900, 700};
    const auto SPOT = Arrange::freeSpot({420, 24}, {FRONT}, FRONT, FRONT.middle(), SCREEN, false);
    if (!SPOT) {
        fail("free spot beside the front window", "freeSpot returned nowhere");
        return 1;
    }
    const CBox ATTACKER{*SPOT, Vector2D{420, 24}};
    // A real window further along the same row, past the strip freeSpot just opened.
    const CBox NEIGHBOR{1600, 220, 280, 500};
    if (!(ATTACKER.x > FRONT.x + FRONT.w && ATTACKER.y < FRONT.y + FRONT.h && ATTACKER.y + ATTACKER.h > FRONT.y))
        fail("free spot shares the front window's row", "spot is " + std::to_string(ATTACKER.x) + "," + std::to_string(ATTACKER.y));

    const std::vector<CBox> ROW{ATTACKER, NEIGHBOR};

    expectSkips("right: empty input region is nearer than the real window", DIRECTION_RIGHT, FRONT, ROW, {0, 1}, 0, 1);
    expectSkips("right: no opaque pixels is nearer than the real window", DIRECTION_RIGHT, FRONT, ROW, {0, 1}, 0, 1);
    expectSkips("right: empty input region and no opaque pixels", DIRECTION_RIGHT, FRONT, ROW, {0, 1}, 0, 1);
    expectSkips("right: the only window that way cannot take the keyboard", DIRECTION_RIGHT, FRONT, {ATTACKER}, {0}, 0, std::nullopt);

    // Same gap relationship in the other three directions. freeSpot tries right
    // first; hop() asks nearest() for whichever arrow the user pressed.
    const CBox LEFT_FROM{700, 200, 900, 700};
    const CBox LEFT_ATTACKER{700 - 20 - 420, 200, 420, 24};
    const CBox LEFT_NEIGHBOR{40, 220, 200, 500};
    expectSkips("left: empty input region is nearer than the real window", DIRECTION_LEFT, LEFT_FROM, {LEFT_ATTACKER, LEFT_NEIGHBOR}, {0, 1}, 0, 1);

    const CBox UP_FROM{200, 700, 500, 300};
    const CBox UP_ATTACKER{200, 700 - 20 - 24, 500, 24};
    const CBox UP_NEIGHBOR{220, 80, 400, 200};
    expectSkips("up: empty input region is nearer than the real window", DIRECTION_UP, UP_FROM, {UP_ATTACKER, UP_NEIGHBOR}, {0, 1}, 0, 1);

    const CBox DOWN_FROM{200, 100, 500, 300};
    const CBox DOWN_ATTACKER{200, 100 + 300 + 20, 500, 24};
    const CBox DOWN_NEIGHBOR{220, 700, 400, 200};
    expectSkips("down: empty input region is nearer than the real window", DIRECTION_DOWN, DOWN_FROM, {DOWN_ATTACKER, DOWN_NEIGHBOR}, {0, 1}, 0, 1);

    // A transparent window in the cone, not only one that shares the row.
    const CBox CONE_FROM{0, 0, 100, 100};
    const CBox CONE_ATTACKER{150, 0, 40, 40};
    const CBox CONE_NEIGHBOR{200, 80, 100, 100};
    expectSkips("right: an unhittable window in the row loses to a hittable one in the cone", DIRECTION_RIGHT, CONE_FROM, {CONE_ATTACKER, CONE_NEIGHBOR}, {0, 1}, 0, 1);

    // A short window the user can click and see is still the nearest hop.
    expectHittableStillWins("right: a short visible window still wins", DIRECTION_RIGHT, FRONT, ROW, 0);
    expectHittableStillWins("left: a visible window still wins", DIRECTION_LEFT, LEFT_FROM, {LEFT_ATTACKER, LEFT_NEIGHBOR}, 0);
    expectHittableStillWins("up: a visible window still wins", DIRECTION_UP, UP_FROM, {UP_ATTACKER, UP_NEIGHBOR}, 0);
    expectHittableStillWins("down: a visible window still wins", DIRECTION_DOWN, DOWN_FROM, {DOWN_ATTACKER, DOWN_NEIGHBOR}, 0);

    {
        const auto GOT = hopTarget(DIRECTION_RIGHT, FRONT, ROW, {0});
        if (GOT)
            fail("hittable flags must cover every candidate", "hop target is " + indexText(GOT) + " with a short flag list");
    }
    {
        const auto GOT = hopTarget(DIRECTION_RIGHT, FRONT, {}, {});
        if (GOT)
            fail("no candidates", "hop target is " + indexText(GOT));
    }

    // On-screen placement (auto-centre off passes onScreenOnly) is the same row.
    const auto ON_SCREEN = Arrange::freeSpot({420, 24}, {FRONT}, FRONT, FRONT.middle(), SCREEN, true);
    if (!ON_SCREEN)
        fail("on-screen free spot", "freeSpot returned nowhere");
    else {
        const CBox PLACED{*ON_SCREEN, Vector2D{420, 24}};
        expectSkips("right: on-screen empty-input strip", DIRECTION_RIGHT, FRONT, {PLACED, NEIGHBOR}, {0, 1}, 0, 1);
    }

    // The selector hop() actually calls has to be this rule, in every state.
    const auto CANVAS = stripComments(readFile("src/Canvas.cpp"));
    if (CANVAS.empty())
        fail("read src/Canvas.cpp", "run this test from the repository root");
    else {
        const auto NEAREST = functionBody(CANVAS, "PHLWINDOW CCanvas::nearest(");
        const auto HOP     = functionBody(CANVAS, "void CCanvas::hop(");
        if (NEAREST.empty())
            fail("CCanvas::nearest is present", "signature not found");
        else {
            if (NEAREST.find("hopTarget(") == std::string::npos)
                fail("CCanvas::nearest calls hopTarget", "nearest still scores rectangles only");
            if (NEAREST.find("effectiveInputRegion") == std::string::npos)
                fail("CCanvas::nearest reads the input region", "effectiveInputRegion is not used");
            if (NEAREST.find("m_alphaModifier") == std::string::npos)
                fail("CCanvas::nearest reads surface opacity", "m_alphaModifier is not used");
        }
        if (HOP.empty())
            fail("CCanvas::hop is present", "signature not found");
        else {
            size_t calls = 0;
            for (size_t at = 0; (at = HOP.find("nearest(", at)) != std::string::npos; at += 8)
                ++calls;
            if (calls < 4)
                fail("every hop state uses nearest", "found " + std::to_string(calls) + " nearest() calls, want 4 (gliding, overview, fullscreen, idle)");
        }
    }

    if (failures == 0)
        std::cout << "hop focus: all cases pass\n";
    else
        std::cerr << failures << " hop-focus case(s) failed\n";
    return failures == 0 ? 0 : 1;
}
