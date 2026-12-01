#pragma once
// The detailed map's icons with the game's window at another shape than 16:9 (map_fix.cpp)

struct lua_State;

namespace mod_lua {
// Puts the script that moves them back into the Lua state, when the window was built at another shape
void fix_wide_map(lua_State *L);
}  // namespace mod_lua
