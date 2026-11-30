#pragma once
// The player's HUD layout (Settings -> Display -> HUD layout): moves and resizes the game's HUD elements by calling
// the game's own GUI setters from the engine thread, once per frame. No script is involved.

#include "loader/live_read.h"

namespace rise {
// On the engine thread, once per frame (the live runtime calls it from its per-frame hook)
void hud_layout_tick(ReadFrame &frame);
}  // namespace rise
