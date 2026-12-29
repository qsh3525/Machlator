// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "lsfg_chain.hpp"
#include "lsfg_dll.h"
#include "lsfg_shaders.hpp"

#include <algorithm>
#include <cstring>
#include <deque>
#include <vector>

namespace lsfg {
namespace {

namespace Shader = PerformanceShader;

constexpr uint32_t MIPMAP_TILE = 64;
constexpr uint32_t NETWORK_TILE = 8;
constexpr uint32_t BETA_OUTPUT_TILE = 32;
constexpr uint32_t GENERATE_TILE = 16;

constexpr size_t FIRST_DELTA_LEVEL = LSFG_LEVELS - LSFG_DELTA_LEVELS;
constexpr size_t GENERATION_WAVES = LSFG_LEVELS * Shader::GAMMA.size();
constexpr VkDeviceSize CONSTANTS_STRIDE = 256;
constexpr uint32_t TARGET_BINDING = 55;

struct LsfgConstants {
    float timestamp;
    uint32_t source_index;
    uint32_t advanced_color_kind;
    uint32_t hdr_support;
    float resolution_inv_scale;
    float ui_threshold;
};
static_assert(sizeof(LsfgConstants) == 24);

[[nodiscard]] constexpr VkDeviceSize ConstantsOffset(size_t slot, uint64_t frame_count) {
    return (slot * LSFG_SOURCE_PERIOD + (frame_count % LSFG_SOURCE_PERIOD)) * CONSTANTS_STRIDE;
}

[[nodiscard]] constexpr VkExtent2D Halve(VkExtent2D extent) {
    return VkExtent2D{(extent.width + 1u) >> 1, (extent.height + 1u) >> 1};
}

[[nodiscard]] constexpr VkExtent2D Shift(VkExtent2D extent, size_t shift) {
    return VkExtent2D{extent.width >> shift, extent.height >> shift};
}

[[nodiscard]] constexpr uint32_t GroupCount(uint32_t size, uint32_t tile) {
    return (size + tile - 1u) / tile;
}

void ComputeBarrier(VkCommandBuffer cmdbuf) {
    VkMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkd.CmdPipelineBarrier(cmdbuf, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                           1, &barrier, 0, nullptr, 0, nullptr);
}

[[nodiscard]] VkImageMemoryBarrier ImageBarrier(VkImage image, VkAccessFlags src_access,
                                                VkAccessFlags dst_access,
                                                VkImageLayout old_layout) {
    VkImageMemoryBarrier b{};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    b.srcAccessMask = src_access;
    b.dstAccessMask = dst_access;
    b.oldLayout = old_layout;
    b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    b.subresourceRange.baseMipLevel = 0;
    b.subresourceRange.levelCount = 1;
    b.subresourceRange.baseArrayLayer = 0;
    b.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
    return b;
}

class SetWriter {
public:
    explicit SetWriter(VkDescriptorSet set_) : set{set_} {}

    void Constants(VkBuffer buffer) {
        buffer_info = VkDescriptorBufferInfo{buffer, 0, sizeof(LsfgConstants)};
        Push(1).pBufferInfo = &buffer_info;
    }

    void Sampler(VkSampler sampler) {
        auto& infos = image_infos.emplace_back();
        infos.push_back(VkDescriptorImageInfo{sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED});
        Push(1).pImageInfo = infos.data();
    }

    template <typename Range>
    void Images(const Range& images) {
        auto& infos = image_infos.emplace_back();
        for (const LsfgImage& image : images) {
            infos.push_back(VkDescriptorImageInfo{VK_NULL_HANDLE, image.View(),
                                                  VK_IMAGE_LAYOUT_GENERAL});
        }
        Push(static_cast<uint32_t>(infos.size())).pImageInfo = infos.data();
    }

    void SingleImage(const LsfgImage& image) {
        auto& infos = image_infos.emplace_back();
        infos.push_back(VkDescriptorImageInfo{VK_NULL_HANDLE, image.View(),
                                              VK_IMAGE_LAYOUT_GENERAL});
        Push(1).pImageInfo = infos.data();
    }

    void Commit(const Device& device) {
        vkd.UpdateDescriptorSets(device.Handle(), static_cast<uint32_t>(writes.size()),
                                 writes.data(), 0, nullptr);
    }

private:
    VkWriteDescriptorSet& Push(uint32_t count) {
        const uint32_t binding = static_cast<uint32_t>(writes.size());
        VkWriteDescriptorSet w{};
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet = set;
        w.dstBinding = binding;
        w.dstArrayElement = 0;
        w.descriptorCount = count;
        w.descriptorType = LSFG_BINDINGS[binding].type;
        writes.push_back(w);
        return writes.back();
    }

    VkDescriptorSet set;
    VkDescriptorBufferInfo buffer_info{};
    std::deque<std::vector<VkDescriptorImageInfo>> image_infos;
    std::vector<VkWriteDescriptorSet> writes;
};

} // namespace

LsfgChain::LsfgChain(const Device& device, const LsfgShaders& shaders_, VkExtent2D extent,
                     float flow_scale)
    : shaders{shaders_}, resources{device, flow_scale}, owner{device.Handle()} {
    if (!shaders.IsValid()) return;
    if (!CreateImages(device, extent, flow_scale)) return;
    if (!CreateConstants(device, flow_scale)) return;
    if (!CreateSamplers(device)) return;
    if (!CreateSets(device)) return;
    valid = true;
}

LsfgChain::~LsfgChain() {
    settle.reset();
    if (owner != VK_NULL_HANDLE) {
        for (VkSampler s : samplers) {
            if (s != VK_NULL_HANDLE) vkd.DestroySampler(owner, s, nullptr);
        }
        if (descriptor_pool != VK_NULL_HANDLE) {
            vkd.DestroyDescriptorPool(owner, descriptor_pool, nullptr);
        }
    }
    samplers = {};
    descriptor_pool = VK_NULL_HANDLE;
}

bool LsfgChain::CreateImages(const Device& device, VkExtent2D extent, float flow_scale) {
    const auto make = [&](LsfgImage& dst, VkExtent2D size, VkFormat format, uint32_t layers,
                          bool written = true) -> bool {
        dst = LsfgImage(device, size, format, layers, written);
        return dst.Valid();
    };
    const VkExtent2D flow_extent{
        std::max(1u, static_cast<uint32_t>(static_cast<float>(extent.width) * flow_scale)),
        std::max(1u, static_cast<uint32_t>(static_cast<float>(extent.height) * flow_scale)),
    };

    // Binding 4 is strictly SAMPLED_IMAGE: omit STORAGE_BIT on frames so Mali can keep AFBC.
    if (!make(frames, extent, LSFG_DEFAULT_FORMAT, LSFG_FRAMES, /*written=*/false)) return false;
    if (!make(dummy_target, VkExtent2D{1, 1}, LSFG_DEFAULT_FORMAT, 0, /*written=*/true)) return false;

    for (size_t i = 0; i < LSFG_LEVELS; ++i) {
        if (!make(flow_mips[i], Shift(flow_extent, i), LSFG_FLOW_FORMAT, 0)) return false;
    }
    for (size_t i = 0; i < LSFG_LEVELS; ++i) {
        const VkExtent2D half = Halve(flow_mips[LSFG_LEVELS - 1 - i].Extent());
        const VkExtent2D quarter = Halve(half);
        if (!make(alpha_first[i], half, LSFG_DEFAULT_FORMAT, 1)) return false;
        if (!make(alpha_second[i], half, LSFG_DEFAULT_FORMAT, 1)) return false;
        if (!make(alpha_third[i], quarter, LSFG_DEFAULT_FORMAT, 2)) return false;
        if (!make(history[i], quarter, LSFG_DEFAULT_FORMAT, 2 * LSFG_HISTORY_SLOTS)) return false;
        if (!make(gamma_first[i], quarter, LSFG_DEFAULT_FORMAT, 3)) return false;
        if (!make(gamma_second[i], quarter, LSFG_DEFAULT_FORMAT, 2)) return false;
        if (!make(motion[i], quarter, LSFG_MOTION_FORMAT, 0)) return false;
    }

    const VkExtent2D beta_extent = history[LSFG_LEVELS - 1].Extent();
    if (!make(beta_first[0], beta_extent, LSFG_DEFAULT_FORMAT, 2)) return false;
    if (!make(beta_second[0], beta_extent, LSFG_DEFAULT_FORMAT, 2)) return false;
    for (size_t i = 0; i < LSFG_BETA_LEVELS; ++i) {
        if (!make(beta_output[i], Shift(beta_extent, i), LSFG_FLOW_FORMAT, 0)) return false;
    }
    for (size_t i = 0; i < LSFG_DELTA_LEVELS; ++i) {
        const VkExtent2D size = history[FIRST_DELTA_LEVEL + i].Extent();
        if (!make(delta_first[i], size, LSFG_DEFAULT_FORMAT, 3)) return false;
        if (!make(delta_second[i], size, LSFG_DEFAULT_FORMAT, 2)) return false;
        if (!make(delta_motion[i], size, LSFG_MOTION_FORMAT, 0)) return false;
        if (!make(detail_first[i], size, LSFG_DEFAULT_FORMAT, 1)) return false;
        if (!make(detail_second[i], size, LSFG_DEFAULT_FORMAT, 1)) return false;
        if (!make(delta_detail[i], size, LSFG_MOTION_FORMAT, 0)) return false;
    }
    return true;
}

bool LsfgChain::CreateConstants(const Device& device, float flow_scale) {
    constants = Buffer(device, ConstantsOffset(LSFG_GENERATION_SLOTS, 0));
    if (!constants.Valid() || !constants.Mapped()) return false;

    uint8_t* mapped = constants.Mapped();
    for (size_t count = 1; count <= LSFG_MAX_GENERATIONS; ++count) {
        for (size_t generation = 0; generation < count; ++generation) {
            for (uint32_t source = 0; source < LSFG_SOURCE_PERIOD; ++source) {
                const LsfgConstants values{
                    static_cast<float>(generation + 1) / static_cast<float>(count + 1),
                    source,
                    0u,
                    0u,
                    1.0f / flow_scale,
                    0.5f,
                };
                const size_t offset = ConstantsOffset(LsfgGenerationSlot(count, generation), source);
                std::memcpy(mapped + offset, &values, sizeof(values));
            }
        }
    }
    return true;
}

bool LsfgChain::CreateSamplers(const Device& device) {
    samplers[0] = CreateLsfgSampler(device, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
                                    VK_COMPARE_OP_NEVER, /*white_border=*/false);
    samplers[1] = CreateLsfgSampler(device, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
                                    VK_COMPARE_OP_NEVER, /*white_border=*/true);
    samplers[2] = CreateLsfgSampler(device, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                    VK_COMPARE_OP_NEVER, /*white_border=*/false);
    return samplers[0] != VK_NULL_HANDLE && samplers[1] != VK_NULL_HANDLE &&
           samplers[2] != VK_NULL_HANDLE;
}

bool LsfgChain::CreateSets(const Device& device) {
    uint32_t ubo_dyn = 0, sampler_cnt = 0, sampled_cnt = 0, storage_cnt = 0;
    for (const LsfgBinding& b : LSFG_BINDINGS) {
        switch (b.type) {
        case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC: ubo_dyn += b.count; break;
        case VK_DESCRIPTOR_TYPE_SAMPLER: sampler_cnt += b.count; break;
        case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE: sampled_cnt += b.count; break;
        case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE: storage_cnt += b.count; break;
        default: break;
        }
    }
    constexpr uint32_t kSets = static_cast<uint32_t>(LSFG_MAX_TARGETS);
    const uint32_t settle_sets = LsfgSettle::SETS_PER_SLOT * static_cast<uint32_t>(LSFG_GENERATION_SLOTS);
    descriptor_pool = CreateLsfgDescriptorPool(
        device, kSets + settle_sets,
        {
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, ubo_dyn * kSets},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, settle_sets},
            {VK_DESCRIPTOR_TYPE_SAMPLER, sampler_cnt * kSets + settle_sets},
            {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, sampled_cnt * kSets + settle_sets * 4u},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, storage_cnt * kSets + settle_sets},
        });
    if (descriptor_pool == VK_NULL_HANDLE) return false;

    const auto allocated = AllocateLsfgDescriptorSets(device, descriptor_pool, shaders.SetLayout(), kSets);
    if (allocated.size() != kSets) return false;

    for (size_t i = 0; i < LSFG_MAX_TARGETS; ++i) {
        descriptor_sets[i] = allocated[i];
        target_views[i] = dummy_target.View();

        SetWriter writer{descriptor_sets[i]};
        writer.Constants(constants.Handle());
        for (VkSampler s : samplers) writer.Sampler(s);
        writer.SingleImage(frames);
        writer.Images(flow_mips);
        writer.Images(flow_mips);
        writer.Images(alpha_first);
        writer.Images(alpha_first);
        writer.Images(alpha_second);
        writer.Images(alpha_second);
        writer.Images(alpha_third);
        writer.Images(alpha_third);
        writer.Images(history);
        writer.Images(history);
        writer.Images(beta_first);
        writer.Images(beta_first);
        writer.Images(beta_second);
        writer.Images(beta_second);
        writer.Images(beta_first);
        writer.Images(beta_first);
        writer.Images(beta_second);
        writer.Images(beta_second);
        writer.Images(beta_output);
        writer.Images(beta_output);
        writer.Images(gamma_first);
        writer.Images(gamma_first);
        writer.Images(gamma_second);
        writer.Images(gamma_second);
        writer.Images(gamma_first);
        writer.Images(gamma_first);
        writer.Images(gamma_second);
        writer.Images(gamma_second);
        writer.Images(motion);
        writer.Images(motion);
        writer.Images(delta_first);
        writer.Images(delta_first);
        writer.Images(delta_second);
        writer.Images(delta_second);
        writer.Images(delta_first);
        writer.Images(delta_first);
        writer.Images(delta_second);
        writer.Images(delta_second);
        writer.Images(delta_motion);
        writer.Images(delta_motion);
        writer.Images(detail_first);
        writer.Images(detail_first);
        writer.Images(detail_second);
        writer.Images(detail_second);
        writer.Images(detail_first);
        writer.Images(detail_first);
        writer.Images(detail_second);
        writer.Images(detail_second);
        writer.Images(delta_detail);
        writer.Images(delta_detail);
        writer.SingleImage(dummy_target);
        writer.Commit(device);
    }
    return true;
}

void LsfgChain::UseSettle(const Device& device, bool on) {
    settle_on = on;
    if (!valid || !on || settle_tried) return;
    settle_tried = true;
    // Finest levels are at the end of each array in LSFG 4 (flow_mips[0] corresponds to index LSFG_LEVELS - 1).
    settle = std::make_unique<LsfgSettle>(device, resources, descriptor_pool, frames,
                                          motion[LSFG_LEVELS - 1],
                                          delta_detail[LSFG_DELTA_LEVELS - 1]);
    if (!settle->Valid()) settle.reset();
}

void LsfgChain::SetTarget(const Device& device, size_t generation_count, size_t generation,
                          uint32_t target_index, VkImageView view) {
    if (!valid || target_index >= LSFG_MAX_TARGETS || view == VK_NULL_HANDLE) return;
    if (target_views[target_index] != view) {
        target_views[target_index] = view;
        const VkDescriptorImageInfo info{VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = descriptor_sets[target_index];
        write.dstBinding = TARGET_BINDING;
        write.dstArrayElement = 0;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        write.pImageInfo = &info;
        vkd.UpdateDescriptorSets(device.Handle(), 1, &write, 0, nullptr);
    }
    if (Settles()) {
        settle->SetTarget(device, LsfgGenerationSlot(generation_count, generation),
                          target_index, view);
    }
}

void LsfgChain::ForgetTargets() {
    for (auto& v : target_views) v = VK_NULL_HANDLE;
    if (settle) settle->ForgetTargets();
}

void LsfgChain::Prepare(VkCommandBuffer cmdbuf) {
    if (prepared) return;
    prepared = true;

    std::vector<VkImageMemoryBarrier> barriers;
    barriers.reserve(85);
    auto add = [&barriers](const LsfgImage& image) {
        barriers.push_back(ImageBarrier(image.Handle(), 0,
                                        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                                        VK_IMAGE_LAYOUT_UNDEFINED));
    };
    add(frames);
    add(dummy_target);
    for (const auto& img : flow_mips) add(img);
    for (const auto& img : alpha_first) add(img);
    for (const auto& img : alpha_second) add(img);
    for (const auto& img : alpha_third) add(img);
    for (const auto& img : history) add(img);
    for (const auto& img : beta_first) add(img);
    for (const auto& img : beta_second) add(img);
    for (const auto& img : beta_output) add(img);
    for (const auto& img : gamma_first) add(img);
    for (const auto& img : gamma_second) add(img);
    for (const auto& img : motion) add(img);
    for (const auto& img : delta_first) add(img);
    for (const auto& img : delta_second) add(img);
    for (const auto& img : delta_motion) add(img);
    for (const auto& img : detail_first) add(img);
    for (const auto& img : detail_second) add(img);
    for (const auto& img : delta_detail) add(img);

    vkd.CmdPipelineBarrier(cmdbuf, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                           0, nullptr, 0, nullptr,
                           static_cast<uint32_t>(barriers.size()), barriers.data());
    frames.SetLayout(VK_IMAGE_LAYOUT_GENERAL);
}

void LsfgChain::Bind(VkCommandBuffer cmdbuf, size_t set_index, size_t slot,
                     uint64_t frame_count) const {
    const uint32_t offset = static_cast<uint32_t>(ConstantsOffset(slot, frame_count));
    vkd.CmdBindDescriptorSets(cmdbuf, VK_PIPELINE_BIND_POINT_COMPUTE, shaders.Layout(),
                              0, 1, &descriptor_sets[set_index], 1, &offset);
}

void LsfgChain::Dispatch(VkCommandBuffer cmdbuf, uint32_t shader, size_t iteration,
                         VkExtent2D extent, uint32_t tile) const {
    vkd.CmdBindPipeline(cmdbuf, VK_PIPELINE_BIND_POINT_COMPUTE, shaders.Pipeline(shader));
    const LsfgPushConstants pc{iteration == 0 ? 1u : 0u, static_cast<uint32_t>(iteration)};
    vkd.CmdPushConstants(cmdbuf, shaders.Layout(), VK_SHADER_STAGE_COMPUTE_BIT,
                         0, sizeof(pc), &pc);
    vkd.CmdDispatch(cmdbuf, GroupCount(extent.width, tile), GroupCount(extent.height, tile), 1);
}

void LsfgChain::DispatchShared(VkCommandBuffer cmdbuf, uint64_t frame_count) {
    Bind(cmdbuf, 0, 0, frame_count);
    ComputeBarrier(cmdbuf);
    Dispatch(cmdbuf, Shader::MIPMAPS, 0, flow_mips[0].Extent(), MIPMAP_TILE);

    for (size_t stage = 0; stage < Shader::ALPHA.size(); ++stage) {
        ComputeBarrier(cmdbuf);
        const auto& outputs = stage < 2 ? alpha_first : history;
        for (size_t i = 0; i < LSFG_LEVELS; ++i) {
            Dispatch(cmdbuf, Shader::ALPHA[stage], i, outputs[i].Extent(), NETWORK_TILE);
        }
    }

    for (size_t stage = 0; stage < Shader::BETA.size(); ++stage) {
        ComputeBarrier(cmdbuf);
        const bool last = stage + 1 == Shader::BETA.size();
        Dispatch(cmdbuf, Shader::BETA[stage], 0, beta_first[0].Extent(),
                 last ? BETA_OUTPUT_TILE : NETWORK_TILE);
    }
}

void LsfgChain::DispatchGeneration(VkCommandBuffer cmdbuf, uint64_t frame_count,
                                   size_t generation_count, size_t generation,
                                   uint32_t target_index, VkImage target) {
    const size_t slot = LsfgGenerationSlot(generation_count, generation);
    Bind(cmdbuf, target_index, slot, frame_count);

    for (size_t wave = 0; wave < GENERATION_WAVES; ++wave) {
        const size_t level = wave / Shader::GAMMA.size();
        const size_t stage = wave % Shader::GAMMA.size();
        const VkExtent2D extent = history[level].Extent();

        ComputeBarrier(cmdbuf);
        Dispatch(cmdbuf, Shader::GAMMA[stage], level, extent, NETWORK_TILE);
        if (level >= FIRST_DELTA_LEVEL) {
            const size_t delta = level - FIRST_DELTA_LEVEL;
            Dispatch(cmdbuf, Shader::DELTA_MOTION[stage], delta, extent, NETWORK_TILE);
            Dispatch(cmdbuf, Shader::DELTA_DETAIL[stage], delta, extent, NETWORK_TILE);
        }
    }

    ComputeBarrier(cmdbuf);
    const VkImageMemoryBarrier target_in = ImageBarrier(
        target, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT,
        VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL);
    vkd.CmdPipelineBarrier(cmdbuf,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                               VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                           0, nullptr, 0, nullptr, 1, &target_in);
    Dispatch(cmdbuf, Shader::GENERATE, 0, frames.Extent(), GENERATE_TILE);

    if (Settles()) {
        const VkImageMemoryBarrier to_settle = ImageBarrier(
            target, VK_ACCESS_SHADER_WRITE_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL);
        vkd.CmdPipelineBarrier(cmdbuf, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                               0, nullptr, 0, nullptr, 1, &to_settle);
        settle->Dispatch(cmdbuf, frame_count, slot, target_index, target, frames.Extent());
    }

    const VkImageMemoryBarrier target_out = ImageBarrier(
        target, VK_ACCESS_SHADER_WRITE_BIT,
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL);
    vkd.CmdPipelineBarrier(cmdbuf, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                               VK_PIPELINE_STAGE_TRANSFER_BIT,
                           0, 0, nullptr, 0, nullptr, 1, &target_out);
}

} // namespace lsfg
