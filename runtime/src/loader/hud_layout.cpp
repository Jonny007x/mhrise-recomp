// See hud_layout.h.
//
// The game keeps every on-screen GUI behaviour in GuiManager._guiSystemBehaviorTbl, a dictionary from a behaviour's type
// to the list of behaviours of that type. The first of each list is the element itself, and its view_root (a
// via.gui.View) is what the game positions and scales; set_Position / set_Scale on it are what move the element. The
// game re-lays a view out now and then, so an element that has an offset is written again on every tick.
//
// Settings (mhr.ini): hud_layout = 1 turns it on; hud_part.<Element> = "x,y,size" is an element's offset in pixels of
// the 1920x1080 layout and its size in percent. The elements found so far are listed in hud_elements.txt next to
// mhr.ini, which is what the settings screen offers.

#include "loader/hud_layout.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <set>
#include <string>
#include <unordered_map>

#include "nnsdk/ini.h"

namespace rise {
namespace {

constexpr uintptr_t kArrayLength = 0x1c;  // a managed array: its length, then its elements
constexpr uintptr_t kArrayData = 0x20;
constexpr int kMaxEntries = 512;
constexpr int kIdleScanEvery = 120;       // ticks between read-only scans while the layout is off
constexpr int kGiveUpAfterErrors = 30;
constexpr long long kSettingsCheckNs = 1'000'000'000;

struct Placement {
  int x = 0, y = 0, size_percent = 100;
  bool is_default() const { return x == 0 && y == 0 && size_percent == 100; }
};

struct Layout {
  bool enabled = false;
  std::unordered_map<std::string, Placement> parts;  // by the element's short name
};

// What the type database says about the objects walked, found once
struct Resolved {
  bool tried = false, ok = false;
  uint32_t manager = 0, dictionary = 0, list = 0, behaviour = 0, vec4 = 0;
  uint32_t get_instance = 0, set_position = 0, set_scale = 0;
  int64_t table_at = 0, count_at = 0, entries_at = 0, items_at = 0, view_at = 0;
  int64_t entry_value_at = 0;
  uint32_t entry_size = 0;
};

Resolved g;
Layout layout;
long long settings_stamp = -1, last_settings_check_ns = 0;
unsigned tick_count = 0;
int consecutive_errors = 0;
bool gave_up = false;
std::set<std::string> seen;
bool seen_changed = false;
std::set<std::string> moved;  // the elements written with an offset, to be put back when it is cleared
std::unordered_map<std::string, long long> logged_at;

long long now_ns() {
  timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<long long>(ts.tv_sec) * 1'000'000'000 + ts.tv_nsec;
}

// At most one line per message a minute, so a persistent problem doesn't flood the log
void note(const std::string &message) {
  long long &last = logged_at[message];
  const long long now = now_ns();
  if (last && now - last < 60'000'000'000) return;
  last = now;
  printf("[hud] %s\n", message.c_str());
}

std::string short_name(const std::string &type) {
  const size_t dot = type.rfind('.');
  return dot == std::string::npos ? type : type.substr(dot + 1);
}

Placement parse_placement(const std::string &text) {
  Placement p;
  int x = 0, y = 0, size = 100;
  if (sscanf(text.c_str(), "%d,%d,%d", &x, &y, &size) == 3) {
    p.x = std::max(-960, std::min(960, x));
    p.y = std::max(-960, std::min(960, y));
    p.size_percent = std::max(50, std::min(150, size));
  }
  return p;
}

void refresh_layout() {
  const long long now = now_ns();
  if (now - last_settings_check_ns < kSettingsCheckNs) return;
  last_settings_check_ns = now;
  const long long stamp = nnsdk::ini::stamp();
  if (stamp == settings_stamp) return;
  settings_stamp = stamp;
  const nnsdk::ini::Values values = nnsdk::ini::read();
  layout.enabled = nnsdk::ini::on(values, "hud_layout", false);
  layout.parts.clear();
  static const std::string prefix = "hud_part.";
  for (const auto &[key, value] : values)
    if (key.compare(0, prefix.size(), prefix) == 0) layout.parts[key.substr(prefix.size())] = parse_placement(value);
}

void save_seen() {
  const std::string path = nnsdk::ini::data_dir() + "/hud_elements.txt";
  const std::string temp = path + ".tmp";
  FILE *file = fopen(temp.c_str(), "w");
  if (!file) return;
  for (const std::string &name : seen) fprintf(file, "%s\n", name.c_str());
  fclose(file);
  rename(temp.c_str(), path.c_str());
  seen_changed = false;
}

bool resolve(ReadFrame &f) {
  g.tried = true;
  Tdb &db = f.db;
  const auto field_in = [&](uint32_t type, const char *name, int64_t *at) {
    if (!type) return false;
    const int64_t index = db.lookup_field(type, name);
    if (index < 0) return false;
    const uint32_t owner = read<uint32_t>(db.fields, 8ull * index) & id_mask;
    *at = db.field_offset_from_base(db.field(index, owner));
    return true;
  };
  g.manager = db.find("snow.gui.GuiManager");
  g.behaviour = db.find("snow.gui.GuiRootBaseBehavior");
  g.dictionary = db.find(
      "System.Collections.Generic.Dictionary`2<System.Type,System.Collections.Generic.List`1<snow.gui.GuiRootBaseBehavior>>");
  g.list = db.find("System.Collections.Generic.List`1<snow.gui.GuiRootBaseBehavior>");
  const uint32_t entry = db.find(
      "System.Collections.Generic.Dictionary`2.Entry<System.Type,System.Collections.Generic.List`1<snow.gui.GuiRootBaseBehavior>>");
  const uint32_t transform = db.find("via.gui.TransformObject");
  g.vec4 = db.find("via.vec4");
  if (!g.manager || !g.behaviour || !g.dictionary || !g.list || !entry || !transform || !g.vec4) return false;
  g.get_instance = db.lookup_method(g.manager, "get_Instance", 0);
  g.set_position = db.lookup_method(transform, "set_Position", 1);
  g.set_scale = db.lookup_method(transform, "set_Scale", 1);
  if (!g.get_instance || !g.set_position || !g.set_scale) return false;
  if (!field_in(g.manager, "_guiSystemBehaviorTbl", &g.table_at) || !field_in(g.dictionary, "_count", &g.count_at) ||
      !field_in(g.dictionary, "_entries", &g.entries_at) || !field_in(g.list, "mItems", &g.items_at) ||
      !field_in(g.behaviour, "view_root", &g.view_at))
    return false;
  // The dictionary's entries are values stored one after another in the array: the field's offset is from the start
  // of the value, and its size is the step between two
  const int64_t value_index = db.lookup_field(entry, "value");
  if (value_index < 0) return false;
  g.entry_value_at = db.field(value_index, read<uint32_t>(db.fields, 8ull * value_index) & id_mask).offset;
  g.entry_size = read<uint32_t>(db.impl(72ull * entry), 8);
  if (g.entry_size < g.entry_value_at + 8 || g.entry_size > 64 || g.entry_size % 4) return false;
  return true;
}

uintptr_t pointer_at(uintptr_t base, int64_t offset) { return *reinterpret_cast<const uintptr_t *>(base + offset); }

// Moves one element: its offset and size, or back to the game's own when there is none
void place(ReadFrame &f, const std::string &name, uintptr_t view, const Placement *placement) {
  const bool wanted = layout.enabled && placement && !placement->is_default();
  if (!wanted && !moved.count(name)) return;
  float position[4] = {0.0f, 0.0f, 0.0f, 1.0f};
  float scale[4] = {1.0f, 1.0f, 1.0f, 1.0f};
  if (wanted) {
    position[0] = static_cast<float>(placement->x);
    position[1] = static_cast<float>(placement->y);
    scale[0] = scale[1] = placement->size_percent / 100.0f;
  }
  const uintptr_t position_box = vm_box(f, g.vec4, position, sizeof position);
  const uintptr_t scale_box = vm_box(f, g.vec4, scale, sizeof scale);
  vm_invoke(f, g.set_position, view, std::span<const uintptr_t>(&position_box, 1));
  vm_invoke(f, g.set_scale, view, std::span<const uintptr_t>(&scale_box, 1));
  if (wanted) moved.insert(name);
  else moved.erase(name);
}

// Walks the behaviour table; writes only when `write`
void walk(ReadFrame &f, bool write) {
  const uintptr_t manager = vm_invoke(f, g.get_instance, 0, {});
  if (!manager) return;  // (not in the game's GUI yet)
  if (!vm_is_a(f, manager, g.manager)) throw std::runtime_error("GuiManager singleton has an unexpected type");
  const uintptr_t table = pointer_at(manager, g.table_at);
  if (!table) return;
  if (!vm_is_a(f, table, g.dictionary)) throw std::runtime_error("behaviour table has an unexpected type");
  const int32_t count = *reinterpret_cast<const int32_t *>(table + g.count_at);
  const uintptr_t entries = pointer_at(table, g.entries_at);
  if (!entries || count < 0 || count > kMaxEntries) throw std::runtime_error("behaviour table is not readable");
  if (*reinterpret_cast<const int32_t *>(entries + kArrayLength) < count)
    throw std::runtime_error("behaviour table's entries are shorter than its count");
  for (int i = 0; i < count; ++i) {
    const uintptr_t entry = entries + kArrayData + static_cast<uintptr_t>(i) * g.entry_size;
    const uintptr_t list = pointer_at(entry, g.entry_value_at);
    if (!list) continue;
    if (!vm_is_a(f, list, g.list)) throw std::runtime_error("behaviour list has an unexpected type");
    const uintptr_t items = pointer_at(list, g.items_at);
    if (!items || *reinterpret_cast<const int32_t *>(items + kArrayLength) < 1) continue;
    const uintptr_t behaviour = pointer_at(items, kArrayData);  // one behaviour per type is the element itself
    if (!behaviour) continue;
    if (!vm_is_a(f, behaviour, g.behaviour)) throw std::runtime_error("behaviour has an unexpected type");
    const std::string name = short_name(f.db.full_name(vm_object_type(f, behaviour)));
    if (seen.insert(name).second) seen_changed = true;
    const uintptr_t view = pointer_at(behaviour, g.view_at);
    if (!view || !write) continue;
    try {
      const auto found = layout.parts.find(name);
      place(f, name, view, found == layout.parts.end() ? nullptr : &found->second);
    } catch (const std::exception &e) {
      note("couldn't place " + name + ": " + e.what());
    }
  }
}

}  // namespace

void hud_layout_tick(ReadFrame &f) {
  if (gave_up) return;
  refresh_layout();
  ++tick_count;
  const bool active = layout.enabled || !moved.empty();
  if (!active && tick_count % kIdleScanEvery != 0) return;
  try {
    if (!g.tried) {
      if (!resolve(f)) note("this build doesn't have the GUI types the layout needs; the HUD layout is off");
      g.ok = g.tried && g.get_instance != 0 && g.entry_size != 0;
      if (!g.ok) gave_up = true;
    }
    if (!g.ok) return;
    walk(f, active);
    if (seen_changed) save_seen();
    consecutive_errors = 0;
  } catch (const std::exception &e) {
    note(std::string("stopped a pass: ") + e.what());
    if (++consecutive_errors >= kGiveUpAfterErrors) {
      printf("[hud] too many errors in a row, the HUD layout is off until the next start\n");
      gave_up = true;
    }
  }
}

}  // namespace rise
