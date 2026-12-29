#pragma once
// ============================================================================
// lsfg_probe — capability gate for native LSFG 4 / v3.3 frame generation.
//
// Eden's refactored LSFG 4 SPIR-V 1.0 chain no longer needs Vulkan 1.3,
// vulkanMemoryModel, or shaderStorageImageWriteWithoutFormat. What it DOES
// require from the physical device (and enabled by vk_context.cpp):
//   * shaderFloat16 (Vulkan 1.2 feature)
//   * shaderStorageImageExtendedFormats (for R8_UNORM storage images)
//   * STORAGE + SAMPLED optimal-tiling features on all 3 chain formats:
//     R8G8B8A8_UNORM, R8_UNORM, R16G16B16A16_SFLOAT
//   * COLOR_ATTACHMENT + BLIT_SRC + BLIT_DST on the target/composite format
// ============================================================================

#include <cstdint>
#include <vulkan/vulkan.h>

struct VkTable;

namespace lsfg {

struct FeatureSupport {
    bool queried = false;
    bool apiAtLeast12 = false;
    bool shaderFloat16 = false;
    bool storageImageExtendedFormats = false;
    uint32_t deviceApiVersion = 0;

    bool deviceGatesPass() const {
        return queried && apiAtLeast12 && shaderFloat16 && storageImageExtendedFormats;
    }
};

struct Caps {
    FeatureSupport features;
    bool chainFormatsOk = false;
    bool targetFormatOk = false;
    VkFormat missingChainFormat = VK_FORMAT_UNDEFINED;
    VkFormat probedFormat = VK_FORMAT_UNDEFINED;
    char reason[192] = "not probed";

    bool supported() const {
        return features.deviceGatesPass() && chainFormatsOk && targetFormatOk;
    }
};

FeatureSupport queryFeatures(const VkTable& vk, VkPhysicalDevice pd);

bool probeChainFormats(const VkTable& vk, VkPhysicalDevice pd, VkFormat& outMissing);

bool probeTargetFormat(const VkTable& vk, VkPhysicalDevice pd, VkFormat fmt);

void explain(Caps& caps);

} // namespace lsfg
