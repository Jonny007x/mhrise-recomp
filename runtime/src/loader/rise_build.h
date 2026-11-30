#pragma once
// The one Switch build of MH Rise the port knows (16.0.1): where its code is, checked before anything uses it.

#include <cstddef>
#include <cstdint>

namespace rise::build {

constexpr uint8_t kBuildId[20] = {0x55, 0xd5, 0x0c, 0xa1, 0x80, 0x5e, 0x9c, 0x5b, 0xba, 0x50,
                                  0x8d, 0x60, 0x1a, 0xdd, 0x85, 0x2f, 0x25, 0x5a, 0x32, 0xba};

// snow.player.PlayerManager.update: once a frame on the engine thread, in the village and in quests (x0 the VM
// context, x1 the manager). Verified on-device against the live TDB and the managed vtable. Its encoded offset in the
// TDB gives the base the other methods' native functions are counted from.
constexpr size_t kPlayerUpdateRva = 0x5b79bbc;
constexpr uint32_t kPlayerUpdateCode = 0xd10103ff;  // (its first instruction)
constexpr size_t kPlayerUpdateMethod = 225661;      // its row in the TDB

// The scene's slot, and the native getters from the scene to its main view and from the view to its camera
constexpr size_t kSceneSlot = 0x12674898;
constexpr size_t kMainViewMethod = 734924, kViewCameraMethod = 734346;

// via.Application (its slot) and its module entries: 269 rows from +0x8e0, 0xd0 apart, each the entry's name at +0, and
// the function the frame calls 16 bytes before the row. BeginRendering runs once a frame on the engine thread after the
// game's update (the camera included), before drawing.
constexpr size_t kApplicationSlot = 0x12674850;
constexpr size_t kEntryRows = 0x8e0, kEntryStride = 0xd0, kEntryCount = 269;

// The VM: its per-thread contexts (the table at +0x408, its size at +0x410, the thread's index in the game's TLS at
// +0x20), the call that runs any method with boxed arguments (as RuntimeMethodInfo.Invoke does), and the allocation
// of a managed object of a type
constexpr size_t kVmSlot = 0x12950358;
constexpr size_t kInvoke = 0x6b61f2c;
constexpr uint32_t kInvokeCode = 0xa9ba6ffc;
constexpr size_t kAllocate = 0x6b64068;

}  // namespace rise::build
