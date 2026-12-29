#include "render/raymarch_pass.h"

#include "render/mem_tally.h"
#include "render/vk_buffer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "render/material_textures.h"
#include "render/render_io.h"
#include "render/vk_common.h"
#include "render/vk_device.h"
#include "render/vk_renderer.h"
#include "render/voxel_mirror.h"

namespace giga::gpu {

namespace {

constexpr VkShaderStageFlags kPushStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

VkDeviceSize align_up(VkDeviceSize v, VkDeviceSize align) {
    if (align <= 1) return v;
    return ((v + align - 1) / align) * align;
}

std::uint32_t find_mem_type(const VkPhysicalDeviceMemoryProperties& mp,
                            std::uint32_t typeBits,
                            VkMemoryPropertyFlags props) {
    for (std::uint32_t t = 0; t < mp.memoryTypeCount; ++t)
        if ((typeBits & (1u << t)) &&
            (mp.memoryTypes[t].propertyFlags & props) == props)
            return t;
    return UINT32_MAX;
}

std::string join(const char* dir, const char* file) {
    std::string s = dir ? dir : "";
    if (!s.empty() && s.back() != '/' && s.back() != '\\') s += '/';
    s += file;
    return s;
}

bool read_spv(const std::string& path, std::vector<char>& out) {
    std::FILE* f = fopen_utf8(path, "rb");
    if (!f) {
        std::fprintf(stderr, "[raymarch] cannot open %s\n", path.c_str());
        return false;
    }
    std::fseek(f, 0, SEEK_END);
    long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (n <= 0 || (n % 4) != 0) {
        std::fclose(f);
        return false;
    }
    out.resize(static_cast<std::size_t>(n));
    const bool ok = std::fread(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    return ok;
}

bool make_module(VkDevice dev, const std::vector<char>& code, VkShaderModule* out) {
    VkShaderModuleCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    ci.codeSize = code.size();
    ci.pCode = reinterpret_cast<const std::uint32_t*>(code.data());
    return vkCreateShaderModule(dev, &ci, nullptr, out) == VK_SUCCESS;
}

}

bool RaymarchPass::init(VulkanDevice& dev, VkRenderPass renderPass,
                        const char* shaderDir, const VoxelMirror& mirror,
                        const MaterialTextures& materials,
                        VkDescriptorSetLayout lightGridSetLayout) {
    if (dev.device == VK_NULL_HANDLE || renderPass == VK_NULL_HANDLE ||
        !shaderDir ||
        dev.props.limits.maxPushConstantsSize < sizeof(CubePush))
        return false;
    dev_ = &dev;
    lightGridSetLayout_ = lightGridSetLayout;
    texSetLayout_ = materials.texture_set_layout();
    texSet_ = materials.texture_descriptor_set();
    textured_ = materials.textured() && texSetLayout_ != VK_NULL_HANDLE &&
                texSet_ != VK_NULL_HANDLE;

    voxelSetLayout_ = mirror.voxel_set_layout();
    voxelSet_ = mirror.voxel_set();
    if (!create_descriptors() || !create_half_pass() ||
        !create_pipeline(renderPass, shaderDir)) {
        destroy();
        return false;
    }
    std::fprintf(stderr, "[raymarch] world pass up (%s)\n",
                 textured_ ? "textured" : "procedural-only");
    return true;
}

bool RaymarchPass::create_descriptors() {
    // Сет полурезного света: 2 сэмплера (диффуз+t, спекуляр). Лейаут нужен
    // ДО пайплайн-лейаута; сами картинки создаются лениво по размеру кадра.
    {
        VkSamplerCreateInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        // билатераль сама берёт 4 текселя
        si.magFilter = VK_FILTER_NEAREST;
        si.minFilter = VK_FILTER_NEAREST;
        si.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VK_TRY(vkCreateSampler(dev_->device, &si, nullptr, &halfSampler_));
        VkDescriptorSetLayoutBinding hb[2]{};
        for (std::uint32_t i = 0; i < 2; ++i) {
            hb[i].binding = i;
            hb[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            hb[i].descriptorCount = 1;
            hb[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        VkDescriptorSetLayoutCreateInfo hli{};
        hli.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        hli.bindingCount = 2;
        hli.pBindings = hb;
        VK_TRY(vkCreateDescriptorSetLayout(dev_->device, &hli, nullptr,
                                           &halfSetLayout_));
    }

    constexpr std::uint32_t kFrames = static_cast<std::uint32_t>(kMaxFramesInFlight);
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2u * kFrames};
    VkDescriptorPoolCreateInfo pi{};
    pi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pi.maxSets = kFrames;
    pi.poolSizeCount = 1;
    pi.pPoolSizes = &size;
    VK_TRY(vkCreateDescriptorPool(dev_->device, &pi, nullptr, &descPool_));
    for (int f = 0; f < kMaxFramesInFlight; ++f) {
        VkDescriptorSetAllocateInfo hai{};
        hai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        hai.descriptorPool = descPool_;
        hai.descriptorSetCount = 1;
        hai.pSetLayouts = &halfSetLayout_;
        VK_TRY(vkAllocateDescriptorSets(dev_->device, &hai, &halfSets_[f]));
    }
    return true;
}

bool RaymarchPass::create_pipeline(VkRenderPass renderPass,
                                   const char* shaderDir) {
    std::vector<char> vsrc, fsrc;
    if (!read_spv(join(shaderDir, "raymarch.vert.spv"), vsrc)) return false;
    // Без текстур — свой модуль: текстурный статически объявляет массивы сэмплеров, которых тогда нет
    const char* fragSpv = textured_ ? "raymarch_tex.frag.spv" : "raymarch.frag.spv";
    if (!read_spv(join(shaderDir, fragSpv), fsrc)) return false;

    VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
    if (!make_module(dev_->device, vsrc, &vs)) return false;
    if (!make_module(dev_->device, fsrc, &fs)) {
        vkDestroyShaderModule(dev_->device, vs, nullptr);
        return false;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fs;
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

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
    rs.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineColorBlendAttachmentState cba{};
    cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                         VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1;
    cb.pAttachments = &cba;

    // The marcher IS the depth source: ALWAYS + write, gl_FragDepth per pixel.
    // Raster passes after it keep their LESS test and occlude correctly.
    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable = VK_TRUE;
    ds.depthWriteEnable = VK_TRUE;
    ds.depthCompareOp = VK_COMPARE_OP_ALWAYS;

    VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dsi{};
    dsi.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dsi.dynamicStateCount = 2;
    dsi.pDynamicStates = dyn;

    VkPushConstantRange pcr{};
    pcr.stageFlags = kPushStages;
    pcr.offset = 0;
    pcr.size = sizeof(CubePush);

    VkDescriptorSetLayout setLayouts[4] = {voxelSetLayout_, lightGridSetLayout_,
                                           textured_ ? texSetLayout_
                                                     : halfSetLayout_,
                                           halfSetLayout_};
    std::uint32_t setCount = textured_ ? 4 : 3;

    VkPipelineLayoutCreateInfo lci{};
    lci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    lci.pushConstantRangeCount = 1;
    lci.pPushConstantRanges = &pcr;
    lci.setLayoutCount = setCount;
    lci.pSetLayouts = setLayouts;
    bool ok = vkCreatePipelineLayout(dev_->device, &lci, nullptr, &layout_) ==
              VK_SUCCESS;

    if (ok) {
        VkGraphicsPipelineCreateInfo gp{};
        gp.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        gp.stageCount = 2;
        gp.pStages = stages;
        gp.pVertexInputState = &vi;
        gp.pInputAssemblyState = &ia;
        gp.pViewportState = &vp;
        gp.pRasterizationState = &rs;
        gp.pMultisampleState = &ms;
        gp.pColorBlendState = &cb;
        gp.pDepthStencilState = &ds;
        gp.pDynamicState = &dsi;
        gp.layout = layout_;
        gp.renderPass = renderPass;
        gp.subpass = 0;
        ok = vkCreateGraphicsPipelines(dev_->device, VK_NULL_HANDLE, 1, &gp,
                                       nullptr, &pipeline_) == VK_SUCCESS;
    }

    vkDestroyShaderModule(dev_->device, fs, nullptr);
    if (!ok) {
        vkDestroyShaderModule(dev_->device, vs, nullptr);
        std::fprintf(stderr, "[vk] raymarch pipeline creation failed\n");
        return false;
    }

    // Полупасс-пайплайн: тот же вершинный треугольник, фрагмент —
    // raymarch_light (производитель света), 2 цветовые цели, глубины нет.
    {
        std::vector<char> lsrc;
        if (!read_spv(join(shaderDir, "raymarch_light.frag.spv"), lsrc)) {
            vkDestroyShaderModule(dev_->device, vs, nullptr);
            return false;
        }
        VkShaderModule lfs = VK_NULL_HANDLE;
        if (!make_module(dev_->device, lsrc, &lfs)) {
            vkDestroyShaderModule(dev_->device, vs, nullptr);
            return false;
        }
        VkPipelineShaderStageCreateInfo lstages[2] = {stages[0], stages[1]};
        lstages[1].module = lfs;

        VkPipelineColorBlendAttachmentState lcba[2] = {cba, cba};
        VkPipelineColorBlendStateCreateInfo lcb = cb;
        lcb.attachmentCount = 2;
        lcb.pAttachments = lcba;
        VkPipelineDepthStencilStateCreateInfo lds{};
        lds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;

        VkGraphicsPipelineCreateInfo gp{};
        gp.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        gp.stageCount = 2;
        gp.pStages = lstages;
        gp.pVertexInputState = &vi;
        gp.pInputAssemblyState = &ia;
        gp.pViewportState = &vp;
        gp.pRasterizationState = &rs;
        gp.pMultisampleState = &ms;
        gp.pColorBlendState = &lcb;
        gp.pDepthStencilState = &lds;
        gp.pDynamicState = &dsi;
        gp.layout = layout_;
        gp.renderPass = halfPass_;
        gp.subpass = 0;
        ok = vkCreateGraphicsPipelines(dev_->device, VK_NULL_HANDLE, 1, &gp,
                                       nullptr, &halfPipeline_) == VK_SUCCESS;
        vkDestroyShaderModule(dev_->device, lfs, nullptr);
    }

    vkDestroyShaderModule(dev_->device, vs, nullptr);
    if (!ok) std::fprintf(stderr, "[vk] raymarch half-light pipeline failed\n");
    return ok;
}

bool RaymarchPass::create_half_pass() {
    VkAttachmentDescription at[2]{};
    for (int i = 0; i < 2; ++i) {
        at[i].format = VK_FORMAT_R16G16B16A16_SFLOAT;
        at[i].samples = VK_SAMPLE_COUNT_1_BIT;
        // перекрывается целиком
        at[i].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        at[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        at[i].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        at[i].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        at[i].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        at[i].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    VkAttachmentReference refs[2] = {
        {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
        {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}};
    VkSubpassDescription sp{};
    sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sp.colorAttachmentCount = 2;
    sp.pColorAttachments = refs;
    VkSubpassDependency deps[2]{};
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].dstSubpass = 0;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    deps[0].srcAccessMask = 0;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].srcSubpass = 0;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VkRenderPassCreateInfo rp{};
    rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rp.attachmentCount = 2;
    rp.pAttachments = at;
    rp.subpassCount = 1;
    rp.pSubpasses = &sp;
    rp.dependencyCount = 2;
    rp.pDependencies = deps;
    VK_TRY(vkCreateRenderPass(dev_->device, &rp, nullptr, &halfPass_));
    return true;
}

void RaymarchPass::destroy_half_targets() {
    if (!dev_ || dev_->device == VK_NULL_HANDLE) {
        halfExtent_ = {0, 0};
        return;
    }
    for (int f = 0; f < kMaxFramesInFlight; ++f) {
        if (halfFb_[f]) vkDestroyFramebuffer(dev_->device, halfFb_[f], nullptr);
        halfFb_[f] = VK_NULL_HANDLE;
        for (int i = 0; i < 2; ++i) {
            if (halfView_[f][i])
                vkDestroyImageView(dev_->device, halfView_[f][i], nullptr);
            if (halfImg_[f][i])
                vkDestroyImage(dev_->device, halfImg_[f][i], nullptr);
            halfView_[f][i] = VK_NULL_HANDLE;
            halfImg_[f][i] = VK_NULL_HANDLE;
        }
    }
    if (halfPoolMem_) {
        if (halfPoolBytes_ != 0) {
            mem_untally("полурезный свет (raymarch half)", halfPoolBytes_);
            halfPoolBytes_ = 0;
        }
        vkFreeMemory(dev_->device, halfPoolMem_, nullptr);
        halfPoolMem_ = VK_NULL_HANDLE;
    }
    for (int f = 0; f < kMaxFramesInFlight; ++f) {
        for (int i = 0; i < 2; ++i) {
            if (halfMem_[f][i]) {
                if (halfMemBytes_[f][i] != 0) {
                    mem_untally("полурезный свет (raymarch half)", halfMemBytes_[f][i]);
                    halfMemBytes_[f][i] = 0;
                }
                vkFreeMemory(dev_->device, halfMem_[f][i], nullptr);
                halfMem_[f][i] = VK_NULL_HANDLE;
            }
        }
    }
    halfExtent_ = {0, 0};
}

bool RaymarchPass::create_half_targets(VkExtent2D he) {
    if (he.width == 0 || he.height == 0) return false;
    auto build = [&]() -> bool {
        VkPhysicalDeviceMemoryProperties mp{};
        vkGetPhysicalDeviceMemoryProperties(dev_->physical, &mp);

        VkMemoryRequirements req[kMaxFramesInFlight][2]{};
        std::uint32_t commonBits = ~0u;
        for (int f = 0; f < kMaxFramesInFlight; ++f) {
            for (int i = 0; i < 2; ++i) {
                VkImageCreateInfo ii{};
                ii.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
                ii.imageType = VK_IMAGE_TYPE_2D;
                ii.format = VK_FORMAT_R16G16B16A16_SFLOAT;
                ii.extent = {he.width, he.height, 1};
                ii.mipLevels = 1;
                ii.arrayLayers = 1;
                ii.samples = VK_SAMPLE_COUNT_1_BIT;
                ii.tiling = VK_IMAGE_TILING_OPTIMAL;
                ii.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                           VK_IMAGE_USAGE_SAMPLED_BIT;
                ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                VK_TRY(vkCreateImage(dev_->device, &ii, nullptr, &halfImg_[f][i]));
                vkGetImageMemoryRequirements(dev_->device, halfImg_[f][i],
                                             &req[f][i]);
                commonBits &= req[f][i].memoryTypeBits;
            }
        }

        const std::uint32_t commonType =
            find_mem_type(mp, commonBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        bool sharedOk = false;
        if (commonType != UINT32_MAX) {
            VkDeviceSize offsets[kMaxFramesInFlight][2]{};
            VkDeviceSize totalBytes = 0;
            for (int f = 0; f < kMaxFramesInFlight; ++f) {
                for (int i = 0; i < 2; ++i) {
                    totalBytes = align_up(totalBytes, req[f][i].alignment);
                    offsets[f][i] = totalBytes;
                    totalBytes += req[f][i].size;
                }
            }
            VkMemoryAllocateInfo ai{};
            ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            ai.allocationSize = totalBytes;
            ai.memoryTypeIndex = commonType;
            if (vkAllocateMemory(dev_->device, &ai, nullptr, &halfPoolMem_) == VK_SUCCESS) {
                halfPoolBytes_ = totalBytes;
                mem_tally("полурезный свет (raymarch half)", halfPoolBytes_);
                for (int f = 0; f < kMaxFramesInFlight; ++f)
                    for (int i = 0; i < 2; ++i)
                        VK_TRY(vkBindImageMemory(dev_->device, halfImg_[f][i],
                                                 halfPoolMem_, offsets[f][i]));
                sharedOk = true;
            } else {
                halfPoolMem_ = VK_NULL_HANDLE;
            }
        }
        if (!sharedOk) {
            for (int f = 0; f < kMaxFramesInFlight; ++f) {
                for (int i = 0; i < 2; ++i) {
                    const std::uint32_t type = find_mem_type(
                        mp, req[f][i].memoryTypeBits,
                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
                    if (type == UINT32_MAX) return false;
                    VkMemoryAllocateInfo ai{};
                    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
                    ai.allocationSize = req[f][i].size;
                    ai.memoryTypeIndex = type;
                    VK_TRY(vkAllocateMemory(dev_->device, &ai, nullptr,
                                            &halfMem_[f][i]));
                    halfMemBytes_[f][i] = req[f][i].size;
                    mem_tally("полурезный свет (raymarch half)",
                              halfMemBytes_[f][i]);
                    VK_TRY(vkBindImageMemory(dev_->device, halfImg_[f][i],
                                             halfMem_[f][i], 0));
                }
            }
        }

        VkDescriptorImageInfo di[kMaxFramesInFlight * 2]{};
        VkWriteDescriptorSet w[kMaxFramesInFlight * 2]{};
        std::uint32_t wn = 0;
        for (int f = 0; f < kMaxFramesInFlight; ++f) {
            for (int i = 0; i < 2; ++i) {
                VkImageViewCreateInfo vi{};
                vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                vi.image = halfImg_[f][i];
                vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
                vi.format = VK_FORMAT_R16G16B16A16_SFLOAT;
                vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                vi.subresourceRange.levelCount = 1;
                vi.subresourceRange.layerCount = 1;
                VK_TRY(vkCreateImageView(dev_->device, &vi, nullptr,
                                         &halfView_[f][i]));
                di[wn].sampler = halfSampler_;
                di[wn].imageView = halfView_[f][i];
                di[wn].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                w[wn].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                w[wn].dstSet = halfSets_[f];
                w[wn].dstBinding = static_cast<std::uint32_t>(i);
                w[wn].descriptorCount = 1;
                w[wn].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                w[wn].pImageInfo = &di[wn];
                ++wn;
            }
            VkImageView att[2] = {halfView_[f][0], halfView_[f][1]};
            VkFramebufferCreateInfo fi{};
            fi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            fi.renderPass = halfPass_;
            fi.attachmentCount = 2;
            fi.pAttachments = att;
            fi.width = he.width;
            fi.height = he.height;
            fi.layers = 1;
            VK_TRY(vkCreateFramebuffer(dev_->device, &fi, nullptr, &halfFb_[f]));
        }
        vkUpdateDescriptorSets(dev_->device, wn, w, 0, nullptr);
        return true;
    };
    if (!build()) {
        destroy_half_targets();
        return false;
    }
    halfExtent_ = he;
    std::fprintf(stderr, "[raymarch] half-light targets %ux%u\n", he.width,
                 he.height);
    return true;
}

void RaymarchPass::record_light(VkCommandBuffer cmd, std::uint32_t frameIndex,
                                const CubePush& push, VkDescriptorSet lightGridSet,
                                VkExtent2D fullExtent) {
    if (!ready() || halfPipeline_ == VK_NULL_HANDLE) return;
    if (fullExtent.width == 0 || fullExtent.height == 0) return;
    const VkExtent2D he{(fullExtent.width + 1u) / 2u, (fullExtent.height + 1u) / 2u};
    if (he.width != halfExtent_.width || he.height != halfExtent_.height) {
        if (halfExtent_.width != 0u || halfExtent_.height != 0u) {
            if (vkDeviceWaitIdle(dev_->device) != VK_SUCCESS) return;
            destroy_half_targets();
        }
        if (!create_half_targets(he)) {
            std::fprintf(stderr, "[raymarch] half-light targets FAILED\n");
            return;
        }
    }
    const std::uint32_t f =
        frameIndex % static_cast<std::uint32_t>(kMaxFramesInFlight);

    VkRenderPassBeginInfo rp{};
    rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rp.renderPass = halfPass_;
    rp.framebuffer = halfFb_[f];
    rp.renderArea.extent = he;
    vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
    if ((raster_skip_mask() & kSkipHalfLight) != 0u) {
        vkCmdEndRenderPass(cmd);
        return;
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, halfPipeline_);
    VkViewport vp{};
    vp.width = static_cast<float>(he.width);
    vp.height = static_cast<float>(he.height);
    vp.maxDepth = 1.0f;
    vkCmdSetViewport(cmd, 0, 1, &vp);
    VkRect2D sc{};
    sc.extent = he;
    vkCmdSetScissor(cmd, 0, 1, &sc);

    const VkDescriptorSet sets[2] = {voxelSet_, lightGridSet};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 2, sets, 0, nullptr);
    vkCmdPushConstants(cmd, layout_, kPushStages, 0,
                       sizeof(CubePush), &push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
}

void RaymarchPass::record(VkCommandBuffer cmd, std::uint32_t frameIndex,
                          const CubePush& push, VkDescriptorSet lightGridSet) {
    if (!ready()) return;
    const std::uint32_t f =
        frameIndex % static_cast<std::uint32_t>(kMaxFramesInFlight);
    if (halfExtent_.width == 0 || halfExtent_.height == 0 ||
        halfFb_[f] == VK_NULL_HANDLE)
        return;

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
    // порядок — как в раскладке: у текстурного шейдера фото третьим, половинный свет последним
    const VkDescriptorSet tex[4] = {voxelSet_, lightGridSet, texSet_, halfSets_[f]};
    const VkDescriptorSet bare[3] = {voxelSet_, lightGridSet, halfSets_[f]};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, textured_ ? 4u : 3u,
                            textured_ ? tex : bare, 0, nullptr);

    vkCmdPushConstants(cmd, layout_, kPushStages, 0,
                       sizeof(CubePush), &push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
}

void RaymarchPass::destroy() {
    if (!dev_) return;
    destroy_half_targets();
    if (dev_->device != VK_NULL_HANDLE) {
        if (halfPipeline_) vkDestroyPipeline(dev_->device, halfPipeline_, nullptr);
        if (halfPass_) vkDestroyRenderPass(dev_->device, halfPass_, nullptr);
        if (halfSampler_) vkDestroySampler(dev_->device, halfSampler_, nullptr);
        if (halfSetLayout_)
            vkDestroyDescriptorSetLayout(dev_->device, halfSetLayout_, nullptr);
        if (pipeline_) vkDestroyPipeline(dev_->device, pipeline_, nullptr);
        if (layout_) vkDestroyPipelineLayout(dev_->device, layout_, nullptr);
        if (descPool_) vkDestroyDescriptorPool(dev_->device, descPool_, nullptr);
    }
    for (int i = 0; i < kMaxFramesInFlight; ++i) {
        halfSets_[i] = VK_NULL_HANDLE;
    }
    halfPipeline_ = VK_NULL_HANDLE;
    halfPass_ = VK_NULL_HANDLE;
    halfSampler_ = VK_NULL_HANDLE;
    halfSetLayout_ = VK_NULL_HANDLE;
    pipeline_ = VK_NULL_HANDLE;
    layout_ = VK_NULL_HANDLE;
    descPool_ = VK_NULL_HANDLE;
    voxelSetLayout_ = VK_NULL_HANDLE;
    voxelSet_ = VK_NULL_HANDLE;
    lightGridSetLayout_ = VK_NULL_HANDLE;
    texSetLayout_ = VK_NULL_HANDLE;
    texSet_ = VK_NULL_HANDLE;
    textured_ = false;
    dev_ = nullptr;
}

}
