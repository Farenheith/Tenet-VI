// SPDX-License-Identifier: GPL-3.0-or-later
#include "vk_effect.h"

#include "pv_shim.h"

// Types and PFN_ typedefs only — VK_NO_PROTOTYPES keeps the header from declaring the functions
// themselves, so nothing here pulls in a libvulkan symbol at link time. Every call goes through a
// pointer loaded from the hook's get_device_proc_addr.
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

namespace vkeffect {
namespace {

// The function table. Grows as the effect does (pipelines, images, barriers, descriptor sets);
// for the proof only the shader-module pair is needed.
struct Funcs {
    PFN_vkGetDeviceProcAddr   get_device_proc_addr     = nullptr;
    PFN_vkCreateShaderModule  vkCreateShaderModule     = nullptr;
    PFN_vkDestroyShaderModule vkDestroyShaderModule    = nullptr;
};

}  // namespace

bool probe(uintptr_t device_, uintptr_t proc_addr_, const uint32_t* spv, uint32_t spv_len) {
    if (device_ == 0 || proc_addr_ == 0) {
        pv::log("vk: the hook carried no device / get_device_proc_addr");
        return false;
    }
    const auto device = reinterpret_cast<VkDevice>(device_);
    Funcs f;
    f.get_device_proc_addr = reinterpret_cast<PFN_vkGetDeviceProcAddr>(proc_addr_);
    f.vkCreateShaderModule =
        reinterpret_cast<PFN_vkCreateShaderModule>(f.get_device_proc_addr(device, "vkCreateShaderModule"));
    f.vkDestroyShaderModule =
        reinterpret_cast<PFN_vkDestroyShaderModule>(f.get_device_proc_addr(device, "vkDestroyShaderModule"));
    if (!f.vkCreateShaderModule || !f.vkDestroyShaderModule) {
        pv::log("vk: get_device_proc_addr did not hand back the shader-module functions");
        return false;
    }
    if (!spv || spv_len < 4) {
        pv::log("vk: no SPIR-V to build a shader module from");
        return false;
    }

    VkShaderModuleCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    ci.codeSize = spv_len;
    ci.pCode = spv;
    VkShaderModule module = VK_NULL_HANDLE;
    const VkResult r = f.vkCreateShaderModule(device, &ci, nullptr, &module);
    if (r == VK_SUCCESS && module != VK_NULL_HANDLE) {
        pv::log("vk: shader module created from our SPIR-V — the Vulkan path works, the effect can be built here");
        f.vkDestroyShaderModule(device, module, nullptr);
        return true;
    }
    pv::logf("vk: vkCreateShaderModule failed (%d)", static_cast<int>(r));
    return false;
}

}  // namespace vkeffect