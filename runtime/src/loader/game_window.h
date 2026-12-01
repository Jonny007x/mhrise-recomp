#pragma once
// The game's window at the aspect ratio chosen in the settings (Display → Aspect ratio), so the game renders the
// wider picture itself, with more of the world to the sides, instead of a 16:9 one widened (game_window.cpp).

struct Module;

namespace game_window {

// Before the game starts: width and height are the phone's window (for Stretch). The patch takes effect from the
// game's start; changed while it runs, the next start.
void configure(Module& main, int width, int height);

// The shape configure built the game's window at, 0 if it stayed 16:9 (its detailed map then needs map_fix.cpp)
double shape();

}  // namespace game_window
