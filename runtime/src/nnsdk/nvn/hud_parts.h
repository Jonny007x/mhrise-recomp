#pragma once
// The HUD layout (Settings → Display → HUD layout): the player drags and sizes any piece of the game's 2D interface,
// at draw level, the way the MHGU port moves its HUD.
//
// The game's interface is drawn as 2D quads into the 1280x720 UI target by one vertex shader (kUiVertexPrint). The
// vertices are local to each element; where the element goes is the world matrix in the shader's first constant
// buffer, written before each draw with UpdateUniformBuffer: floats 32..34 and 36..38 its x and y axes, 44..45 its
// place, in a 1920x1080 canvas.
//
// A piece is what the editor shows a frame for: a run of elements drawn one after another whose boxes touch. The game
// draws each of its GUI elements (the health bars, the buddies, the item bar, a menu's window) in one run, so the runs
// split the screen the way the game does; a run that sits inside another one's box (a monster's icon on the minimap)
// goes with that one. A piece the player moved is saved with its box and the places of its elements (its anchors), and an element is moved when its
// place is in the box while the piece is on the screen, that is, while one of its anchors was drawn in the last
// frame. That is what keeps a layout situational: the village's Outpost Progress sits where a hunt's monster icons
// do, but at other places, so moving the icons leaves it alone; a menu's window is only moved while that menu shows.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>

namespace nvn::hud {

constexpr uint64_t kUiVertexPrint = 0xd64b6df7a07194d4ull;
constexpr int kMatrixFloat = 32;  // the world matrix's first float in the buffer
constexpr int kMatrixFloats = 16;
constexpr int kMaxPieces = 48;
constexpr int kMaxAnchors = 64;
constexpr float kAnchorSlack = 1.5f;  // canvas pixels: the same place, give or take rounding
constexpr float kBoxSlack = 12.0f;    // an element just outside the saved box (a bar that grew) still goes with it
constexpr float kTouch = 24.0f;       // a draw this close to the run before it is the same element

struct Box {
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    bool empty() const { return x0 > x1; }
    void add(float x, float y) {
        x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
    }
    void add(const Box& b) {
        if (!b.empty()) add(b.x0, b.y0), add(b.x1, b.y1);
    }
    bool holds(float x, float y, float slack) const {
        return x >= x0 - slack && x <= x1 + slack && y >= y0 - slack && y <= y1 + slack;
    }
    bool near(const Box& b, float gap) const {
        return b.x0 <= x1 + gap && x0 <= b.x1 + gap && b.y0 <= y1 + gap && y0 <= b.y1 + gap;
    }
    float area() const { return empty() ? 0 : (x1 - x0) * (y1 - y0); }
};

struct Place {
    float x, y;
};

// One element as drawn: its place and its box on the canvas
struct Element {
    Place place;
    Box box;
};

// The element's box: its vertices' local box through the matrix (m: 16 floats, column-major)
inline Box element_box(const float* m, float lx0, float ly0, float lx1, float ly1) {
    Box b;
    const float xs[2] = {lx0, lx1}, ys[2] = {ly0, ly1};
    for (float x : xs)
        for (float y : ys) b.add(m[0] * x + m[4] * y + m[12], m[1] * x + m[5] * y + m[13]);
    b.add(m[12], m[13]);
    return b;
}

struct Piece {
    Box box;  // where it is by default
    std::vector<Place> anchors;
    float dx = 0, dy = 0, scale_x = 1, scale_y = 1;  // (each axis on its own: a piece can be made narrower only)
    bool on_screen = false, seen = false;  // (its anchors drawn in the last frame / this one so far)

    bool owns_anchor(Place p) const {
        for (const Place& a : anchors)
            if (std::fabs(a.x - p.x) <= kAnchorSlack && std::fabs(a.y - p.y) <= kAnchorSlack) return true;
        return false;
    }
};

// Sized about the piece's middle, on the screen's axes, then offset (m: the element's matrix)
inline void place(float* m, const Piece& p) {
    const float cx = (p.box.x0 + p.box.x1) / 2, cy = (p.box.y0 + p.box.y1) / 2;
    m[0] *= p.scale_x, m[4] *= p.scale_x, m[2] *= p.scale_x;
    m[1] *= p.scale_y, m[5] *= p.scale_y, m[6] *= p.scale_y;
    m[12] = cx + (m[12] - cx) * p.scale_x + p.dx;
    m[13] = cy + (m[13] - cy) * p.scale_y + p.dy;
}

inline bool on_canvas(const Box& b) { return !b.empty() && b.x1 >= 0 && b.x0 <= 1920 && b.y1 >= 0 && b.y0 <= 1080; }

inline bool inside(const Box& small, const Box& big) {
    return small.x0 >= big.x0 && small.x1 <= big.x1 && small.y0 >= big.y0 && small.y1 <= big.y1;
}

// A wider (or narrower) picture than 16:9: the interface is stretched with it, and narrowed back by `squeeze` about the
// middle of the screen, so it keeps its own shape and its 16:9 layout in the middle; the HUD layout's editor takes a
// piece out into the extra width. A run that starts with text (a name over a character, drawn where the 3D puts it)
// narrows about its own place instead, so it stays over what it names.
constexpr float kTextKind = 30.0f;  // (the float after the matrix: the kind of draw, 30 for text)

inline float squeeze_anchor(float kind, Place place) { return kind == kTextKind ? place.x : 960.0f; }

// A backdrop (a loading screen's picture, a menu's full-screen background) is as wide as the screen: it is meant to
// fill it, so it keeps the stretch. A wide one that doesn't reach both edges (a menu's highlight bar, cut to its window
// by the window) keeps its width but goes where the rest of its window goes (shift): narrowed, the bar ended short; left
// where it was, it stuck out of the window's left side on a stretched picture.
constexpr float kBackdropWidth = 1600.0f;
constexpr float kScreenEdge = 40.0f;  // (how close to each edge "the whole width" is)

inline void squeeze(float* m, float anchor_x, float squeeze) {
    m[0] /= squeeze;
    m[4] /= squeeze;
    m[12] = anchor_x + (m[12] - anchor_x) / squeeze;
}

inline void shift(float* m, float anchor_x, float squeeze) { m[12] = anchor_x + (m[12] - anchor_x) / squeeze; }

// The frame's elements, in the order they were drawn, grouped into pieces (see above)
inline std::vector<Piece> group(const std::vector<Element>& elements) {
    std::vector<Piece> runs;
    for (const Element& e : elements) {
        if (!on_canvas(e.box)) continue;  // (hidden off the screen)
        if (runs.empty() || !runs.back().box.near(e.box, kTouch)) runs.emplace_back();
        Piece& p = runs.back();
        p.box.add(e.box);
        if (static_cast<int>(p.anchors.size()) < kMaxAnchors && !p.owns_anchor(e.place)) p.anchors.push_back(e.place);
    }
    std::vector<Piece> pieces;
    for (size_t i = 0; i < runs.size(); i++) {
        int host = -1;
        for (size_t j = 0; j < runs.size(); j++)
            if (j != i && runs[j].box.area() > runs[i].box.area() && inside(runs[i].box, runs[j].box) &&
                (host < 0 || runs[j].box.area() < runs[host].box.area()))
                host = static_cast<int>(j);
        if (host < 0) pieces.push_back(runs[i]);
    }
    return pieces;  // (the runs inside another keep no frame: they move with it, by its box)
}

// mhr.ini hud_piece.N = "x0,y0,x1,y1,dx,dy,width[,height]|ax:ay ax:ay ..." (sizes in percent; no height: the width's)
inline bool parse_piece(const std::string& text, Piece* out) {
    Piece p;
    float width = 100, height = -1;
    const int read = sscanf(text.c_str(), "%f,%f,%f,%f,%f,%f,%f,%f", &p.box.x0, &p.box.y0, &p.box.x1, &p.box.y1, &p.dx,
                            &p.dy, &width, &height);
    if (read < 7) return false;
    if (read < 8) height = width;
    p.scale_x = std::clamp(width, 30.0f, 300.0f) / 100.0f;
    p.scale_y = std::clamp(height, 30.0f, 300.0f) / 100.0f;
    p.dx = std::clamp(p.dx, -3840.0f, 3840.0f);  // (out into a wide screen's extra width too)
    p.dy = std::clamp(p.dy, -1080.0f, 1080.0f);
    const size_t bar = text.find('|');
    if (bar == std::string::npos) return false;
    const char* s = text.c_str() + bar + 1;
    Place a;
    int used = 0;
    while (static_cast<int>(p.anchors.size()) < kMaxAnchors && sscanf(s, " %f:%f%n", &a.x, &a.y, &used) == 2) {
        p.anchors.push_back(a);
        s += used;
    }
    if (p.anchors.empty() || p.box.empty()) return false;
    *out = std::move(p);
    return true;
}

// The pieces for the editor (hud_pieces.txt): "x0 y0 x1 y1|ax:ay ax:ay ..." per line
inline std::string describe(const std::vector<Piece>& pieces) {
    std::string out;
    char b[64];
    for (const Piece& p : pieces) {
        snprintf(b, sizeof b, "%.1f %.1f %.1f %.1f|", p.box.x0, p.box.y0, p.box.x1, p.box.y1);
        out += b;
        for (const Place& a : p.anchors) snprintf(b, sizeof b, " %.1f:%.1f", a.x, a.y), out += b;
        out += '\n';
    }
    return out;
}

}  // namespace nvn::hud
