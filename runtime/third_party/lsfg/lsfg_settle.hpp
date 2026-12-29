// SPDX-License-Identifier: GPL-3.0-or-later
// Machlator's own: two passes over the frame LSFG generated (settle/settle_ways.comp says what they do and why).
// Adapted for LSFG 4's 2-layer `frames` array image (LayerView 0 / 1) and finest motion/detail levels.

#pragma once

#include <array>
#include <cstdint>

#include "lsfg_common.hpp"

namespace lsfg {

class LsfgSettle {
public:
    static constexpr uint32_t SETS_PER_SLOT = static_cast<uint32_t>(2 + LSFG_MAX_TARGETS * 2);

    LsfgSettle(const Device& device, LsfgResources& resources, VkDescriptorPool pool,
               LsfgImage& frames, LsfgImage& motion, LsfgImage& detail);

    LsfgSettle(const LsfgSettle&) = delete;
    LsfgSettle& operator=(const LsfgSettle&) = delete;

    void SetTarget(const Device& device, size_t slot, uint32_t target, VkImageView view);
    void ForgetTargets();

    void Dispatch(VkCommandBuffer cmdbuf, uint64_t frame_count, size_t slot, uint32_t target,
                  VkImage image, VkExtent2D extent);

    [[nodiscard]] bool Valid() const { return allocated; }

private:
    struct Target {
        std::array<VkDescriptorSet, 2> sets{};
        VkImageView view{VK_NULL_HANDLE};
    };

    LsfgImage* frames{};
    LsfgImage tiles;
    LsfgPass ways, draw;
    std::array<std::array<VkDescriptorSet, 2>, LSFG_GENERATION_SLOTS> ways_sets{};
    std::array<std::array<Target, LSFG_MAX_TARGETS>, LSFG_GENERATION_SLOTS> targets{};
    std::array<VkBuffer, LSFG_GENERATION_SLOTS> buffers{};
    VkSampler sampler{VK_NULL_HANDLE};
    bool allocated{};
};

} // namespace lsfg
