#pragma once
// Quest Loader's quests (RiseQuestLoader, by Fexty): reframework/quests/*.json and their custom spawns, read by the port
// itself since the plugin is Windows code.

#include <filesystem>
#include <string>

struct lua_State;

namespace mod_lua {
// Adds the quests to the game and hooks what shows them. Nothing happens without quest files. false and why if the
// quests couldn't be set up.
bool load_quests(lua_State *L, const std::filesystem::path &framework, std::string &error);
}  // namespace mod_lua
