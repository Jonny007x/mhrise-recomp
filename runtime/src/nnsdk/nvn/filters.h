#pragma once
// Picture filters (mhr.ini filter = 1..11, filter_strength = 0..100): a compute pass over the game's finished frame,
// before FSR or the blit take it to the screen. The presets are Winlator Ludashi Plus's (shaders/filters.comp). Off by
// default: then nothing runs and nothing is allocated.

#include "nnsdk/nvn/vk.h"

namespace nvn::filters {

// The filtered copy of src (a sampled view, in GENERAL, of an RGBA8 image of size extent) in image/view, also in
// GENERAL, ready to be read by a compute shader or a transfer. false with the filters off or if they can't run: the
// caller keeps src.
bool apply(VkCommandBuffer cmd, VkImageView src, VkFormat format, VkExtent2D extent, VkImage& image, VkImageView& view);

}  // namespace nvn::filters
