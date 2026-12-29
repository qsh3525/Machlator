// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later
//
// SPDX-FileCopyrightText: Copyright 2025 lsfg-vk
// SPDX-License-Identifier: GPL-3.0-or-later

#include "lsfg_common.hpp"

#include <algorithm>
#include <cstring>
#include <utility>

namespace lsfg {
namespace {

struct LegacySettleConstants {
    std::array<uint32_t, 2> input_offset;
    uint32_t first_iter;
    uint32_t first_iter_s;
    uint32_t advanced_color_kind;
    uint32_t hdr_support;
    float resolution_inv_scale;
    float timestamp;
    float ui_threshold;
    std::array<uint32_t, 3> padding;
};
static_assert(sizeof(LegacySettleConstants) == 48);

VkImageView CreateImageView(VkDevice device, VkImage image, VkFormat format,
                            VkImageViewType type, uint32_t base_layer, uint32_t layer_count) {
    VkImageViewCreateInfo view_ci{};
    view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_ci.image = image;
    view_ci.viewType = type;
    view_ci.format = format;
    view_ci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view_ci.subresourceRange.baseMipLevel = 0;
    view_ci.subresourceRange.levelCount = 1;
    view_ci.subresourceRange.baseArrayLayer = base_layer;
    view_ci.subresourceRange.layerCount = layer_count;
    VkImageView view = VK_NULL_HANDLE;
    if (vkd.CreateImageView(device, &view_ci, nullptr, &view) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return view;
}

} // namespace

Device::Device(VkDevice device_, VkPhysicalDevice physical_device_)
    : device{device_}, physical_device{physical_device_} {
    vkd.GetPhysicalDeviceMemoryProperties(physical_device, &memory_properties);
}

uint32_t Device::FindMemoryType(uint32_t bits, VkMemoryPropertyFlags properties) const {
    for (uint32_t i = 0; i < memory_properties.memoryTypeCount; ++i) {
        if ((bits & (1u << i)) == 0) continue;
        if ((memory_properties.memoryTypes[i].propertyFlags & properties) == properties) return i;
    }
    return UINT32_MAX;
}

Buffer::Buffer(const Device& device_, VkDeviceSize size)
    : device{device_.Handle()}, size_{size} {
    VkBufferCreateInfo buffer_ci{};
    buffer_ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    buffer_ci.size = size;
    buffer_ci.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    buffer_ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkd.CreateBuffer(device, &buffer_ci, nullptr, &buffer) != VK_SUCCESS) {
        buffer = VK_NULL_HANDLE;
        return;
    }

    VkMemoryRequirements req{};
    vkd.GetBufferMemoryRequirements(device, buffer, &req);

    VkMemoryAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = device_.FindMemoryType(
        req.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (alloc.memoryTypeIndex == UINT32_MAX ||
        vkd.AllocateMemory(device, &alloc, nullptr, &memory) != VK_SUCCESS) {
        Release();
        return;
    }

    if (vkd.BindBufferMemory(device, buffer, memory, 0) != VK_SUCCESS ||
        vkd.MapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
        mapped = nullptr;
        Release();
    }
}

Buffer::~Buffer() { Release(); }

Buffer::Buffer(Buffer&& other) noexcept
    : device{other.device}, buffer{other.buffer}, memory{other.memory},
      mapped{other.mapped}, size_{other.size_} {
    other.device = VK_NULL_HANDLE;
    other.buffer = VK_NULL_HANDLE;
    other.memory = VK_NULL_HANDLE;
    other.mapped = nullptr;
    other.size_ = 0;
}

Buffer& Buffer::operator=(Buffer&& other) noexcept {
    if (this != &other) {
        Release();
        device = other.device;
        buffer = other.buffer;
        memory = other.memory;
        mapped = other.mapped;
        size_ = other.size_;
        other.device = VK_NULL_HANDLE;
        other.buffer = VK_NULL_HANDLE;
        other.memory = VK_NULL_HANDLE;
        other.mapped = nullptr;
        other.size_ = 0;
    }
    return *this;
}

void Buffer::Upload(const void* data, size_t bytes) {
    if (mapped && data && bytes <= size_) {
        std::memcpy(mapped, data, bytes);
    }
}

void Buffer::Release() {
    if (device == VK_NULL_HANDLE) return;
    if (mapped) {
        vkd.UnmapMemory(device, memory);
        mapped = nullptr;
    }
    if (buffer) vkd.DestroyBuffer(device, buffer, nullptr);
    if (memory) vkd.FreeMemory(device, memory, nullptr);
    buffer = VK_NULL_HANDLE;
    memory = VK_NULL_HANDLE;
    size_ = 0;
}

LsfgImage::LsfgImage(const Device& device_, VkExtent2D extent_, VkFormat format_,
                     uint32_t layers_, bool written)
    : device{device_.Handle()},
      extent{std::max(1u, extent_.width), std::max(1u, extent_.height)},
      format{format_},
      layers{std::max(1u, layers_)} {
    const bool arrayed = layers_ != 0;

    VkImageCreateInfo image_ci{};
    image_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    image_ci.imageType = VK_IMAGE_TYPE_2D;
    image_ci.format = format;
    image_ci.extent = {extent.width, extent.height, 1};
    image_ci.mipLevels = 1;
    image_ci.arrayLayers = layers;
    image_ci.samples = VK_SAMPLE_COUNT_1_BIT;
    image_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_ci.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                     VK_IMAGE_USAGE_SAMPLED_BIT | (written ? VK_IMAGE_USAGE_STORAGE_BIT : 0u);
    image_ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image_ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkd.CreateImage(device, &image_ci, nullptr, &image) != VK_SUCCESS) {
        image = VK_NULL_HANDLE;
        return;
    }

    VkMemoryRequirements req{};
    vkd.GetImageMemoryRequirements(device, image, &req);

    VkMemoryAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex =
        device_.FindMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (alloc.memoryTypeIndex == UINT32_MAX ||
        vkd.AllocateMemory(device, &alloc, nullptr, &memory) != VK_SUCCESS) {
        Release();
        return;
    }
    if (vkd.BindImageMemory(device, image, memory, 0) != VK_SUCCESS) {
        Release();
        return;
    }

    view = CreateImageView(device, image, format,
                           arrayed ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D,
                           0, layers);
    if (view == VK_NULL_HANDLE) {
        Release();
        return;
    }

    layer_views.reserve(layers);
    for (uint32_t layer = 0; layer < layers; ++layer) {
        VkImageView lv = CreateImageView(device, image, format, VK_IMAGE_VIEW_TYPE_2D, layer, 1);
        if (lv == VK_NULL_HANDLE) {
            Release();
            return;
        }
        layer_views.push_back(lv);
    }
}

LsfgImage::~LsfgImage() { Release(); }

LsfgImage::LsfgImage(LsfgImage&& other) noexcept
    : device{other.device}, image{other.image}, view{other.view},
      layer_views{std::move(other.layer_views)}, memory{other.memory},
      extent{other.extent}, format{other.format}, layers{other.layers}, layout{other.layout} {
    other.device = VK_NULL_HANDLE;
    other.image = VK_NULL_HANDLE;
    other.view = VK_NULL_HANDLE;
    other.memory = VK_NULL_HANDLE;
    other.layers = 0;
}

LsfgImage& LsfgImage::operator=(LsfgImage&& other) noexcept {
    if (this != &other) {
        Release();
        device = other.device;
        image = other.image;
        view = other.view;
        layer_views = std::move(other.layer_views);
        memory = other.memory;
        extent = other.extent;
        format = other.format;
        layers = other.layers;
        layout = other.layout;
        other.device = VK_NULL_HANDLE;
        other.image = VK_NULL_HANDLE;
        other.view = VK_NULL_HANDLE;
        other.memory = VK_NULL_HANDLE;
        other.layers = 0;
    }
    return *this;
}

void LsfgImage::Release() {
    if (device == VK_NULL_HANDLE) return;
    for (VkImageView lv : layer_views) {
        if (lv) vkd.DestroyImageView(device, lv, nullptr);
    }
    layer_views.clear();
    if (view) vkd.DestroyImageView(device, view, nullptr);
    if (image) vkd.DestroyImage(device, image, nullptr);
    if (memory) vkd.FreeMemory(device, memory, nullptr);
    view = VK_NULL_HANDLE;
    image = VK_NULL_HANDLE;
    memory = VK_NULL_HANDLE;
}

LsfgResources::~LsfgResources() {
    if (!device) return;
    for (auto& [key, sampler] : samplers) {
        vkd.DestroySampler(device->Handle(), sampler, nullptr);
    }
    samplers.clear();
}

VkSampler LsfgResources::GetSampler(VkSamplerAddressMode address_mode, VkCompareOp compare_op,
                                    bool white_border) {
    const uint64_t key = static_cast<uint64_t>(address_mode) |
                         (static_cast<uint64_t>(compare_op) << 8) |
                         (static_cast<uint64_t>(white_border) << 16);
    const auto it = samplers.find(key);
    if (it != samplers.end()) return it->second;

    VkSampler sampler = CreateLsfgSampler(*device, address_mode, compare_op, white_border);
    if (sampler != VK_NULL_HANDLE) samplers.emplace(key, sampler);
    return sampler;
}

VkDeviceSize LsfgResources::SettleBufferSize() {
    return sizeof(LegacySettleConstants);
}

VkBuffer LsfgResources::GetSettleBuffer(float timestamp) {
    uint32_t bits = 0;
    std::memcpy(&bits, &timestamp, sizeof(bits));
    const auto it = buffers.find(bits);
    if (it != buffers.end()) return it->second.Handle();

    Buffer buffer(*device, sizeof(LegacySettleConstants));
    if (!buffer.Valid()) return VK_NULL_HANDLE;
    LegacySettleConstants c{};
    c.resolution_inv_scale = 1.0f / flow_scale;
    c.timestamp = timestamp;
    c.ui_threshold = 0.5f;
    buffer.Upload(&c, sizeof(c));
    const auto [entry, inserted] = buffers.emplace(bits, std::move(buffer));
    return entry->second.Handle();
}

LsfgDescriptorWriter& LsfgDescriptorWriter::PushImage(VkDescriptorType type, VkSampler sampler,
                                                      VkImageView view) {
    VkDescriptorImageInfo info{};
    info.sampler = sampler;
    info.imageView = view;
    info.imageLayout = view == VK_NULL_HANDLE ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL;
    image_infos.push_back(info);

    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = set;
    write.dstBinding = binding++;
    write.descriptorCount = 1;
    write.descriptorType = type;
    write.pImageInfo = &image_infos.back();
    writes.push_back(write);
    return *this;
}

LsfgDescriptorWriter& LsfgDescriptorWriter::AddSampler(VkSampler sampler) {
    return PushImage(VK_DESCRIPTOR_TYPE_SAMPLER, sampler, VK_NULL_HANDLE);
}

LsfgDescriptorWriter& LsfgDescriptorWriter::AddSampledView(VkImageView view) {
    return PushImage(VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_NULL_HANDLE, view);
}

LsfgDescriptorWriter& LsfgDescriptorWriter::AddSampledImage(const LsfgImage& image) {
    return PushImage(VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_NULL_HANDLE, image.View());
}

LsfgDescriptorWriter& LsfgDescriptorWriter::AddStorageImage(const LsfgImage& image) {
    return PushImage(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_NULL_HANDLE, image.View());
}

LsfgDescriptorWriter& LsfgDescriptorWriter::AddStorageView(VkImageView view) {
    return PushImage(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_NULL_HANDLE, view);
}

LsfgDescriptorWriter& LsfgDescriptorWriter::AddUniformBuffer(VkBuffer buffer, VkDeviceSize size) {
    VkDescriptorBufferInfo info{};
    info.buffer = buffer;
    info.offset = 0;
    info.range = size;
    buffer_infos.push_back(info);

    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = set;
    write.dstBinding = binding++;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    write.pBufferInfo = &buffer_infos.back();
    writes.push_back(write);
    return *this;
}

void LsfgDescriptorWriter::Build(const Device& device) {
    if (writes.empty()) return;
    vkd.UpdateDescriptorSets(device.Handle(), static_cast<uint32_t>(writes.size()),
                             writes.data(), 0, nullptr);
    writes.clear();
}

LsfgPass::LsfgPass(const Device& device_, const uint32_t* spirv, size_t bytes, LsfgBindings bindings)
    : device{device_.Handle()} {
    std::vector<VkDescriptorSetLayoutBinding> layout_bindings;
    uint32_t index = 0;
    for (const auto& [count, type] : bindings) {
        for (uint32_t i = 0; i < count; ++i) {
            VkDescriptorSetLayoutBinding entry{};
            entry.binding = index++;
            entry.descriptorType = type;
            entry.descriptorCount = 1;
            entry.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
            layout_bindings.push_back(entry);
        }
    }

    VkDescriptorSetLayoutCreateInfo layout_ci{};
    layout_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layout_ci.bindingCount = static_cast<uint32_t>(layout_bindings.size());
    layout_ci.pBindings = layout_bindings.data();
    if (vkd.CreateDescriptorSetLayout(device, &layout_ci, nullptr, &descriptor_set_layout) != VK_SUCCESS) {
        Release();
        return;
    }

    VkPipelineLayoutCreateInfo pl_ci{};
    pl_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pl_ci.setLayoutCount = 1;
    pl_ci.pSetLayouts = &descriptor_set_layout;
    if (vkd.CreatePipelineLayout(device, &pl_ci, nullptr, &pipeline_layout) != VK_SUCCESS) {
        Release();
        return;
    }

    VkShaderModuleCreateInfo sm_ci{};
    sm_ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    sm_ci.codeSize = bytes;
    sm_ci.pCode = spirv;
    VkShaderModule mod = VK_NULL_HANDLE;
    if (vkd.CreateShaderModule(device, &sm_ci, nullptr, &mod) != VK_SUCCESS) {
        Release();
        return;
    }

    VkComputePipelineCreateInfo cp_ci{};
    cp_ci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cp_ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cp_ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cp_ci.stage.module = mod;
    cp_ci.stage.pName = "main";
    cp_ci.layout = pipeline_layout;
    const VkResult res = vkd.CreateComputePipelines(device, VK_NULL_HANDLE, 1, &cp_ci, nullptr, &pipeline);
    vkd.DestroyShaderModule(device, mod, nullptr);
    if (res != VK_SUCCESS) {
        pipeline = VK_NULL_HANDLE;
        Release();
    }
}

LsfgPass::~LsfgPass() { Release(); }

LsfgPass::LsfgPass(LsfgPass&& other) noexcept
    : device{other.device}, descriptor_set_layout{other.descriptor_set_layout},
      pipeline_layout{other.pipeline_layout}, pipeline{other.pipeline} {
    other.device = VK_NULL_HANDLE;
    other.descriptor_set_layout = VK_NULL_HANDLE;
    other.pipeline_layout = VK_NULL_HANDLE;
    other.pipeline = VK_NULL_HANDLE;
}

LsfgPass& LsfgPass::operator=(LsfgPass&& other) noexcept {
    if (this != &other) {
        Release();
        device = other.device;
        descriptor_set_layout = other.descriptor_set_layout;
        pipeline_layout = other.pipeline_layout;
        pipeline = other.pipeline;
        other.device = VK_NULL_HANDLE;
        other.descriptor_set_layout = VK_NULL_HANDLE;
        other.pipeline_layout = VK_NULL_HANDLE;
        other.pipeline = VK_NULL_HANDLE;
    }
    return *this;
}

void LsfgPass::Release() {
    if (device == VK_NULL_HANDLE) return;
    if (pipeline) vkd.DestroyPipeline(device, pipeline, nullptr);
    if (pipeline_layout) vkd.DestroyPipelineLayout(device, pipeline_layout, nullptr);
    if (descriptor_set_layout) vkd.DestroyDescriptorSetLayout(device, descriptor_set_layout, nullptr);
    pipeline = VK_NULL_HANDLE;
    pipeline_layout = VK_NULL_HANDLE;
    descriptor_set_layout = VK_NULL_HANDLE;
}

void LsfgPass::Dispatch(VkCommandBuffer cmdbuf, VkDescriptorSet set, uint32_t groups_x,
                        uint32_t groups_y) const {
    vkd.CmdBindPipeline(cmdbuf, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkd.CmdBindDescriptorSets(cmdbuf, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout,
                              0, 1, &set, 0, nullptr);
    vkd.CmdDispatch(cmdbuf, groups_x, groups_y, 1);
}

VkDescriptorPool CreateLsfgDescriptorPool(const Device& device, uint32_t max_sets,
                                          std::initializer_list<VkDescriptorPoolSize> pool_sizes) {
    std::vector<VkDescriptorPoolSize> sizes(pool_sizes);
    VkDescriptorPoolCreateInfo pool_ci{};
    pool_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_ci.maxSets = max_sets;
    pool_ci.poolSizeCount = static_cast<uint32_t>(sizes.size());
    pool_ci.pPoolSizes = sizes.data();

    VkDescriptorPool pool = VK_NULL_HANDLE;
    if (vkd.CreateDescriptorPool(device.Handle(), &pool_ci, nullptr, &pool) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return pool;
}

std::vector<VkDescriptorSet> AllocateLsfgDescriptorSets(const Device& device,
                                                        VkDescriptorPool pool,
                                                        VkDescriptorSetLayout layout,
                                                        uint32_t count) {
    if (pool == VK_NULL_HANDLE || layout == VK_NULL_HANDLE || count == 0) return {};
    const std::vector<VkDescriptorSetLayout> layouts(count, layout);
    VkDescriptorSetAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    ai.descriptorPool = pool;
    ai.descriptorSetCount = count;
    ai.pSetLayouts = layouts.data();

    std::vector<VkDescriptorSet> sets(count, VK_NULL_HANDLE);
    if (vkd.AllocateDescriptorSets(device.Handle(), &ai, sets.data()) != VK_SUCCESS) {
        return {};
    }
    return sets;
}

VkSampler CreateLsfgSampler(const Device& device, VkSamplerAddressMode address_mode,
                            VkCompareOp compare_op, bool white_border) {
    VkSamplerCreateInfo sampler_ci{};
    sampler_ci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sampler_ci.magFilter = VK_FILTER_LINEAR;
    sampler_ci.minFilter = VK_FILTER_LINEAR;
    sampler_ci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler_ci.addressModeU = address_mode;
    sampler_ci.addressModeV = address_mode;
    sampler_ci.addressModeW = address_mode;
    sampler_ci.anisotropyEnable = VK_FALSE;
    sampler_ci.maxAnisotropy = 0.0f;
    sampler_ci.compareEnable = VK_FALSE;
    sampler_ci.compareOp = compare_op;
    sampler_ci.minLod = 0.0f;
    sampler_ci.maxLod = VK_LOD_CLAMP_NONE;
    sampler_ci.borderColor = white_border ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE
                                          : VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    sampler_ci.unnormalizedCoordinates = VK_FALSE;

    VkSampler sampler = VK_NULL_HANDLE;
    if (vkd.CreateSampler(device.Handle(), &sampler_ci, nullptr, &sampler) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return sampler;
}

} // namespace lsfg
