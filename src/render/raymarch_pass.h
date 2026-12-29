#pragma once

#include <vulkan/vulkan.h>

#include <cstdint>

#include "core/math.h"
#include "render/vk_buffer.h"
#include "render/vk_common.h"

namespace giga::gpu {

struct VulkanDevice;
struct CubePush;
class MaterialTextures;
class VoxelMirror;

class RaymarchPass {
public:
    // `mirror` must outlive this pass (it lends its descriptor set);
    // `materials` lends its texture arrays + masks, which are boot-time state.
    bool init(VulkanDevice& dev, VkRenderPass renderPass, const char* shaderDir,
              const VoxelMirror& mirror, const MaterialTextures& materials,
              VkDescriptorSetLayout lightGridSetLayout);
    void destroy();
    bool ready() const { return pipeline_ != VK_NULL_HANDLE; }

    void record_light(VkCommandBuffer cmd, std::uint32_t frameIndex, const CubePush& push,
                      VkDescriptorSet lightGridSet, VkExtent2D fullExtent);

    void record(VkCommandBuffer cmd, std::uint32_t frameIndex,
                const CubePush& push, VkDescriptorSet lightGridSet);

private:
    bool create_descriptors();
    bool create_pipeline(VkRenderPass renderPass, const char* shaderDir);
    bool create_half_pass();
    bool create_half_targets(VkExtent2D halfExtent);
    void destroy_half_targets();

    VulkanDevice* dev_ = nullptr;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;

    // чужие: зеркало мира
    VkDescriptorSetLayout voxelSetLayout_ = VK_NULL_HANDLE;
    VkDescriptorSet voxelSet_ = VK_NULL_HANDLE;
    VkDescriptorPool descPool_ = VK_NULL_HANDLE;

    VkDescriptorSetLayout lightGridSetLayout_ = VK_NULL_HANDLE;
    // borrowed, not owned
    VkDescriptorSetLayout texSetLayout_ = VK_NULL_HANDLE;
    // borrowed, not owned
    VkDescriptorSet texSet_ = VK_NULL_HANDLE;
    bool textured_ = false;

    VkRenderPass halfPass_ = VK_NULL_HANDLE;
    VkPipeline halfPipeline_ = VK_NULL_HANDLE;
    VkSampler halfSampler_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout halfSetLayout_ = VK_NULL_HANDLE;
    VkDescriptorSet halfSets_[kMaxFramesInFlight] = {};
    VkImage halfImg_[kMaxFramesInFlight][2] = {};
    VkDeviceMemory halfPoolMem_ = VK_NULL_HANDLE;
    VkDeviceSize halfPoolBytes_ = 0;
    VkDeviceMemory halfMem_[kMaxFramesInFlight][2] = {};
    VkDeviceSize halfMemBytes_[kMaxFramesInFlight][2] = {};
    VkImageView halfView_[kMaxFramesInFlight][2] = {};
    VkFramebuffer halfFb_[kMaxFramesInFlight] = {};
    VkExtent2D halfExtent_{0, 0};
};

}
