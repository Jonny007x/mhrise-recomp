#pragma once
// The one Switch build of MH Rise the port knows (16.0.1): where its code is, checked before anything uses it.

#include <cstddef>
#include <cstdint>

namespace rise::build {

constexpr uint8_t kBuildId[20] = {0x55, 0xd5, 0x0c, 0xa1, 0x80, 0x5e, 0x9c, 0x5b, 0xba, 0x50,
                                  0x8d, 0x60, 0x1a, 0xdd, 0x85, 0x2f, 0x25, 0x5a, 0x32, 0xba};

// snow.player.PlayerManager.update: once a frame on the engine thread, in the village and in quests (x0 the VM
// context, x1 the manager). Verified on-device against the live TDB and the managed vtable.
constexpr size_t kPlayerUpdateRva = 0x5b79bbc;
constexpr uint32_t kPlayerUpdateCode = 0xd10103ff;  // (its first instruction)
constexpr size_t kPlayerUpdateMethod = 225661;      // its row in the TDB

// The scene's slot, and the native getters from the scene to its main view and from the view to its camera
constexpr size_t kSceneSlot = 0x12674898;
constexpr size_t kMainViewMethod = 734924, kViewCameraMethod = 734346;

}  // namespace rise::build
