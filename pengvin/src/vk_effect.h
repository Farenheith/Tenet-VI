// SPDX-License-Identifier: GPL-3.0-or-later
// The Vulkan side of the faithful pre-upscale effect.
//
// The pre-upscale hook hands us the host's VkDevice, a recording command buffer and the frame's
// images, plus get_device_proc_addr (Vulkan's vkGetDeviceProcAddr). Every Vulkan entry point we
// use is loaded through that — the mod never links libvulkan and never assumes one is present.
//
// This file starts as a proof: it loads the shader-module functions and creates (then destroys)
// a shader module from our SPIR-V, which is the smallest thing that proves the device and the
// function loading actually work from inside the hook. The grading pass, the temp image and the
// pipelines grow on top of the same function table.
#pragma once

#include <cstdint>

namespace vkeffect {

// Creates a shader module from the given SPIR-V on the hook's device and destroys it again.
// A device-side operation that does not touch the command buffer, so it is safe to call from the
// hook. Returns true when the module was created — i.e. the Vulkan path is usable.
bool probe(uintptr_t device, uintptr_t get_device_proc_addr, const uint32_t* spv, uint32_t spv_len);

}  // namespace vkeffect