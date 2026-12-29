// SPDX-License-Identifier: GPL-3.0-or-later
#include "lsfg_settle.hpp"

namespace lsfg {
namespace {

constexpr uint32_t WAYS_SPV[] = {
#include "settle/settle_ways.spv.inc"
};
constexpr uint32_t DRAW_SPV[] = {
#include "settle/settle_draw.spv.inc"
};

constexpr uint32_t TILE = 8, TILE_TEXELS = 5;

[[nodiscard]] uint32_t Tiles(uint32_t size) { return (size + TILE - 1u) / TILE; }

VkImageMemoryBarrier Barrier(VkImage image, VkAccessFlags src, VkAccessFlags dst,
                             VkImageLayout old_layout) {
    VkImageMemoryBarrier b{};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    b.srcAccessMask = src;
    b.dstAccessMask = dst;
    b.oldLayout = old_layout;
    b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    return b;
}

} // namespace

LsfgSettle::LsfgSettle(const Device& device, LsfgResources& resources, VkDescriptorPool pool,
                       LsfgImage& frames_, LsfgImage& motion, LsfgImage& detail)
    : frames{&frames_} {
    if (frames->Layers() < LSFG_FRAMES) return;

    ways = LsfgPass(device, WAYS_SPV, sizeof(WAYS_SPV),
                    {{1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER},
                     {1, VK_DESCRIPTOR_TYPE_SAMPLER},
                     {4, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE},
                     {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE}});
    draw = LsfgPass(device, DRAW_SPV, sizeof(DRAW_SPV),
                    {{1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER},
                     {1, VK_DESCRIPTOR_TYPE_SAMPLER},
                     {3, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE},
                     {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE}});
    if (!ways.Valid() || !draw.Valid()) return;

    const VkExtent2D full = frames->Extent();
    tiles = LsfgImage(device, VkExtent2D{Tiles(full.width) * TILE_TEXELS, Tiles(full.height)},
                      LSFG_MOTION_FORMAT);
    if (!tiles.Valid()) return;

    sampler = resources.GetSampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_COMPARE_OP_ALWAYS, false);
    if (sampler == VK_NULL_HANDLE) return;

    constexpr uint32_t WAYS_SETS = static_cast<uint32_t>(LSFG_GENERATION_SLOTS * 2);
    constexpr uint32_t DRAW_SETS = static_cast<uint32_t>(LSFG_GENERATION_SLOTS * LSFG_MAX_TARGETS * 2);
    static_assert(WAYS_SETS + DRAW_SETS == SETS_PER_SLOT * LSFG_GENERATION_SLOTS);
    const auto a = AllocateLsfgDescriptorSets(device, pool, ways.SetLayout(), WAYS_SETS);
    const auto b = AllocateLsfgDescriptorSets(device, pool, draw.SetLayout(), DRAW_SETS);
    if (a.size() != WAYS_SETS || b.size() != DRAW_SETS) return;

    size_t next = 0, next_draw = 0;
    for (size_t slot = 0; slot < LSFG_GENERATION_SLOTS; ++slot) {
        buffers[slot] = resources.GetSettleBuffer(LsfgSlotTimestamp(slot));
        if (buffers[slot] == VK_NULL_HANDLE) return;
        for (size_t i = 0; i < 2; ++i) {
            ways_sets[slot][i] = a[next++];
            LsfgDescriptorWriter(ways_sets[slot][i])
                .AddUniformBuffer(buffers[slot], LsfgResources::SettleBufferSize())
                .AddSampler(sampler)
                .AddSampledView(frames->LayerView(1 - i))
                .AddSampledView(frames->LayerView(i))
                .AddSampledImage(motion)
                .AddSampledImage(detail)
                .AddStorageImage(tiles)
                .Build(device);
        }
        for (Target& target : targets[slot]) {
            for (VkDescriptorSet& set : target.sets) set = b[next_draw++];
        }
    }
    allocated = true;
}

void LsfgSettle::SetTarget(const Device& device, size_t slot, uint32_t target, VkImageView view) {
    Target& entry = targets[slot][target];
    if (!allocated || entry.view == view) return;
    entry.view = view;
    for (size_t i = 0; i < entry.sets.size(); ++i) {
        LsfgDescriptorWriter(entry.sets[i])
            .AddUniformBuffer(buffers[slot], LsfgResources::SettleBufferSize())
            .AddSampler(sampler)
            .AddSampledView(frames->LayerView(1 - i))
            .AddSampledView(frames->LayerView(i))
            .AddSampledImage(tiles)
            .AddStorageView(view)
            .Build(device);
    }
}

void LsfgSettle::ForgetTargets() {
    for (auto& slot : targets) {
        for (Target& entry : slot) entry.view = VK_NULL_HANDLE;
    }
}

void LsfgSettle::Dispatch(VkCommandBuffer cmdbuf, uint64_t frame_count, size_t slot,
                          uint32_t target, VkImage image, VkExtent2D extent) {
    const uint32_t x = Tiles(extent.width), y = Tiles(extent.height);
    const VkImageMemoryBarrier tiles_in = Barrier(
        tiles.Handle(), tiles.Layout() == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_SHADER_READ_BIT,
        VK_ACCESS_SHADER_WRITE_BIT, tiles.Layout());
    vkd.CmdPipelineBarrier(cmdbuf, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                           0, nullptr, 0, nullptr, 1, &tiles_in);
    tiles.SetLayout(VK_IMAGE_LAYOUT_GENERAL);

    ways.Dispatch(cmdbuf, ways_sets[slot][frame_count % 2], Tiles(x), Tiles(y));

    const VkImageMemoryBarrier between[2] = {
        Barrier(tiles.Handle(), VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                VK_IMAGE_LAYOUT_GENERAL),
        Barrier(image, VK_ACCESS_SHADER_WRITE_BIT,
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL),
    };
    vkd.CmdPipelineBarrier(cmdbuf, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                           0, nullptr, 0, nullptr, 2, between);

    draw.Dispatch(cmdbuf, targets[slot][target].sets[frame_count % 2], x, y);
}

} // namespace lsfg
