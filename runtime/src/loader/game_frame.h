#pragma once
// Native features that need the game's own objects, without the Lua runtime. A hook on PlayerManager.update (probe.cpp)
// finds the game's frame once it runs; from then on they run after its BeginRendering entry, once a frame on the engine
// thread, with the TDB (tdb71.h) to find the game's methods and the VM's own call to run them.
//
// For now: the camera at the picture's shape (Settings → Display → Aspect ratio), so 21:9 or Stretch on a long phone
// sees more to the sides instead of a stretched 16:9. The renderer fits the picture to that shape and keeps the
// interface at its own (nnsdk/nvn/hud_parts.h).

#include <cstddef>
#include <cstdint>

#include "loader/nso.h"

namespace game_frame {

// Before the game starts (the TDB is read before the game initialises it): the offset to hook in main, 0 if this
// isn't the known build
size_t prepare(const Module& main);

// From the hook: x0 and x1 of PlayerManager.update
void on_update(uint64_t vm_context, uint64_t manager);

}  // namespace game_frame
