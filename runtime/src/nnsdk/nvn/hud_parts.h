#pragma once
// The parts of the game's HUD the player moves and sizes (Settings -> Display -> HUD layout), at draw level.
//
// The HUD is drawn as 2D quads into the 1280x720 UI target by one vertex shader (print kHudVertexPrint). Its vertices
// are local to each element; where the element goes is the world matrix in the first 192 bytes of the shader's first
// constant buffer, written before each draw with UpdateUniformBuffer: floats 32..34 and 36..38 its x and y axes,
// 44..45 its place, in a 1920x1080 canvas. A part is the elements whose place falls in its box: each draw is told
// apart by where the game puts it, so the layout works whatever the element is (text, icon, bar).
//
// Boxes measured from a trace in a hunt (docs/hud-probe.md), in the canvas' pixels: x0, y0, x1, y1, then the point the
// part is sized about (its corner of the screen, so a smaller part stays in its corner).

#include <cstdint>
#include <initializer_list>

namespace nvn::hud {

constexpr uint64_t kHudVertexPrint = 0xd64b6df7a07194d4ull;
constexpr int kMatrixFloat = 32;  // the world matrix's first float in the buffer
constexpr int kMatrixFloats = 16;

struct Part {
    const char* key;  // mhr.ini hud_move.<key>
    float x0, y0, x1, y1;
    float anchor_x, anchor_y;
};

// Checked in order: the first box that holds the element's place wins
constexpr Part kParts[] = {
    {"quest", -20, 390, 520, 450, 0, 390},      // the target and its count
    {"map", -120, 450, 360, 1080, 0, 1080},     // the minimap and its icons
    {"party", 0, 190, 360, 310, 0, 190},        // the Palico's and Palamute's plates
    {"health", 0, 0, 300, 185, 0, 0},           // name, health, stamina, sharpness, weapon icon
    {"gauges", 300, 95, 820, 185, 300, 95},     // the Wirebug gauge, ammo or coatings
    {"monsters", 1560, 0, 1920, 170, 1920, 0},  // the monster icons, top right
    {"items", 1380, 850, 1920, 1080, 1920, 1080},  // the item bar
};
constexpr int kPartCount = sizeof kParts / sizeof kParts[0];

struct Placement {
    float dx = 0, dy = 0, scale = 1;
    bool moved() const { return dx != 0 || dy != 0 || scale != 1; }
};

// The part an element at (x, y) belongs to, or -1
inline int part_at(float x, float y) {
    for (int i = 0; i < kPartCount; i++) {
        const Part& p = kParts[i];
        if (x >= p.x0 && x < p.x1 && y >= p.y0 && y < p.y1) return i;
    }
    return -1;
}

// Moves one element's world matrix (16 floats) by the part's placement: sized about the part's anchor, then offset
inline void place(float* m, const Part& part, const Placement& p) {
    for (int k : {0, 1, 2, 4, 5, 6}) m[k] *= p.scale;
    m[12] = part.anchor_x + (m[12] - part.anchor_x) * p.scale + p.dx;
    m[13] = part.anchor_y + (m[13] - part.anchor_y) * p.scale + p.dy;
}

}  // namespace nvn::hud
