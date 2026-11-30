// Quest Loader for the port. The PC plugin (RiseQuestLoader, github.com/Fexty12573/RiseQuestLoader) is a Windows DLL;
// this reads the same quest files and does the same job through the REFramework API the Lua mods use: each quest
// becomes a QuestData in QuestManager's dictionary, and hooks put it on the counter's lists and give it its text. Its
// custom spawns (quests/spawn/stage) answer EnemyManager when the game has no spawn of that name.
//
// The files: reframework/quests/*.json, as Quest Loader reads them, and reframework/data/quests/*.json, where newer
// monster mods ship theirs. A mod folder's reframework counts like the app's own.

#include "loader/quest_loader.h"

#include <algorithm>
#include <cstring>
#include <strings.h>
#include <fstream>
#include <iterator>
#include <lua.hpp>
#include <string_view>
#include <utility>
#include <vector>

#include "loader/imports.h"
#include "loader/lua_data.h"

namespace fs = std::filesystem;

namespace mod_lua {
namespace {

constexpr char kScript[] = R"lua(
local quest_files, spawn_files, language = ...

-- QuestText values getQuestTextCore is asked for, and the quest file's names for them
local TEXT_FIELDS = {[0] = "Name", [1] = "Client", [2] = "Description", [3] = "Target", [4] = "Fail"}
-- QuestType bits
local NORMAL, TOUR, ARENA, RAMPAGE, TRAINING, KYOUSEI = 1 | 2 | 4 | 8 | 16 | 128, 32, 64, 256, 512, 1024

local quests, ids, spawns = {}, {}, {}
local failed = {}

local function warn(what, err)
    failed[#failed + 1] = what
    log.error("[quests] " .. what .. ": " .. tostring(err))
end

local function list_of(values, count, default)
    local out = {}
    for i = 1, count or #(values or {}) do
        local v = values and values[i]
        if v == nil then v = default end
        out[i] = v
    end
    return out
end

local function array(type_name, values)
    local a = sdk.create_managed_array(type_name, #values)
    for i, v in ipairs(values) do a[i - 1] = v end
    return a
end

local function set(object, field, value)
    if value ~= nil then object:set_field(field, value) end
end

local function column(rows, key, count, default)
    local out = {}
    for i = 1, count do
        local row = rows and rows[i]
        local v = row and row[key]
        if v == nil then v = default end
        out[i] = v
    end
    return out
end

-- The game's text language (OptionManager has it once a hunter is in), as quest files name languages
local LANGUAGES = {[0] = "JPN", [1] = "ENG", [2] = "FRE", [3] = "ITA", [4] = "GER", [5] = "SPA", [6] = "RUS",
                   [7] = "POL", [10] = "POR", [11] = "KOR", [12] = "ZHT", [13] = "ZHS", [21] = "ARA"}
local game_language
local function current_language()
    if game_language then return game_language end
    local ok, value = pcall(function()
        return sdk.get_managed_singleton("snow.gui.OptionManager"):call("getDisplayLanguage")
    end)
    local n = ok and (math.tointeger(value) or tonumber(tostring(value)))
    -- (0 is also what it answers before the options are read: it's trusted only with a hunter in the game)
    local pm = sdk.get_managed_singleton("snow.player.PlayerManager")
    local ready = pm and pcall(function() return pm:call("findMasterPlayer") end)
    if n and LANGUAGES[n] and ready then game_language = LANGUAGES[n] end
    return LANGUAGES[n] or language
end

-- The text for the game's language, else the file's fallback, else the first there is
local function pick_text(text, id, language)
    if not text or not text.QuestInfo then return nil end
    local chosen, fallback, first
    for _, info in ipairs(text.QuestInfo) do
        local filled = (info.Name or "") ~= "" or (info.Description or "") ~= "" or (info.Target or "") ~= ""
        first = first or info
        if info.Language == language and filled then chosen = info end
        if info.Language == text.FallbackLanguage then fallback = info end
    end
    local info = chosen or fallback or first
    if not info then return nil end
    return {Name = info.Name or ("Quest " .. id), Client = info.Client or "", Description = info.Description or "",
            Target = info.Target or "", Fail = info.Fail or ""}
end

local function build_normal(normal, data, id)
    set(normal, "_QuestType", data.QuestType)
    set(normal, "_QuestLv", data.QuestLevel)
    set(normal, "_EnemyLv", data.EnemyLevel)
    set(normal, "_MapNo", data.Map)
    set(normal, "_BaseTime", data.BaseTime)
    set(normal, "_TimeVariation", data.TimeVariation)
    set(normal, "_TimeLimit", data.TimeLimit)
    set(normal, "_QuestLife", data.Carts)
    normal:set_field("_OrderType", array("snow.quest.QuestOrderType", list_of(data.QuestConditions, nil, 0)))
    normal:set_field("_TargetType", array("snow.quest.QuestTargetType", list_of(data.TargetTypes, nil, 0)))
    normal:set_field("_TgtEmType", array("snow.enemy.EnemyDef.EmTypes", list_of(data.TargetMonsters, nil, 0)))
    normal:set_field("_TgtItemId", array("snow.data.ContentsIdSystem.ItemId", list_of(data.TargetItemIds, nil, 0)))
    normal:set_field("_TgtNum", array("System.UInt32", list_of(data.TargetAmounts, nil, 0)))
    normal:set_field("_BossEmType", array("snow.enemy.EnemyDef.EmTypes", column(data.Monsters, "Id", 7, 0)))
    normal:set_field("_BossSetCondition",
                     array("snow.QuestManager.BossSetCondition", column(data.Monsters, "SpawnCondition", 7, 0)))
    normal:set_field("_BossSetParam", array("System.UInt32", column(data.Monsters, "SpawnParam", 7, 0)))
    set(normal, "_InitExtraEmNum", data.ExtraMonsterCount)
    set(normal, "_IsSwapExitMarionette", data.SwapExitRide)
    normal:set_field("_SwapEmRate", array("System.Byte", list_of(data.SwapFrequencies, nil, 0)))
    normal:set_field("_SwapSetCondition",
                     array("snow.QuestManager.SwapSetCondition", list_of(data.SwapConditions, nil, 0)))
    normal:set_field("_SwapSetParam", array("System.Byte", list_of(data.SwapParams, nil, 0)))
    normal:set_field("_SwapExitTime", array("System.Byte", list_of(data.SwapExitTimes, nil, 0)))
    set(normal, "_SwapStopType", data.SwapStopType)
    set(normal, "_SwapStopParam", data.SwapStopParam)
    set(normal, "_SwapExecType", data.SwapExecType)
    local reward = data.Reward or {}
    set(normal, "_RemMoney", reward.Zenny)
    set(normal, "_RemVillagePoint", reward.Points)
    set(normal, "_RemRankPoint", reward.HRP)
    set(normal, "_SupplyTbl", data.SupplyTable)
    normal:set_field("_Icon", array("snow.gui.SnowGuiCommonUtility.Icon.EnemyIconFrameForQuestOrder",
                                    list_of(data.Icons, 5, 999)))
    set(normal, "_IsTutorial", data.Tutorial)
    set(normal, "_IsFromNpc", data.FromNpc)
    local arena = data.ArenaParam or {}
    set(normal, "_FenceDefaultActive", arena.FenceDefaultActive)
    set(normal, "_FenceActiveSec", arena.FenceUptime)
    set(normal, "_FenceDefaultWaitSec", arena.FenceInitialDelay)
    set(normal, "_FenceReloadSec", arena.FenceCooldown)
    normal:set_field("_IsUsePillar", array("System.Boolean", list_of(arena.Pillars, 3, false)))
    set(normal, "_AutoMatchHR", data.AutoMatchHR)
    set(normal, "_BattleBGMType", data.BattleBGMType)
    set(normal, "_ClearBGMType", data.ClearBGMType)
end

local function build_enemy(enemy, data)
    local small = data.SmallMonsters or {}
    set(enemy, "_EmsSetNo", small.SpawnType)
    set(enemy, "_ZakoVital", small.HealthTable)
    set(enemy, "_ZakoAttack", small.AttackTable)
    set(enemy, "_ZakoParts", small.PartTable)
    set(enemy, "_ZakoOther", small.OtherTable)
    set(enemy, "_ZakoMulti", small.MultiTable)
    local m = data.Monsters
    enemy:set_field("_RouteNo", array("System.Byte", column(m, "PathId", 7, 0)))
    enemy:set_field("_PartsTbl", array("System.UInt16", column(m, "PartTable", 7, 0)))
    enemy:set_field("_InitSetName", array("System.String", column(m, "SetName", 7, "")))
    enemy:set_field("_SubType", array("System.Byte", column(m, "SubType", 7, 0)))
    enemy:set_field("_VitalTbl", array("System.UInt16", column(m, "HealthTable", 7, 0)))
    enemy:set_field("_AttackTbl", array("System.UInt16", column(m, "AttackTable", 7, 0)))
    enemy:set_field("_OtherTbl", array("System.UInt16", column(m, "OtherTable", 7, 0)))
    enemy:set_field("_StaminaTbl", array("System.Byte", column(m, "StaminaTable", 7, 0)))
    enemy:set_field("_Scale", array("System.Byte", column(m, "Size", 7, 100)))
    enemy:set_field("_ScaleTbl", array("snow.enemy.EnemyDef.BossScaleTblType", column(m, "SizeTable", 7, 0)))
    enemy:set_field("_Difficulty", array("snow.enemy.EnemyDef.NandoYuragi", column(m, "Difficulty", 7, 0)))
    enemy:set_field("_BossMulti", array("System.Byte", column(m, "MultiTable", 7, 0)))
    enemy:set_field("_IndividualType",
                    array("snow.enemy.EnemyDef.EnemyIndividualType", column(m, "IndividualType", 7, 0)))
end

local function build_rampage(rampage, data)
    set(rampage, "_RandomSeed", data.Seed)
    set(rampage, "_Attr", data.QuestAttr)
    local waves = {}
    for i, wave in ipairs(data.Waves or {}) do
        local w = sdk.create_instance("snow.quest.HyakuryuQuestData.WaveData")
        set(w, "_BossEm", wave.BossMonster)
        set(w, "_BossSubType", wave.BossSubType)
        set(w, "_OrderTblNo", wave.OrderTable)
        set(w, "_BossEmNandoTblNo", wave.BossMonsterNandoTable)
        set(w, "_WaveEmNandoTblNo", wave.WaveMonsterNandoTable)
        w:set_field("_EmTable", array("snow.enemy.EnemyDef.EmTypes", list_of(wave.Monsters, nil, 0)))
        waves[i] = w
    end
    rampage:set_field("_WaveData", array("snow.quest.HyakuryuQuestData.WaveData", waves))
    set(rampage, "_QuestLv", data.QuestLevel)
    set(rampage, "_MapNo", data.Map)
    set(rampage, "_Category", data.Category)
    set(rampage, "_IsVillage", data.IsVillage)
    set(rampage, "_BaseTime", data.BaseTime)
    set(rampage, "_StartBlockNo", data.StartBlock)
    set(rampage, "_EndBlockNo", data.EndBlock)
    set(rampage, "_ExtraEmWaveNo", data.ExtraWaveCount)
    set(rampage, "_ExtraEmNandoTblNo", data.ExtraMonsterNandoTable)
    set(rampage, "_NushiOrderTblNo", data.ApexOrderTable)
    set(rampage, "_HmUnlockTblNo", data.WeaponUnlockTable)
    rampage:set_field("_SubTarget", array("snow.quest.QuestTargetType", list_of(data.SubTargets, nil, 0)))
    set(rampage, "_SubTarget5WaveNo", data.SubTarget5Wave)
end

local function build(file)
    local id = file.QuestID
    local text = file.QuestText
    local normal = sdk.create_instance("snow.quest.NormalQuestData.Param")
    local enemy = sdk.create_instance("snow.quest.NormalQuestDataForEnemy.Param")
    normal:set_field("_QuestNo", id)
    normal:set_field("_DbgName", text and text.DebugName or "")
    normal:set_field("_DbgClient", text and text.DebugClient or "")
    normal:set_field("_DbgContent", text and text.DebugDescription or "")
    if file.QuestData then build_normal(normal, file.QuestData, id) end
    if file.EnemyData then build_enemy(enemy, file.EnemyData) end
    local quest = sdk.create_instance("snow.quest.QuestData")
    quest:call("set_RawNormal", normal)
    quest:call("set_RawEnemy", enemy)
    local data = file.QuestData or {}
    local q = {object = quest, texts = text, text = {}, type = data.QuestType or 0,
               untitled = {Name = "Quest " .. id, Client = "", Description = "", Target = "", Fail = ""},
               level = data.QuestLevel or -1, enemy = data.EnemyLevel or -1}
    if file.RampageData and file.RampageData.Seed then
        local rampage = sdk.create_instance("snow.quest.HyakuryuQuestData")
        build_rampage(rampage, file.RampageData)
        quest:call("set_Hyakuryu", rampage)
        q.rampage = true
        q.level = file.RampageData.QuestLevel or q.level
    end
    return q
end

for _, f in ipairs(quest_files) do
    local ok, err = pcall(function()
        local file = json.load_string(f.text)
        if type(file) ~= "table" or not file.QuestID then error("no QuestID: not a quest file") end
        local id = math.tointeger(file.QuestID)
        if not quests[id] then ids[#ids + 1] = id end
        quests[id] = build(file)
    end)
    if not ok then warn(f.name, err) end
end
for _, f in ipairs(spawn_files) do
    local ok, err = pcall(function()
        local file = json.load_string(f.text)
        if type(file) ~= "table" or not file.Setters then error("no Setters: not a spawn file") end
        spawns[#spawns + 1] = file
    end)
    if not ok then warn(f.name, err) end
end
if #ids == 0 and #spawns == 0 then
    return #failed > 0 and ("Quest Loader: nothing added; failed: " .. table.concat(failed, ", ")) or nil
end

local manager = sdk.get_managed_singleton("snow.QuestManager")

-- Into the dictionary the game looks quests up in. A quest the game already has is replaced (Quest Loader's
-- replacement quests); its own text stays unless the file brings some.
local function install()
    local dict = manager and manager:get_field("_QuestDataDictionary")
    if not dict then return false end
    for _, id in ipairs(ids) do
        local q = quests[id]
        if dict:call("ContainsKey", id) then
            local current = dict:call("get_Item", id)
            if current and current:get_address() ~= q.object:get_address() then q.replaces = true end
        end
        dict:call("set_Item", id, q.object)
    end
    return true
end

local hooked, missing = 0, {}
local function hook(type_name, method_name, pre, post)
    local t = sdk.find_type_definition(type_name)
    local m = t and t:get_method(method_name)
    local ok, err = pcall(function()
        if not m then error("not in this game") end
        sdk.hook(m, pre, post)
    end)
    if ok then hooked = hooked + 1 else missing[#missing + 1] = method_name .. " (" .. tostring(err) .. ")" end
end

local function int32(arg)
    local v = sdk.to_int64(arg) & 0xffffffff
    return v >= 0x80000000 and v - 0x100000000 or v
end

local function store() return thread.get_hook_storage() end

if #ids > 0 then
    if not install() then return "Quest Loader: QuestManager isn't up yet; quests not added" end
    -- (the game builds its dictionary again when it loads a save: the quests go back in)
    hook("snow.QuestManager", "initQuestDataDictionary", function(args)
        manager = sdk.to_managed_object(args[2]) or manager
    end, function(retval)
        install()
        return retval
    end)

    hook("snow.quest.QuestData", "getQuestTextCore", function(args)
        local s = store()
        s.text = nil
        local field = TEXT_FIELDS[int32(args[3])]
        local this = field and sdk.to_managed_object(args[2])
        local id = this and this:call("getQuestNo")
        local q = id and quests[id]
        if not q then return end
        local lang = current_language()
        if q.text[lang] == nil then q.text[lang] = pick_text(q.texts, id, lang) or false end
        local text = q.text[lang] or not q.replaces and q.untitled
        if text then s.text = text[field] end
    end, function(retval)
        local text = store().text
        if text == nil then return retval end
        return sdk.create_managed_string(text)
    end)

    -- The counter's selection decides which list is being made; its manager comes and goes with the counter menu
    local counter
    hook("snow.gui.fsm.questcounter.GuiQuestCounterFsmManager", "awake", function(args)
        counter = sdk.to_managed_object(args[2])
    end, nil)

    local function belongs(q, menu, level)
        if q.replaces or q.rampage or q.level ~= level then return false end
        if menu == 0 then return q.enemy == 0 and q.type & NORMAL ~= 0 end
        if menu == 2 then return q.enemy == 1 and q.type & NORMAL ~= 0 end
        if menu == 1 then return q.enemy == 2 and q.type & NORMAL ~= 0 end
        if menu == 12 then return q.enemy == 3 and q.type & NORMAL ~= 0 end
        if menu == 20 then return (q.enemy == 1 or q.enemy == 2) and q.type & NORMAL ~= 0 end
        if menu == 4 then return q.type & TRAINING ~= 0 end
        if menu == 7 then return q.type & ARENA ~= 0 end
        if menu == 14 then return q.type & KYOUSEI ~= 0 end
        if menu == 6 then return q.type & TOUR ~= 0 end
        return false
    end

    hook("snow.QuestManager", "makeQuestNoList", nil, function(retval)
        local list = sdk.to_managed_object(retval)
        if not list or not counter then return retval end
        local ok, err = pcall(function()
            local menu = counter:call("getQuestCounterSelectedTopMenu")
            local level = counter:call("convertLeveLMenuToQuestLevel", counter:call("getQuestCounterSelectedLevelMenu"))
            for _, id in ipairs(ids) do
                if belongs(quests[id], menu, level) and not list:call("Contains", id) then list:call("Add", id) end
            end
        end)
        if not ok then log.error("[quests] quest list: " .. tostring(err)) end
        return retval
    end)

    hook("snow.QuestManager", "makeQuestList_Hyakuryu", function(args)
        local s = store()
        s.village = (sdk.to_int64(args[4]) & 1) == 1
        s.rank = int32(args[5])
    end, function(retval)
        local s = store()
        local list = sdk.to_managed_object(retval)
        if not list or s.village then return retval end
        for _, id in ipairs(ids) do
            local q = quests[id]
            if q.rampage and not q.replaces and q.type & RAMPAGE ~= 0 and
                ((s.rank == 0 and q.level >= 3) or (s.rank ~= 0 and q.level <= 2)) then
                list:call("Add", q.object)
            end
        end
        return retval
    end)

    -- Online quests are the game's own: a loaded one is offered as a single-player quest only
    hook("snow.quest.QuestUtility", "isSingleQuest", function(args)
        store().ours = quests[int32(args[2])] ~= nil
    end, function(retval)
        if store().ours then return false end
        return retval
    end)
end

if #spawns > 0 then
    local last_setter

    local function set_info(setter)
        if setter.object then return setter.object end
        local lots = {}
        for i, spawn in ipairs(setter.Spawns or {}) do
            local lot = sdk.create_instance("snow.enemy.EnemyBossInitSetData.LotInfo")
            lot:set_field("Lot", spawn.Chance or 0)
            lot:set_field("Block", spawn.Area or 0)
            lot:set_field("_ID", spawn.SubSpawn or 0)
            lots[i] = lot
        end
        local info = sdk.create_instance("snow.enemy.EnemyBossInitSetData.SetInfo")
        info:set_field("_SetName", setter.SetName or "")
        info:set_field("Info", array("snow.enemy.EnemyBossInitSetData.LotInfo", lots))
        setter.object = info
        return info
    end

    local function position(spawn)
        if spawn.object then return spawn.object end
        local c = spawn.Coordinates
        local p = sdk.create_instance("snow.EnemyBossInitSetInfo")
        p:set_field("_BlockNo", spawn.Area or 0)
        p:set_field("_UniqueID", spawn.SubSpawn or 0)
        p:set_field("_Pos", Vector3f.new(c.X or 0, c.Y or 0, c.Z or 0))
        p:set_field("_UniqueName", "CustomSpawn")
        p:set_field("_Radius", 10.0)
        p:set_field("_PosType", 0)
        p:set_field("_Angle", 10.0)
        spawn.object = p
        return p
    end

    local function text_of(arg)
        local v = sdk.to_managed_object(arg)
        if type(v) == "string" or v == nil then return v end
        return v:call("ToString")
    end

    hook("snow.enemy.EnemyManager", "findBossInitSetInfo", function(args)
        local s = store()
        s.map = int32(args[4])
        s.name = text_of(args[5])
    end, function(retval)
        last_setter = nil
        if sdk.to_int64(retval) ~= 0 then return retval end
        local s = store()
        local quest = manager and manager:call("getQuestNo")
        for _, spawn in ipairs(spawns) do
            if spawn.Map == s.map and (spawn.QuestID == nil or spawn.QuestID == quest) then
                for _, setter in ipairs(spawn.Setters) do
                    if setter.SetName == s.name then
                        last_setter = setter
                        return set_info(setter)
                    end
                end
            end
        end
        return retval
    end)

    hook("snow.enemy.EnemyManager", "findBossInitPosition", function(args)
        local s = store()
        s.block = int32(args[3])
        s.id = int32(args[4])
    end, function(retval)
        if sdk.to_int64(retval) ~= 0 or not last_setter then return retval end
        local s = store()
        for _, spawn in ipairs(last_setter.Spawns or {}) do
            if spawn.Area == s.block and spawn.SubSpawn == s.id and spawn.Coordinates then
                last_setter = nil
                return position(spawn)
            end
        end
        return retval
    end)
end

local summary = string.format("Quest Loader: %d quests, %d spawn files", #ids, #spawns)
if #failed > 0 then summary = summary .. "; failed: " .. table.concat(failed, ", ") end
if #missing > 0 then summary = summary .. "; not hooked: " .. table.concat(missing, ", ") end
return summary
)lua";

struct QuestFile {
    std::string name, text;
};

void read_folder(const fs::path &dir, std::vector<QuestFile> &out) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return;
    std::vector<fs::path> paths;
    for (const auto &entry : fs::directory_iterator(dir, ec))
        if (auto ext = entry.path().extension().string(); entry.is_regular_file(ec) && ext.size() == 5 &&
                                                            strcasecmp(ext.c_str(), ".json") == 0)
            paths.push_back(entry.path());
    std::sort(paths.begin(), paths.end());
    for (const auto &path : paths) {
        std::ifstream in(path, std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);  // (editors on Windows save quests with one)
        out.push_back({path.filename().string(), std::move(text)});
    }
}

void push_files(lua_State *L, const std::vector<QuestFile> &files) {
    lua_createtable(L, int(files.size()), 0);
    for (size_t i = 0; i < files.size(); ++i) {
        lua_createtable(L, 0, 2);
        lua_pushlstring(L, files[i].name.data(), files[i].name.size());
        lua_setfield(L, -2, "name");
        lua_pushlstring(L, files[i].text.data(), files[i].text.size());
        lua_setfield(L, -2, "text");
        lua_rawseti(L, -2, lua_Integer(i + 1));
    }
}

// The game's language, as quest files name them. The game takes its language from the one the port gives it.
const char *quest_language() {
    using Desired = uint64_t (*)();
    auto *desired = reinterpret_cast<Desired>(nnsdk_symbol("_ZN2nn2oe18GetDesiredLanguageEv"));
    char code[9] = {};
    if (desired) {
        const uint64_t raw = desired();
        memcpy(code, &raw, 8);
    }
    const std::string_view c = code;
    if (c.starts_with("zh"))
        return c.find("Hant") != std::string_view::npos || c.find("TW") != std::string_view::npos ? "ZHT" : "ZHS";
    static constexpr std::pair<std::string_view, const char *> kCodes[] = {
        {"ja", "JPN"}, {"fr", "FRE"}, {"de", "GER"}, {"it", "ITA"},
        {"es", "SPA"}, {"ru", "RUS"}, {"ko", "KOR"}, {"pt", "POR"},
    };
    const auto language = c.substr(0, c.find('-'));
    for (auto [nintendo, quest] : kCodes)
        if (language == nintendo) return quest;
    return "ENG";
}

}  // namespace

bool load_quests(lua_State *L, const fs::path &framework, std::string &message) {
    std::vector<QuestFile> quests, spawns;
    for (const auto &root : framework_roots(framework))
        for (const char *dir : {"quests", "data/quests"}) {
            read_folder(root / dir, quests);
            read_folder(root / dir / "spawn" / "stage", spawns);
        }
    message.clear();
    if (quests.empty() && spawns.empty()) return true;
    const int top = lua_gettop(L);
    if (luaL_loadbufferx(L, kScript, sizeof kScript - 1, "=quest_loader", "t") != LUA_OK) {
        message = lua_tostring(L, -1);
        lua_settop(L, top);
        return false;
    }
    push_files(L, quests);
    push_files(L, spawns);
    lua_pushstring(L, quest_language());
    const bool ok = lua_pcall(L, 3, 1, 0) == LUA_OK;
    if (const char *text = lua_tostring(L, -1)) message = text;
    lua_settop(L, top);
    return ok;
}

}  // namespace mod_lua
