// SPDX-License-Identifier: GPL-3.0-or-later
// The Vulkan side of the faithful pre-upscale effect.
//
// The pre-upscale hook hands us the host's VkDevice, a recording command buffer, the frame's
// images and get_device_proc_addr (Vulkan's vkGetDeviceProcAddr). Every Vulkan entry point is
// loaded through that — the mod never links libvulkan and never assumes one is present.
//
// PengVIn keeps its images in VK_IMAGE_LAYOUT_GENERAL, and the FSR pass reads the colour image
// there too (fidelityfx.rs: "PengVIn's images are in GENERAL"), so nothing here ever transitions
// a layout: the effect renders straight into GENERAL, over the game's picture, and hands it back
// in the same layout the upscaler expects.
#pragma once

#include <cstdint>

namespace vkeffect {

// Draws the effect into the frame the hook is recording. The first call builds everything — it
// probes the colour image's format, creates the render pass, the pipeline and one framebuffer
// per colour image (the game rotates a couple of them, so the handle changes frame to frame);
// later calls only record. Fail-safe: if anything is missing or fails it logs and leaves the
// frame untouched, returning false.
bool tint_frame(uintptr_t device, uintptr_t get_device_proc_addr, uintptr_t cmd,
                uint64_t color_image, uint32_t width, uint32_t height);

}  // namespace vkeffect