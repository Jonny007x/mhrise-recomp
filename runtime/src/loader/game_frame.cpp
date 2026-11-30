// See game_frame.h.
//
// A native function's address is the TDB's encoded offset for its method plus the same base for every method; the base
// is where PlayerManager.update is minus its own encoded offset (the offsets only exist once the game has initialised
// its TDB, so it's worked out on the first frame). Native functions take the VM context first, then the object, then
// their arguments: via.Camera.set_AspectRatio(context, camera, float).

#include "loader/game_frame.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>

#include "loader/imports.h"
#include "loader/rise_build.h"
#include "loader/tdb71.h"

namespace game_frame {
namespace {

constexpr float kGameAspect = 16.0f / 9.0f;

const Module* g_main = nullptr;
std::unique_ptr<rise::Tdb> g_tdb;

struct Camera {
    bool tried = false, ok = false, applied = false;
    uintptr_t main_view = 0, view_camera = 0, set_aspect = 0;  // native functions
    float (*picture_aspect)() = nullptr;                        // libnnsdk's: the shape the picture is shown at
} g_camera;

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

void resolve_camera() {
    g_camera.tried = true;
    try {
        g_camera.picture_aspect = reinterpret_cast<float (*)()>(nnsdk_symbol("nnsdk_picture_aspect"));
        const uint32_t camera = g_tdb->find("via.Camera");
        const uint32_t set_aspect = camera ? g_tdb->lookup_method(camera, "set_AspectRatio", 1) : 0;
        if (!g_camera.picture_aspect || !set_aspect) throw std::runtime_error("no via.Camera.set_AspectRatio");
        g_camera.set_aspect = native(set_aspect);
        g_camera.main_view = native(rise::build::kMainViewMethod);
        g_camera.view_camera = native(rise::build::kViewCameraMethod);
        g_camera.ok = true;
    } catch (const std::exception& e) {
        printf("[wide] the camera's shape stays the game's: %s\n", e.what());
    }
}

// The picture's shape for the camera when it isn't the game's 16:9, put back to 16:9 once when it returns
void update_camera(uint64_t context) {
    if (!g_camera.tried) resolve_camera();
    if (!g_camera.ok) return;
    const float shape = g_camera.picture_aspect();
    const bool wide = shape > 0.5f && shape < 6.0f && std::fabs(shape / kGameAspect - 1.0f) > 0.01f;
    if (!wide && !g_camera.applied) return;
    using Get = uintptr_t (*)(uintptr_t, uintptr_t);
    const uintptr_t slot = *reinterpret_cast<const uintptr_t*>(g_main->addr(rise::build::kSceneSlot));
    const uintptr_t scene = slot ? *reinterpret_cast<const uintptr_t*>(slot) : 0;
    const uintptr_t view = scene ? reinterpret_cast<Get>(g_camera.main_view)(context, scene) : 0;
    const uintptr_t camera = view ? reinterpret_cast<Get>(g_camera.view_camera)(context, view) : 0;
    if (!camera) return;
    reinterpret_cast<void (*)(uintptr_t, uintptr_t, float)>(g_camera.set_aspect)(context, camera, wide ? shape : kGameAspect);
    if (g_camera.applied != wide) printf("[wide] camera at %.3f\n", wide ? shape : kGameAspect);
    g_camera.applied = wide;
}

}  // namespace

size_t prepare(const Module& main) {
    try {
        if (memcmp(main.build_id, rise::build::kBuildId, sizeof rise::build::kBuildId) != 0)
            throw std::runtime_error("not the known main");
        if (main.seg_off[0] != 0 || main.seg_size[0] <= rise::build::kPlayerUpdateRva ||
            *reinterpret_cast<const uint32_t*>(main.base + rise::build::kPlayerUpdateRva) != rise::build::kPlayerUpdateCode)
            throw std::runtime_error("PlayerManager.update isn't where it should be");
        auto tdb = std::make_unique<rise::Tdb>(main);
        const uint32_t manager = tdb->find("snow.player.PlayerManager");
        if (!manager || tdb->method(rise::build::kPlayerUpdateMethod, manager) != "update")
            throw std::runtime_error("the TDB doesn't match the known build");
        g_tdb = std::move(tdb);
        g_main = &main;
        return rise::build::kPlayerUpdateRva;
    } catch (const std::exception& e) {
        printf("[game] no per-frame hook (%s): the aspect ratio stretches the picture\n", e.what());
        return 0;
    }
}

void on_update(uint64_t vm_context, uint64_t) {
    if (!g_tdb || !vm_context) return;
    update_camera(vm_context);
}

}  // namespace game_frame
