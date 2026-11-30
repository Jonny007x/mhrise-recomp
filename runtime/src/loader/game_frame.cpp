// See game_frame.h.
//
// The camera: via.Camera.set_AspectRatio on the main view's camera, through the VM's Invoke with the shape boxed as a
// System.Single, the same way a script's call goes. The game puts its 16:9 back as it updates the camera, so it is set
// after that, in BeginRendering, every frame; and back to 16:9 once when the aspect ratio returns to it.
//
// Rise's field of view is across the width: a wider shape alone keeps the width and cuts the height. So the field of
// view is widened as much as the shape (tan of its half angle times the shape over 16:9), and the picture keeps the
// game's height with more at the sides. The game's own value is the base each frame; when it didn't set one since
// ours, the base stays the one before.

#include "loader/game_frame.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>

#include "loader/imports.h"
#include "loader/rise_build.h"
#include "loader/tdb71.h"
#include "loader/tls.h"

namespace game_frame {
namespace {

constexpr float kGameAspect = 16.0f / 9.0f;

const Module* g_main = nullptr;
std::unique_ptr<rise::Tdb> g_tdb;
bool g_hooked = false;                 // (BeginRendering's entry is ours)
void (*g_begin_rendering)(void*) = nullptr;

struct Camera {
    bool tried = false, ok = false, applied = false;
    uintptr_t main_view = 0, view_camera = 0;  // native getters
    uint32_t set_aspect = 0, single = 0;       // the setter's TDB row, System.Single's type
    uint32_t get_fov = 0, set_fov = 0;
    float base_fov = 0, our_fov = 0;           // the game's field of view, and the one we last set
    float (*picture_aspect)() = nullptr;       // libnnsdk's: the shape the picture is shown at
} g_camera;

// The interface: every GUI root view told the screen is the picture's shape, so the game docks its elements by their own
// anchors (to the edges, the middle) and draws names and bubbles over what they belong to. The renderer leaves draws laid
// out wider alone (hud_parts.h).
struct Interface {
    bool tried = false, ok = false, applied = false;
    uint32_t manager = 0, behaviour = 0, dictionary = 0, list = 0, size_type = 0;
    uint32_t get_instance = 0, set_screen_size = 0;
    int64_t table_at = 0, count_at = 0, entries_at = 0, items_at = 0, view_at = 0, entry_value_at = 0;
    uint32_t entry_size = 0, size_bytes = 0;
} g_gui;

uint32_t g_get_projection = 0;  // via.Camera.get_ProjectionMatrix, for the log
unsigned g_frames = 0;

// The native function of a TDB method, checked to be in main's code
uintptr_t native(size_t method) {
    const intptr_t base = static_cast<intptr_t>(g_main->addr(rise::build::kPlayerUpdateRva)) -
                          rise::read<int32_t>(g_tdb->methods, rise::build::kPlayerUpdateMethod * 12 + 8);
    const int32_t offset = rise::read<int32_t>(g_tdb->methods, method * 12 + 8);
    const uintptr_t address = static_cast<uintptr_t>(base + offset);
    const uintptr_t text = g_main->addr(g_main->seg_off[0]);
    if (!offset || address < text || address >= text + g_main->seg_size[0] || address % 4)
        throw std::runtime_error("a native function is not where the TDB says");
    return address;
}

// The VM context of this thread (0: not a thread of the game's VM)
uintptr_t vm_context() {
    size_t words = 0;
    const uintptr_t* layout = tls::observed_layout(words);
    if (!layout || words <= 4) return 0;
    int32_t index;
    memcpy(&index, reinterpret_cast<const char*>(layout) + 0x20, sizeof index);
    const uintptr_t vm = *reinterpret_cast<const uintptr_t*>(g_main->addr(rise::build::kVmSlot));
    if (!vm || index < 0 || static_cast<uint32_t>(index) >= *reinterpret_cast<const uint32_t*>(vm + 0x410)) return 0;
    const auto* table = *reinterpret_cast<const uintptr_t* const*>(vm + 0x408);
    return table ? table[index] : 0;
}

// Runs a method through the VM with its arguments boxed; false if the game threw (cleared, as a script's call does)
bool invoke(uintptr_t context, uint32_t method, uintptr_t receiver, const uintptr_t* arguments, uint32_t count,
            uintptr_t* result = nullptr) {
    auto* exception_frame = *reinterpret_cast<uint8_t**>(context + 0x50);
    if (!exception_frame || *reinterpret_cast<uintptr_t*>(exception_frame + 0x18)) return false;
    using Invoke = uintptr_t (*)(uintptr_t, const uint8_t*, uintptr_t, const uintptr_t*, uint32_t);
    const uintptr_t returned = reinterpret_cast<Invoke>(g_main->addr(rise::build::kInvoke))(
        context, g_tdb->methods.data() + 12ull * method, receiver, arguments, count);
    auto& exception = *reinterpret_cast<uintptr_t*>(exception_frame + 0x18);
    if (result) *result = returned;
    if (!exception) return true;
    exception = 0;
    return false;
}

// Where a boxed value's bytes start (0: not a box we can read)
uintptr_t box_payload(uintptr_t box) {
    const uintptr_t info = box ? *reinterpret_cast<const uintptr_t*>(box) : 0;
    const int32_t offset = info ? *reinterpret_cast<const int32_t*>(info - 8) : 0;
    return offset >= 16 && offset <= 64 ? box + offset : 0;
}

// A boxed System.Single
uintptr_t box_single(uintptr_t context, float value) {
    using Allocate = uintptr_t (*)(uintptr_t, const uint8_t*, int);
    const uintptr_t box = reinterpret_cast<Allocate>(g_main->addr(rise::build::kAllocate))(
        context, g_tdb->types.data() + 72ull * g_camera.single, 0);
    const uintptr_t payload = box_payload(box);
    if (!payload) return 0;
    memcpy(reinterpret_cast<void*>(payload), &value, sizeof value);
    return box;
}

void resolve_camera() {
    g_camera.tried = true;
    try {
        g_camera.picture_aspect = reinterpret_cast<float (*)()>(nnsdk_symbol("nnsdk_picture_aspect"));
        const uint32_t camera = g_tdb->find("via.Camera");
        g_camera.single = g_tdb->find("System.Single");
        g_camera.set_aspect = camera ? g_tdb->lookup_method(camera, "set_AspectRatio", 1) : 0;
        if (!g_camera.picture_aspect || !g_camera.set_aspect || !g_camera.single)
            throw std::runtime_error("no via.Camera.set_AspectRatio");
        g_get_projection = g_tdb->lookup_method(camera, "get_ProjectionMatrix", 0);
        g_camera.get_fov = g_tdb->lookup_method(camera, "get_FOV", 0);
        g_camera.set_fov = g_tdb->lookup_method(camera, "set_FOV", 1);
        if (!g_camera.get_fov || !g_camera.set_fov) printf("[wide] no via.Camera FOV: the picture keeps its width, not its height\n");
        g_camera.main_view = native(rise::build::kMainViewMethod);
        g_camera.view_camera = native(rise::build::kViewCameraMethod);
        g_camera.ok = true;
        printf("[wide] via.Camera.set_AspectRatio found\n");
    } catch (const std::exception& e) {
        printf("[wide] the camera's shape stays the game's: %s\n", e.what());
    }
}

// The TDB type of a managed object (0: not one of the TDB's)
uint32_t type_of(uintptr_t object) {
    const uintptr_t info = object ? *reinterpret_cast<const uintptr_t*>(object) : 0;
    if (!info) return 0;
    const uintptr_t type = *reinterpret_cast<const uintptr_t*>(info);
    const uintptr_t first = reinterpret_cast<uintptr_t>(g_tdb->types.data());
    if (type < first || type - first >= g_tdb->types.size() || (type - first) % 72) return 0;
    return static_cast<uint32_t>((type - first) / 72);
}

bool is_a(uintptr_t object, uint32_t expected) {
    for (uint32_t id = type_of(object); id; id = g_tdb->parent(id))
        if (id == expected) return true;
    return false;
}

bool field_offset(uint32_t type, const char* name, int64_t* at) {
    const int64_t index = type ? g_tdb->lookup_field(type, name) : -1;
    if (index < 0) return false;
    const uint32_t owner = rise::read<uint32_t>(g_tdb->fields, 8ull * index) & rise::id_mask;
    *at = g_tdb->field_offset_from_base(g_tdb->field(index, owner));
    return true;
}

uintptr_t pointer_at(uintptr_t base, int64_t offset) { return *reinterpret_cast<const uintptr_t*>(base + offset); }

// A boxed value of `type` with these bytes
uintptr_t box(uintptr_t context, uint32_t type, const void* bytes, size_t length) {
    using Allocate = uintptr_t (*)(uintptr_t, const uint8_t*, int);
    const uintptr_t object = reinterpret_cast<Allocate>(g_main->addr(rise::build::kAllocate))(
        context, g_tdb->types.data() + 72ull * type, 0);
    const uintptr_t payload = box_payload(object);
    if (!payload) return 0;
    memcpy(reinterpret_cast<void*>(payload), bytes, length);
    return object;
}

void resolve_interface() {
    g_gui.tried = true;
    rise::Tdb& db = *g_tdb;
    g_gui.manager = db.find("snow.gui.GuiManager");
    g_gui.behaviour = db.find("snow.gui.GuiRootBaseBehavior");
    g_gui.dictionary = db.find(
        "System.Collections.Generic.Dictionary`2<System.Type,System.Collections.Generic.List`1<snow.gui.GuiRootBaseBehavior>>");
    g_gui.list = db.find("System.Collections.Generic.List`1<snow.gui.GuiRootBaseBehavior>");
    const uint32_t entry = db.find(
        "System.Collections.Generic.Dictionary`2.Entry<System.Type,System.Collections.Generic.List`1<snow.gui.GuiRootBaseBehavior>>");
    const uint32_t view = db.find("via.gui.View");
    if (!g_gui.manager || !g_gui.behaviour || !g_gui.dictionary || !g_gui.list || !entry || !view) {
        printf("[wide] the interface's types aren't there: it is narrowed back instead\n");
        return;
    }
    g_gui.get_instance = db.lookup_method(g_gui.manager, "get_Instance", 0);
    g_gui.set_screen_size = db.lookup_method(view, "set_ScreenSize", 1);
    if (g_gui.set_screen_size) {
        g_gui.size_type = db.parameter_type(db.signature_offset(g_gui.set_screen_size), 1);
        g_gui.size_bytes = rise::read<uint32_t>(db.impl(72ull * g_gui.size_type), 8);
    }
    const int64_t value_index = db.lookup_field(entry, "value");
    if (value_index >= 0) {
        g_gui.entry_value_at = db.field(value_index, rise::read<uint32_t>(db.fields, 8ull * value_index) & rise::id_mask).offset;
        g_gui.entry_size = rise::read<uint32_t>(db.impl(72ull * entry), 8);
    }
    g_gui.ok = g_gui.get_instance && g_gui.set_screen_size && g_gui.size_bytes == 8 && value_index >= 0 &&
               g_gui.entry_size >= g_gui.entry_value_at + 8 && g_gui.entry_size <= 64 &&
               field_offset(g_gui.manager, "_guiSystemBehaviorTbl", &g_gui.table_at) &&
               field_offset(g_gui.dictionary, "_count", &g_gui.count_at) &&
               field_offset(g_gui.dictionary, "_entries", &g_gui.entries_at) &&
               field_offset(g_gui.list, "mItems", &g_gui.items_at) && field_offset(g_gui.behaviour, "view_root", &g_gui.view_at);
    printf(g_gui.ok ? "[wide] the interface docks to the picture's shape\n"
                    : "[wide] the interface's views can't be resized: it is narrowed back instead\n");
}

// Every GUI root view at `width` x 1080
void size_interface(uintptr_t context, float width) {
    if (!g_gui.tried) resolve_interface();
    if (!g_gui.ok) return;
    uintptr_t manager = 0;
    if (!invoke(context, g_gui.get_instance, 0, nullptr, 0, &manager) || !is_a(manager, g_gui.manager)) return;
    const uintptr_t table = pointer_at(manager, g_gui.table_at);
    if (!is_a(table, g_gui.dictionary)) return;
    const int32_t count = *reinterpret_cast<const int32_t*>(table + g_gui.count_at);
    const uintptr_t entries = pointer_at(table, g_gui.entries_at);
    if (!entries || count < 0 || count > 512 || *reinterpret_cast<const int32_t*>(entries + 0x1c) < count) return;
    const float size[2] = {width, 1080.0f};
    const uintptr_t boxed = box(context, g_gui.size_type, size, sizeof size);
    if (!boxed) return;
    for (int i = 0; i < count; i++) {
        const uintptr_t list = pointer_at(entries + 0x20 + static_cast<uintptr_t>(i) * g_gui.entry_size, g_gui.entry_value_at);
        if (!is_a(list, g_gui.list)) continue;
        const uintptr_t items = pointer_at(list, g_gui.items_at);
        const int32_t n = items ? *reinterpret_cast<const int32_t*>(items + 0x1c) : 0;
        for (int k = 0; k < n && k < 16; k++) {
            const uintptr_t behaviour = pointer_at(items, 0x20 + 8 * k);
            if (!is_a(behaviour, g_gui.behaviour)) continue;
            const uintptr_t view = pointer_at(behaviour, g_gui.view_at);
            if (view) invoke(context, g_gui.set_screen_size, view, &boxed, 1);
        }
    }
}

// Every few seconds while the shape isn't 16:9: the projection's scale across and down (16:9 and 21:9 side by side say
// which one the wider shape changed: only the first should)
void log_projection(uintptr_t context, uintptr_t camera, float shape) {
    if (++g_frames % 300 != 1 || !g_get_projection) return;
    uintptr_t boxed = 0;
    if (!invoke(context, g_get_projection, camera, nullptr, 0, &boxed)) return;
    const uintptr_t payload = box_payload(boxed);
    if (!payload) return;
    float m[16];
    memcpy(m, reinterpret_cast<const void*>(payload), sizeof m);
    printf("[wide] projection: across %.4f, down %.4f (picture %.3f)\n", m[0], m[5], shape);
}

// The field of view widened by `factor` (1: the game's own back)
void widen_fov(uintptr_t context, uintptr_t camera, float factor) {
    if (!g_camera.get_fov || !g_camera.set_fov) return;
    uintptr_t boxed = 0;
    if (!invoke(context, g_camera.get_fov, camera, nullptr, 0, &boxed)) return;
    const uintptr_t payload = box_payload(boxed);
    if (!payload) return;
    float now;
    memcpy(&now, reinterpret_cast<const void*>(payload), sizeof now);
    if (!(now > 0.0f && now < 179.0f)) return;
    if (g_camera.our_fov == 0 || std::fabs(now - g_camera.our_fov) > 1e-4f) g_camera.base_fov = now;  // (the game's)
    const bool degrees = g_camera.base_fov > 3.2f;
    const float half = (degrees ? g_camera.base_fov * 3.14159265f / 180.0f : g_camera.base_fov) / 2;
    float wanted = 2 * std::atan(std::tan(half) * factor);
    if (degrees) wanted = wanted * 180.0f / 3.14159265f;
    wanted = std::min(wanted, degrees ? 170.0f : 2.96f);
    const uintptr_t value = box_single(context, wanted);
    if (value && invoke(context, g_camera.set_fov, camera, &value, 1)) g_camera.our_fov = factor == 1.0f ? 0 : wanted;
}

// The picture's shape for the camera when it isn't the game's 16:9, put back to 16:9 once when it returns
void update_camera(uintptr_t context) {
    if (!g_camera.tried) resolve_camera();
    if (!g_camera.ok) return;
    const float shape = g_camera.picture_aspect();
    const bool wide = shape > 0.5f && shape < 6.0f && std::fabs(shape / kGameAspect - 1.0f) > 0.01f;
    if (!wide && !g_camera.applied) {
        if (g_frames++ % 300 == 0 && g_get_projection) {  // (the 16:9 reference for the log)
            using Get = uintptr_t (*)(uintptr_t, uintptr_t);
            const uintptr_t slot = *reinterpret_cast<const uintptr_t*>(g_main->addr(rise::build::kSceneSlot));
            const uintptr_t scene = slot ? *reinterpret_cast<const uintptr_t*>(slot) : 0;
            const uintptr_t view = scene ? reinterpret_cast<Get>(g_camera.main_view)(context, scene) : 0;
            const uintptr_t camera = view ? reinterpret_cast<Get>(g_camera.view_camera)(context, view) : 0;
            if (camera) g_frames = 0, log_projection(context, camera, shape);
        }
        return;
    }
    using Get = uintptr_t (*)(uintptr_t, uintptr_t);
    const uintptr_t slot = *reinterpret_cast<const uintptr_t*>(g_main->addr(rise::build::kSceneSlot));
    const uintptr_t scene = slot ? *reinterpret_cast<const uintptr_t*>(slot) : 0;
    const uintptr_t view = scene ? reinterpret_cast<Get>(g_camera.main_view)(context, scene) : 0;
    const uintptr_t camera = view ? reinterpret_cast<Get>(g_camera.view_camera)(context, view) : 0;
    if (!camera) {
        static bool told = false;
        if (!told) printf("[wide] no main camera yet (scene %#lx, view %#lx)\n", scene, view), told = true;
        return;
    }
    const float aspect = wide ? shape : kGameAspect;
    const uintptr_t boxed = box_single(context, aspect);
    if (!boxed || !invoke(context, g_camera.set_aspect, camera, &boxed, 1)) {
        static bool told = false;
        if (!told) printf("[wide] the camera's set_AspectRatio failed (%s)\n", boxed ? "the game threw" : "no box"), told = true;
        return;
    }
    widen_fov(context, camera, wide ? shape / kGameAspect : 1.0f);
    size_interface(context, wide ? 1080.0f * shape : 1920.0f);
    if (wide) log_projection(context, camera, shape);
    if (g_camera.applied != wide) printf("[wide] camera at %.3f, field of view %.2f (the game's %.2f)\n", aspect, g_camera.our_fov, g_camera.base_fov);
    g_camera.applied = wide;
}

// BeginRendering, then ours
void after_begin_rendering(void* instance) {
    g_begin_rendering(instance);
    if (const uintptr_t context = vm_context()) update_camera(context);
}

// Puts after_begin_rendering in BeginRendering's slot (once via.Application exists: from the first frame)
void hook_begin_rendering() {
    g_hooked = true;
    const uintptr_t app_slot = *reinterpret_cast<const uintptr_t*>(g_main->addr(rise::build::kApplicationSlot));
    const uintptr_t app = app_slot ? *reinterpret_cast<const uintptr_t*>(app_slot) : 0;
    const uintptr_t ro = g_main->addr(g_main->seg_off[1]), ro_end = ro + g_main->seg_size[1];
    static const char kName[] = "BeginRendering";
    for (size_t i = 0; app && i < rise::build::kEntryCount; i++) {
        const uintptr_t row = app + rise::build::kEntryRows + rise::build::kEntryStride * i;
        const uintptr_t name = *reinterpret_cast<const uintptr_t*>(row);
        if (name < ro || name + sizeof kName > ro_end || memcmp(reinterpret_cast<const void*>(name), kName, sizeof kName) != 0)
            continue;
        auto* slot = reinterpret_cast<void (**)(void*)>(row - 16);
        const uintptr_t function = reinterpret_cast<uintptr_t>(*slot);
        if (!function) break;
        g_begin_rendering = *slot;
        *slot = after_begin_rendering;
        printf("[game] following BeginRendering (entry %zu)\n", i);
        return;
    }
    printf("[game] BeginRendering not found: the aspect ratio stretches the picture\n");
}

}  // namespace

size_t prepare(const Module& main) {
    try {
        if (memcmp(main.build_id, rise::build::kBuildId, sizeof rise::build::kBuildId) != 0)
            throw std::runtime_error("not the known main");
        if (main.seg_off[0] != 0 || main.seg_size[0] <= rise::build::kInvoke ||
            *reinterpret_cast<const uint32_t*>(main.base + rise::build::kPlayerUpdateRva) != rise::build::kPlayerUpdateCode ||
            *reinterpret_cast<const uint32_t*>(main.base + rise::build::kInvoke) != rise::build::kInvokeCode)
            throw std::runtime_error("PlayerManager.update isn't where it should be");
        auto tdb = std::make_unique<rise::Tdb>(main);
        const uint32_t manager = tdb->find("snow.player.PlayerManager");
        if (!manager || tdb->method(rise::build::kPlayerUpdateMethod, manager) != "update")
            throw std::runtime_error("the TDB doesn't match the known build");
        g_tdb = std::move(tdb);
        g_main = &main;
        printf("[game] per-frame hook on PlayerManager.update\n");
        return rise::build::kPlayerUpdateRva;
    } catch (const std::exception& e) {
        printf("[game] no per-frame hook (%s): the aspect ratio stretches the picture\n", e.what());
        return 0;
    }
}

void on_update(uint64_t, uint64_t) {
    if (g_tdb && !g_hooked) hook_begin_rendering();
}

}  // namespace game_frame
