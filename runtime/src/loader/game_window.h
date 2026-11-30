#pragma once
// The aspect ratio (Settings → Display → Aspect ratio) at the source: the size Rise builds its RE Engine window with,
// so the game renders its scene and lays out its interface at that shape itself, as the PC version does at 21:9.

#include "loader/nso.h"

namespace game_window {

// Before the game starts (main's code is still writable): width x height is the Android window as the game starts,
// for Stretch
void configure(Module& main, int width, int height);

}  // namespace game_window
