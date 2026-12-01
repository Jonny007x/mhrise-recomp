// The detailed map with the game's window at another shape (game_window.cpp, Display → Wide picture → Wider view).
// snow.gui.GuiQuestMapDetailWindow places every icon from MapLeftTopPos (convertToDetailMapPos: the map's corner plus
// the icon's place on it), and updateMapPos works that corner out from the map picture's place, baseMapPos, through
// the screen: at a window wider than 16:9 it comes out as if the 1920 wide canvas were spread over the whole window.
// Two dumps of the window (2026-12-01, a 20:9 phone, the same map in both): baseMapPos 378 in both, MapLeftTopPos 378
// with the game's own window and 494.4 with the wide one; on another map 449 and 551.2. Both are
// (x + 240) * 1920 / 2400: the canvas's margin at that shape, then its width over the window's. The minimap and the
// start menu's map have no such corner and are right.
//
// So the corner is put back after each updateMapPos, the inverse of that: the icons, the cursor and the fast travel
// points all read it from there. Nothing runs per frame; with the game's own 16:9 window none of this is loaded.

#include "loader/map_fix.h"

#include <cstdio>
#include <lua.hpp>

#include "loader/game_window.h"

namespace mod_lua {
namespace {

constexpr char kScript[] = R"lua(
local canvas_w, canvas_h = ...
local scale_x, scale_y = canvas_w / 1920, canvas_h / 1080
local margin_x, margin_y = (canvas_w - 1920) / 2, (canvas_h - 1080) / 2

local window, before = nil, {}

local function read(this, field)
    local ok, p = pcall(function() return this:get_field(field) end)
    if ok and p then return {x = p.x, y = p.y, z = p.z} end
    return nil
end

-- Only a corner the call just wrote: one it left alone was put right already
local function fix(this, field)
    local p, old = read(this, field), before[field]
    if not p or (old and math.abs(p.x - old.x) < 0.001 and math.abs(p.y - old.y) < 0.001) then return end
    local x, y = p.x * scale_x - margin_x, p.y * scale_y - margin_y
    pcall(function() this:set_field(field, Vector3f.new(x, y, p.z)) end)
end

local function hook(method, fields)
    local t = sdk.find_type_definition("snow.gui.GuiQuestMapDetailWindow")
    local m = t and t:get_method(method)
    if not m then
        log.info("[map] no " .. method .. " in this game: the detailed map's icons stay as they are")
        return
    end
    sdk.hook(m, function(args)
        window = sdk.to_managed_object(args[2]) or window
        for _, f in ipairs(fields) do before[f] = window and read(window, f) end
    end, function(r)
        if window then for _, f in ipairs(fields) do fix(window, f) end end
        return r
    end)
end

hook("updateMapPos", {"MapLeftTopPos"})
hook("updateMapPosForHyakuryu", {"MapLeftTopPos", "MapHyakuryuCampLeftTopPos"})

log.info(string.format("[map] detailed map corner corrected for a %.0fx%.0f canvas", canvas_w, canvas_h))
)lua";

}  // namespace

void fix_wide_map(lua_State *L) {
    const double shape = game_window::shape();
    if (shape <= 0) return;
    // The game's canvas at that shape: 1080 high and wider, or 1920 wide and taller
    const double width = shape > 16.0 / 9.0 ? 1080.0 * shape : 1920.0;
    const double height = shape > 16.0 / 9.0 ? 1080.0 : 1920.0 / shape;
    const int top = lua_gettop(L);
    if (luaL_loadbufferx(L, kScript, sizeof kScript - 1, "=map_fix", "t") != LUA_OK) {
        fprintf(stderr, "[map] %s\n", lua_tostring(L, -1));
    } else {
        lua_pushnumber(L, width);
        lua_pushnumber(L, height);
        if (lua_pcall(L, 2, 0, 0) != LUA_OK) fprintf(stderr, "[map] %s\n", lua_tostring(L, -1));
    }
    lua_settop(L, top);
}

}  // namespace mod_lua
