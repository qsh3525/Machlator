// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <cstdint>
#include <memory>

#include "lsfg_common.hpp"
#include "lsfg_settle.hpp"

namespace lsfg {

class LsfgShaders;

struct LsfgBinding {
    VkDescriptorType type;
    uint32_t count;
};

constexpr std::array<LsfgBinding, 56> LSFG_BINDINGS{{
    {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1},
    {VK_DESCRIPTOR_TYPE_SAMPLER, 1},
    {VK_DESCRIPTOR_TYPE_SAMPLER, 1},
    {VK_DESCRIPTOR_TYPE_SAMPLER, 1},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, LSFG_LEVELS},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, LSFG_LEVELS},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, LSFG_LEVELS},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, LSFG_LEVELS},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, LSFG_LEVELS},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, LSFG_LEVELS},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, LSFG_LEVELS},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, LSFG_LEVELS},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, LSFG_LEVELS},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, LSFG_LEVELS},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, LSFG_BETA_LEVELS},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, LSFG_BETA_LEVELS},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, LSFG_LEVELS},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, LSFG_LEVELS},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, LSFG_LEVELS},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, LSFG_LEVELS},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, LSFG_LEVELS},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, LSFG_LEVELS},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, LSFG_LEVELS},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, LSFG_LEVELS},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, LSFG_LEVELS},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, LSFG_LEVELS},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, LSFG_DELTA_LEVELS},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, LSFG_DELTA_LEVELS},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, LSFG_DELTA_LEVELS},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, LSFG_DELTA_LEVELS},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, LSFG_DELTA_LEVELS},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, LSFG_DELTA_LEVELS},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, LSFG_DELTA_LEVELS},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, LSFG_DELTA_LEVELS},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, LSFG_DELTA_LEVELS},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, LSFG_DELTA_LEVELS},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, LSFG_DELTA_LEVELS},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, LSFG_DELTA_LEVELS},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, LSFG_DELTA_LEVELS},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, LSFG_DELTA_LEVELS},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, LSFG_DELTA_LEVELS},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, LSFG_DELTA_LEVELS},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, LSFG_DELTA_LEVELS},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, LSFG_DELTA_LEVELS},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, LSFG_DELTA_LEVELS},
    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, LSFG_DELTA_LEVELS},
    {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1},
}};

class LsfgChain {
public:
    LsfgChain(const Device& device, const LsfgShaders& shaders_, VkExtent2D extent,
              float flow_scale);
    ~LsfgChain();

    LsfgChain(const LsfgChain&) = delete;
    LsfgChain& operator=(const LsfgChain&) = delete;

    // Transitions all 83 internal chain images to GENERAL once before first use.
    void Prepare(VkCommandBuffer cmdbuf);

    // Runs MIPMAPS, ALPHA (4 stages x 7 levels), and BETA (5 stages).
    void DispatchShared(VkCommandBuffer cmdbuf, uint64_t frame_count);

    // Runs GAMMA / DELTA_MOTION / DELTA_DETAIL waves and GENERATE into `target`.
    // When settle repair is enabled, runs LsfgSettle after GENERATE.
    void DispatchGeneration(VkCommandBuffer cmdbuf, uint64_t frame_count, size_t generation_count,
                            size_t generation, uint32_t target_index, VkImage target);

    // Updates binding 55 on the descriptor set belonging to `target_index` when the view changes.
    // Because bindings 0..54 are identical across all generations (UBO offset is dynamic),
    // only one descriptor set per target slot is needed instead of generation_slots * targets.
    void SetTarget(const Device& device, size_t generation_count, size_t generation,
                   uint32_t target_index, VkImageView view);

    void ForgetTargets();

    // Optional Machlator repair passes (lazy-allocated on first enable).
    void UseSettle(const Device& device, bool on);
    [[nodiscard]] bool Settles() const { return settle_on && settle != nullptr; }

    [[nodiscard]] LsfgImage& Frames() { return frames; }
    [[nodiscard]] VkExtent2D Extent() const { return frames.Extent(); }
    [[nodiscard]] bool Valid() const { return valid; }

private:
    bool CreateImages(const Device& device, VkExtent2D extent, float flow_scale);
    bool CreateConstants(const Device& device, float flow_scale);
    bool CreateSamplers(const Device& device);
    bool CreateSets(const Device& device);

    void Bind(VkCommandBuffer cmdbuf, size_t set_index, size_t slot, uint64_t frame_count) const;
    void Dispatch(VkCommandBuffer cmdbuf, uint32_t shader, size_t iteration, VkExtent2D extent,
                  uint32_t tile) const;

    const LsfgShaders& shaders;
    LsfgResources resources;
    VkDevice owner{VK_NULL_HANDLE};

    LsfgImage frames;
    LsfgImage dummy_target;
    std::array<LsfgImage, LSFG_LEVELS> flow_mips;
    std::array<LsfgImage, LSFG_LEVELS> alpha_first;
    std::array<LsfgImage, LSFG_LEVELS> alpha_second;
    std::array<LsfgImage, LSFG_LEVELS> alpha_third;
    std::array<LsfgImage, LSFG_LEVELS> history;
    std::array<LsfgImage, 1> beta_first;
    std::array<LsfgImage, 1> beta_second;
    std::array<LsfgImage, LSFG_BETA_LEVELS> beta_output;
    std::array<LsfgImage, LSFG_LEVELS> gamma_first;
    std::array<LsfgImage, LSFG_LEVELS> gamma_second;
    std::array<LsfgImage, LSFG_LEVELS> motion;
    std::array<LsfgImage, LSFG_DELTA_LEVELS> delta_first;
    std::array<LsfgImage, LSFG_DELTA_LEVELS> delta_second;
    std::array<LsfgImage, LSFG_DELTA_LEVELS> delta_motion;
    std::array<LsfgImage, LSFG_DELTA_LEVELS> detail_first;
    std::array<LsfgImage, LSFG_DELTA_LEVELS> detail_second;
    std::array<LsfgImage, LSFG_DELTA_LEVELS> delta_detail;

    Buffer constants;
    std::array<VkSampler, 3> samplers{};
    VkDescriptorPool descriptor_pool{VK_NULL_HANDLE};
    std::array<VkDescriptorSet, LSFG_MAX_TARGETS> descriptor_sets{};
    std::array<VkImageView, LSFG_MAX_TARGETS> target_views{};

    std::unique_ptr<LsfgSettle> settle;
    bool settle_on{};
    bool settle_tried{};
    bool prepared{};
    bool valid{};
};

} // namespace lsfg
