// SPDX-License-Identifier: GPL-3.0-or-later
#include "vk_effect.h"

#include "pv_shim.h"

// Types and PFN_ typedefs only — VK_NO_PROTOTYPES keeps the header from declaring the functions
// themselves, so nothing here pulls in a libvulkan symbol at link time. Every call goes through a
// pointer loaded from the hook's get_device_proc_addr.
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include "fullscreen_spv.h"
#include "tint_spv.h"

#include <cstdint>
#include <map>

namespace vkeffect {
namespace {

// Every device function the effect uses, loaded once from the hook's get_device_proc_addr.
struct Funcs {
    PFN_vkGetDeviceProcAddr       gdpa = nullptr;
    PFN_vkCreateShaderModule      createShaderModule = nullptr;
    PFN_vkDestroyShaderModule     destroyShaderModule = nullptr;
    PFN_vkCreateImageView         createImageView = nullptr;
    PFN_vkDestroyImageView        destroyImageView = nullptr;
    PFN_vkCreateRenderPass        createRenderPass = nullptr;
    PFN_vkCreatePipelineLayout    createPipelineLayout = nullptr;
    PFN_vkCreateGraphicsPipelines createGraphicsPipelines = nullptr;
    PFN_vkCreateFramebuffer       createFramebuffer = nullptr;
    PFN_vkCmdBeginRenderPass      cmdBeginRenderPass = nullptr;
    PFN_vkCmdEndRenderPass        cmdEndRenderPass = nullptr;
    PFN_vkCmdBindPipeline         cmdBindPipeline = nullptr;
    PFN_vkCmdSetViewport          cmdSetViewport = nullptr;
    PFN_vkCmdSetScissor           cmdSetScissor = nullptr;
    PFN_vkCmdDraw                 cmdDraw = nullptr;
};

Funcs    g_f;
// Namespace-scope handles are zero-initialized by the standard, so the explicit VK_NULL_HANDLE
// they carried is redundant — and spelling it out on consecutive non-dispatchable handles broke
// the build, so they are declared bare.
VkDevice g_device;
VkFormat g_format = VK_FORMAT_UNDEFINED;
VkRenderPass g_render_pass;
VkPipelineLayout g_layout;
VkPipeline g_pipeline;
bool     g_ready  = false;
bool     g_logged = false;

// The game rotates a couple of colour images, so the handle the hook is handed changes from
// frame to frame. Every distinct image gets one view + framebuffer, kept for the session — a
// handful at most.
struct Slot {
    VkImageView   view = VK_NULL_HANDLE;
    VkFramebuffer fb   = VK_NULL_HANDLE;
};
std::map<uint64_t, Slot> g_slots;

template <typename T>
T load(const char* name) {
    return reinterpret_cast<T>(g_f.gdpa(g_device, name));
}

bool load_funcs(uintptr_t device_, uintptr_t proc_addr_) {
    if (g_f.gdpa) return true;  // already loaded
    g_device = reinterpret_cast<VkDevice>(device_);
    g_f.gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(proc_addr_);
    if (!g_f.gdpa) {
        pv::log("vk: the hook carried no get_device_proc_addr");
        return false;
    }
    g_f.createShaderModule      = load<PFN_vkCreateShaderModule>("vkCreateShaderModule");
    g_f.destroyShaderModule     = load<PFN_vkDestroyShaderModule>("vkDestroyShaderModule");
    g_f.createImageView         = load<PFN_vkCreateImageView>("vkCreateImageView");
    g_f.destroyImageView        = load<PFN_vkDestroyImageView>("vkDestroyImageView");
    g_f.createRenderPass        = load<PFN_vkCreateRenderPass>("vkCreateRenderPass");
    g_f.createPipelineLayout    = load<PFN_vkCreatePipelineLayout>("vkCreatePipelineLayout");
    g_f.createGraphicsPipelines = load<PFN_vkCreateGraphicsPipelines>("vkCreateGraphicsPipelines");
    g_f.createFramebuffer       = load<PFN_vkCreateFramebuffer>("vkCreateFramebuffer");
    g_f.cmdBeginRenderPass      = load<PFN_vkCmdBeginRenderPass>("vkCmdBeginRenderPass");
    g_f.cmdEndRenderPass        = load<PFN_vkCmdEndRenderPass>("vkCmdEndRenderPass");
    g_f.cmdBindPipeline         = load<PFN_vkCmdBindPipeline>("vkCmdBindPipeline");
    g_f.cmdSetViewport          = load<PFN_vkCmdSetViewport>("vkCmdSetViewport");
    g_f.cmdSetScissor           = load<PFN_vkCmdSetScissor>("vkCmdSetScissor");
    g_f.cmdDraw                 = load<PFN_vkCmdDraw>("vkCmdDraw");
    if (!g_f.createShaderModule || !g_f.createImageView || !g_f.createRenderPass ||
        !g_f.createPipelineLayout || !g_f.createGraphicsPipelines || !g_f.createFramebuffer ||
        !g_f.cmdBeginRenderPass || !g_f.cmdEndRenderPass || !g_f.cmdBindPipeline ||
        !g_f.cmdSetViewport || !g_f.cmdSetScissor || !g_f.cmdDraw) {
        pv::log("vk: this host is missing one of the device functions the effect needs");
        return false;
    }
    return true;
}

VkShaderModule make_module(const uint32_t* spv, uint32_t bytes) {
    VkShaderModuleCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    ci.codeSize = bytes;
    ci.pCode = spv;
    VkShaderModule m = VK_NULL_HANDLE;
    if (g_f.createShaderModule(g_device, &ci, nullptr, &m) != VK_SUCCESS || m == VK_NULL_HANDLE)
        return VK_NULL_HANDLE;
    return m;
}

// An image view only validates against the image's own format, so the candidate the driver
// accepts is the format the colour image really has. These three are exactly what the FSR
// input() reads (external.rs), so one of them must match.
VkFormat probe_format(uint64_t image) {
    static const VkFormat candidates[] = {
        VK_FORMAT_R16G16B16A16_SFLOAT,
        VK_FORMAT_B10G11R11_UFLOAT_PACK32,
        VK_FORMAT_E5B9G9R9_UFLOAT_PACK32,
    };
    for (VkFormat f : candidates) {
        VkImageViewCreateInfo vi{};
        vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vi.image = reinterpret_cast<VkImage>(image);
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = f;
        vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        vi.subresourceRange.levelCount = 1;
        vi.subresourceRange.layerCount = 1;
        VkImageView test = VK_NULL_HANDLE;
        const VkResult r = g_f.createImageView(g_device, &vi, nullptr, &test);
        pv::logf("vk: colour format probe %d -> %d", static_cast<int>(f), static_cast<int>(r));
        if (r == VK_SUCCESS) {
            if (test) g_f.destroyImageView(g_device, test, nullptr);
            return f;
        }
    }
    return VK_FORMAT_UNDEFINED;
}

bool build_pipeline(uint64_t color_image) {
    g_format = probe_format(color_image);
    if (g_format == VK_FORMAT_UNDEFINED) {
        pv::log("vk: the colour image is none of the three formats the FSR reads — giving up");
        return false;
    }

    // One colour attachment, GENERAL in and out. PengVIn keeps its images in GENERAL and the FSR
    // pass reads the colour there too, so no layout is ever transitioned. LOAD keeps the game's
    // picture, the tint blends over it, STORE keeps the result for the upscaler.
    VkAttachmentDescription att{};
    att.format = g_format;
    att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = VK_IMAGE_LAYOUT_GENERAL;
    att.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_GENERAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &ref;
    VkRenderPassCreateInfo rpci{};
    rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpci.attachmentCount = 1;
    rpci.pAttachments = &att;
    rpci.subpassCount = 1;
    rpci.pSubpasses = &sub;
    if (g_f.createRenderPass(g_device, &rpci, nullptr, &g_render_pass) != VK_SUCCESS) {
        pv::log("vk: createRenderPass failed");
        return false;
    }

    // No descriptor sets — the tint shader needs no textures, it just blends a flat colour.
    VkPipelineLayoutCreateInfo plci{};
    plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    if (g_f.createPipelineLayout(g_device, &plci, nullptr, &g_layout) != VK_SUCCESS) {
        pv::log("vk: createPipelineLayout failed");
        return false;
    }

    VkShaderModule vert = make_module(fullscreen_spv, fullscreen_spv_bytes);
    VkShaderModule frag = make_module(tint_spv, tint_spv_bytes);
    if (!vert || !frag) {
        pv::log("vk: shader module creation failed");
        return false;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vert;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = frag;
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{};
    vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vp.viewportCount = 1;
    vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.f;
    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_TRUE;
    blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                           VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1;
    cb.pAttachments = &blend;
    VkDynamicState dyn_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{};
    dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = 2;
    dyn.pDynamicStates = dyn_states;

    VkGraphicsPipelineCreateInfo gpci{};
    gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gpci.stageCount = 2;
    gpci.pStages = stages;
    gpci.pVertexInputState = &vertex_input;
    gpci.pInputAssemblyState = &ia;
    gpci.pViewportState = &vp;
    gpci.pRasterizationState = &rs;
    gpci.pMultisampleState = &ms;
    gpci.pDepthStencilState = nullptr;
    gpci.pColorBlendState = &cb;
    gpci.pDynamicState = &dyn;
    gpci.layout = g_layout;
    gpci.renderPass = g_render_pass;
    gpci.subpass = 0;
    if (g_f.createGraphicsPipelines(g_device, VK_NULL_HANDLE, 1, &gpci, nullptr, &g_pipeline) != VK_SUCCESS) {
        pv::log("vk: createGraphicsPipelines failed");
        return false;
    }
    g_f.destroyShaderModule(g_device, vert, nullptr);
    g_f.destroyShaderModule(g_device, frag, nullptr);
    return true;
}

Slot& slot_for(uint64_t color_image, uint32_t w, uint32_t h) {
    auto it = g_slots.find(color_image);
    if (it != g_slots.end()) return it->second;
    Slot s;
    VkImageViewCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vi.image = reinterpret_cast<VkImage>(color_image);
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = g_format;
    vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    vi.subresourceRange.levelCount = 1;
    vi.subresourceRange.layerCount = 1;
    if (g_f.createImageView(g_device, &vi, nullptr, &s.view) != VK_SUCCESS) s.view = VK_NULL_HANDLE;
    if (s.view) {
        VkImageView attachments[1] = {s.view};
        VkFramebufferCreateInfo fi{};
        fi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fi.renderPass = g_render_pass;
        fi.attachmentCount = 1;
        fi.pAttachments = attachments;
        fi.width = w;
        fi.height = h;
        fi.layers = 1;
        if (g_f.createFramebuffer(g_device, &fi, nullptr, &s.fb) != VK_SUCCESS) s.fb = VK_NULL_HANDLE;
    }
    if (!s.fb) pv::log("vk: could not build a framebuffer for this colour image");
    return g_slots.emplace(color_image, s).first->second;
}

}  // namespace

bool tint_frame(uintptr_t device_, uintptr_t proc_addr_, uintptr_t cmd_,
                uint64_t color_image, uint32_t w, uint32_t h) {
    if (w == 0 || h == 0 || color_image == 0 || cmd_ == 0) return false;
    if (!g_ready) {
        if (!load_funcs(device_, proc_addr_)) return false;
        if (!build_pipeline(color_image)) return false;
        g_ready = true;
        pv::log("vk: the tint pipeline is ready — the hook can draw into the frame");
    }
    Slot& s = slot_for(color_image, w, h);
    if (!s.fb) return false;

    auto cmd = reinterpret_cast<VkCommandBuffer>(cmd_);
    VkRenderPassBeginInfo rp{};
    rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rp.renderPass = g_render_pass;
    rp.framebuffer = s.fb;
    rp.renderArea.offset = {0, 0};
    rp.renderArea.extent = {w, h};
    g_f.cmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
    g_f.cmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_pipeline);
    VkViewport vp{0.f, 0.f, static_cast<float>(w), static_cast<float>(h), 0.f, 1.f};
    g_f.cmdSetViewport(cmd, 0, 1, &vp);
    VkRect2D sc{{0, 0}, {w, h}};
    g_f.cmdSetScissor(cmd, 0, 1, &sc);
    g_f.cmdDraw(cmd, 3, 1, 0, 0);
    g_f.cmdEndRenderPass(cmd);

    if (!g_logged) {
        g_logged = true;
        pv::log("vk: the hook drew its first tinted frame — the Vulkan path renders into the game");
    }
    return true;
}

}  // namespace vkeffect