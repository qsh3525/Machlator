// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later
//
// SPDX-FileCopyrightText: Copyright 2025 lsfg-vk
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Adapted for Machlator from Eden's refactored LSFG 4 implementation
// (Camille LaVey / Eden Emulator Project, upstream lsfg-vk).

#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <initializer_list>
#include <map>
#include <utility>
#include <vector>

#include "lsfg_vkd.h"

namespace lsfg {

constexpr VkFormat LSFG_DEFAULT_FORMAT = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkFormat LSFG_FLOW_FORMAT = VK_FORMAT_R8_UNORM;
constexpr VkFormat LSFG_MOTION_FORMAT = VK_FORMAT_R16G16B16A16_SFLOAT;

constexpr size_t LSFG_FRAMES = 2;
constexpr size_t LSFG_HISTORY_SLOTS = 3;
constexpr size_t LSFG_SOURCE_PERIOD = LSFG_FRAMES * LSFG_HISTORY_SLOTS;
constexpr size_t LSFG_LEVELS = 7;
constexpr size_t LSFG_BETA_LEVELS = 6;
constexpr size_t LSFG_DELTA_LEVELS = 3;
constexpr size_t LSFG_MAX_TARGETS = 7;
constexpr size_t LSFG_MAX_GENERATIONS = 3;

constexpr size_t LSFG_GENERATION_SLOTS = LSFG_MAX_GENERATIONS * (LSFG_MAX_GENERATIONS + 1) / 2;

[[nodiscard]] constexpr size_t LsfgGenerationSlot(size_t generation_count, size_t generation) {
    return (generation_count - 1) * generation_count / 2 + generation;
}

[[nodiscard]] constexpr float LsfgTimestamp(size_t generation, size_t generation_count) {
    return static_cast<float>(generation + 1) / static_cast<float>(generation_count + 1);
}

[[nodiscard]] constexpr size_t LsfgSlotCount(size_t slot) {
    size_t count = 1;
    while (LsfgGenerationSlot(count + 1, 0) <= slot) {
        ++count;
    }
    return count;
}

[[nodiscard]] constexpr float LsfgSlotTimestamp(size_t slot) {
    const size_t count = LsfgSlotCount(slot);
    return LsfgTimestamp(slot - LsfgGenerationSlot(count, 0), count);
}

class Device {
public:
    Device() = default;
    Device(VkDevice device_, VkPhysicalDevice physical_device_);

    [[nodiscard]] VkDevice Handle() const { return device; }
    [[nodiscard]] uint32_t FindMemoryType(uint32_t bits, VkMemoryPropertyFlags properties) const;

private:
    VkDevice device{VK_NULL_HANDLE};
    VkPhysicalDevice physical_device{VK_NULL_HANDLE};
    VkPhysicalDeviceMemoryProperties memory_properties{};
};

class Buffer {
public:
    Buffer() = default;
    Buffer(const Device& device, VkDeviceSize size);
    ~Buffer();

    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    Buffer(Buffer&& other) noexcept;
    Buffer& operator=(Buffer&& other) noexcept;

    [[nodiscard]] VkBuffer Handle() const { return buffer; }
    [[nodiscard]] bool Valid() const { return buffer != VK_NULL_HANDLE; }
    [[nodiscard]] uint8_t* Mapped() { return static_cast<uint8_t*>(mapped); }
    [[nodiscard]] const uint8_t* Mapped() const { return static_cast<const uint8_t*>(mapped); }
    [[nodiscard]] VkDeviceSize Size() const { return size_; }

    void Upload(const void* data, size_t bytes);

private:
    void Release();

    VkDevice device{VK_NULL_HANDLE};
    VkBuffer buffer{VK_NULL_HANDLE};
    VkDeviceMemory memory{VK_NULL_HANDLE};
    void* mapped{nullptr};
    VkDeviceSize size_{0};
};

// Image with optional array layers. When layers_ == 0, a single 2D image and 2D view
// are created. When layers_ > 0, the main View() is VK_IMAGE_VIEW_TYPE_2D_ARRAY and
// LayerView(layer) returns a 2D view of that single array layer.
// written = false omits VK_IMAGE_USAGE_STORAGE_BIT (allows Mali AFBC compression on inputs).
class LsfgImage {
public:
    LsfgImage() = default;
    LsfgImage(const Device& device, VkExtent2D extent, VkFormat format = LSFG_DEFAULT_FORMAT,
              uint32_t layers_ = 0, bool written = true);
    ~LsfgImage();

    LsfgImage(const LsfgImage&) = delete;
    LsfgImage& operator=(const LsfgImage&) = delete;
    LsfgImage(LsfgImage&& other) noexcept;
    LsfgImage& operator=(LsfgImage&& other) noexcept;

    [[nodiscard]] VkImage Handle() const { return image; }
    [[nodiscard]] VkImageView View() const { return view; }
    [[nodiscard]] VkImageView LayerView(size_t layer) const {
        return layer < layer_views.size() ? layer_views[layer] : VK_NULL_HANDLE;
    }
    [[nodiscard]] uint32_t Layers() const { return layers; }
    [[nodiscard]] VkExtent2D Extent() const { return extent; }
    [[nodiscard]] VkFormat Format() const { return format; }
    [[nodiscard]] VkImageLayout Layout() const { return layout; }
    [[nodiscard]] bool Valid() const { return image != VK_NULL_HANDLE; }
    void SetLayout(VkImageLayout new_layout) { layout = new_layout; }

private:
    void Release();

    VkDevice device{VK_NULL_HANDLE};
    VkImage image{VK_NULL_HANDLE};
    VkImageView view{VK_NULL_HANDLE};
    std::vector<VkImageView> layer_views;
    VkDeviceMemory memory{VK_NULL_HANDLE};
    VkExtent2D extent{};
    VkFormat format{VK_FORMAT_UNDEFINED};
    uint32_t layers{1};
    VkImageLayout layout{VK_IMAGE_LAYOUT_UNDEFINED};
};

// Legacy 48-byte UBO cache + samplers, kept for LsfgSettle's precompiled SPIR-V passes.
class LsfgResources {
public:
    LsfgResources() = default;
    LsfgResources(const Device& device_, float flow_scale_)
        : device{&device_}, flow_scale{flow_scale_} {}
    ~LsfgResources();

    LsfgResources(const LsfgResources&) = delete;
    LsfgResources& operator=(const LsfgResources&) = delete;

    [[nodiscard]] VkSampler GetSampler(
        VkSamplerAddressMode address_mode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
        VkCompareOp compare_op = VK_COMPARE_OP_NEVER, bool white_border = false);

    [[nodiscard]] VkBuffer GetSettleBuffer(float timestamp);
    [[nodiscard]] static VkDeviceSize SettleBufferSize();

private:
    const Device* device{};
    float flow_scale{1.0f};
    std::map<uint64_t, VkSampler> samplers;
    std::map<uint64_t, Buffer> buffers;
};

// Helper for precompiled single-descriptor-per-binding passes (LsfgSettle).
class LsfgDescriptorWriter {
public:
    explicit LsfgDescriptorWriter(VkDescriptorSet set_) : set{set_} {}

    LsfgDescriptorWriter& AddSampler(VkSampler sampler);
    LsfgDescriptorWriter& AddSampledView(VkImageView view);
    LsfgDescriptorWriter& AddSampledImage(const LsfgImage& image);
    LsfgDescriptorWriter& AddStorageImage(const LsfgImage& image);
    LsfgDescriptorWriter& AddStorageView(VkImageView view);
    LsfgDescriptorWriter& AddUniformBuffer(VkBuffer buffer, VkDeviceSize size);
    void Build(const Device& device);

private:
    LsfgDescriptorWriter& PushImage(VkDescriptorType type, VkSampler sampler, VkImageView view);

    VkDescriptorSet set;
    uint32_t binding{};
    std::deque<VkDescriptorImageInfo> image_infos;
    std::deque<VkDescriptorBufferInfo> buffer_infos;
    std::vector<VkWriteDescriptorSet> writes;
};

using LsfgBindings = std::initializer_list<std::pair<uint32_t, VkDescriptorType>>;

// Compute pass built from raw SPIR-V words (used by LsfgSettle).
class LsfgPass {
public:
    LsfgPass() = default;
    LsfgPass(const Device& device, const uint32_t* spirv, size_t bytes, LsfgBindings bindings);
    ~LsfgPass();

    LsfgPass(const LsfgPass&) = delete;
    LsfgPass& operator=(const LsfgPass&) = delete;
    LsfgPass(LsfgPass&& other) noexcept;
    LsfgPass& operator=(LsfgPass&& other) noexcept;

    [[nodiscard]] VkDescriptorSetLayout SetLayout() const { return descriptor_set_layout; }
    [[nodiscard]] bool Valid() const { return pipeline != VK_NULL_HANDLE; }
    void Dispatch(VkCommandBuffer cmdbuf, VkDescriptorSet set, uint32_t groups_x,
                  uint32_t groups_y) const;

private:
    void Release();

    VkDevice device{VK_NULL_HANDLE};
    VkDescriptorSetLayout descriptor_set_layout{VK_NULL_HANDLE};
    VkPipelineLayout pipeline_layout{VK_NULL_HANDLE};
    VkPipeline pipeline{VK_NULL_HANDLE};
};

[[nodiscard]] VkDescriptorPool CreateLsfgDescriptorPool(
    const Device& device, uint32_t max_sets,
    std::initializer_list<VkDescriptorPoolSize> pool_sizes);

[[nodiscard]] std::vector<VkDescriptorSet> AllocateLsfgDescriptorSets(
    const Device& device, VkDescriptorPool pool, VkDescriptorSetLayout layout, uint32_t count);

[[nodiscard]] VkSampler CreateLsfgSampler(const Device& device, VkSamplerAddressMode address_mode,
                                          VkCompareOp compare_op, bool white_border);

} // namespace lsfg
