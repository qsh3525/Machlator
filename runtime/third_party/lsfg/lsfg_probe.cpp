// See lsfg_probe.h. Capability gate for native LSFG 4 / v3.3 frame generation.

#include "lsfg_probe.h"
#include "lsfg_host_table.h"

#include <cstdio>

namespace lsfg {

FeatureSupport queryFeatures(const VkTable& vk, VkPhysicalDevice pd) {
    FeatureSupport fs{};
    if (pd == VK_NULL_HANDLE || !vk.GetPhysicalDeviceProperties) {
        return fs;
    }

    VkPhysicalDeviceProperties props{};
    vk.GetPhysicalDeviceProperties(pd, &props);
    fs.deviceApiVersion = props.apiVersion;
    fs.apiAtLeast12 = props.apiVersion >= VK_API_VERSION_1_2;

    if (!fs.apiAtLeast12 || !vk.GetPhysicalDeviceFeatures2) {
        return fs;
    }

    VkPhysicalDeviceVulkan12Features v12{};
    v12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    VkPhysicalDeviceFeatures2 f2{};
    f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    f2.pNext = &v12;
    vk.GetPhysicalDeviceFeatures2(pd, &f2);

    fs.queried = true;
    fs.shaderFloat16 = v12.shaderFloat16 == VK_TRUE;
    fs.storageImageExtendedFormats = f2.features.shaderStorageImageExtendedFormats == VK_TRUE;
    return fs;
}

bool probeChainFormats(const VkTable& vk, VkPhysicalDevice pd, VkFormat& outMissing) {
    outMissing = VK_FORMAT_UNDEFINED;
    if (pd == VK_NULL_HANDLE || !vk.GetPhysicalDeviceFormatProperties) {
        return false;
    }
    const VkFormat formats[] = {
        VK_FORMAT_R8G8B8A8_UNORM,
        VK_FORMAT_R8_UNORM,
        VK_FORMAT_R16G16B16A16_SFLOAT,
    };
    const VkFormatFeatureFlags need =
        VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    for (const VkFormat fmt : formats) {
        VkFormatProperties fp{};
        vk.GetPhysicalDeviceFormatProperties(pd, fmt, &fp);
        if ((fp.optimalTilingFeatures & need) != need) {
            outMissing = fmt;
            return false;
        }
    }
    return true;
}

bool probeTargetFormat(const VkTable& vk, VkPhysicalDevice pd, VkFormat fmt) {
    if (pd == VK_NULL_HANDLE || fmt == VK_FORMAT_UNDEFINED ||
        !vk.GetPhysicalDeviceFormatProperties) {
        return false;
    }
    VkFormatProperties fp{};
    vk.GetPhysicalDeviceFormatProperties(pd, fmt, &fp);
    const VkFormatFeatureFlags need =
        VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
        VK_FORMAT_FEATURE_BLIT_SRC_BIT |
        VK_FORMAT_FEATURE_BLIT_DST_BIT;
    return (fp.optimalTilingFeatures & need) == need;
}

void explain(Caps& caps) {
    const FeatureSupport& f = caps.features;
    if (!f.apiAtLeast12) {
        std::snprintf(caps.reason, sizeof(caps.reason),
                      "unsupported: device Vulkan %u.%u.%u below 1.2",
                      VK_VERSION_MAJOR(f.deviceApiVersion),
                      VK_VERSION_MINOR(f.deviceApiVersion),
                      VK_VERSION_PATCH(f.deviceApiVersion));
        return;
    }
    if (!f.queried) {
        std::snprintf(caps.reason, sizeof(caps.reason),
                      "unsupported: vkGetPhysicalDeviceFeatures2 unavailable");
        return;
    }
    if (!f.shaderFloat16) {
        std::snprintf(caps.reason, sizeof(caps.reason),
                      "unsupported: driver lacks shaderFloat16");
        return;
    }
    if (!f.storageImageExtendedFormats) {
        std::snprintf(caps.reason, sizeof(caps.reason),
                      "unsupported: driver lacks shaderStorageImageExtendedFormats");
        return;
    }
    if (!caps.chainFormatsOk) {
        std::snprintf(caps.reason, sizeof(caps.reason),
                      "unsupported: chain format %d lacks storage/sampled support",
                      static_cast<int>(caps.missingChainFormat));
        return;
    }
    if (!caps.targetFormatOk) {
        std::snprintf(caps.reason, sizeof(caps.reason),
                      "unsupported: target format %d lacks storage/blit support",
                      static_cast<int>(caps.probedFormat));
        return;
    }
    std::snprintf(caps.reason, sizeof(caps.reason),
                  "supported (LSFG 4, Vulkan %u.%u.%u, fp16, fmt %d)",
                  VK_VERSION_MAJOR(f.deviceApiVersion),
                  VK_VERSION_MINOR(f.deviceApiVersion),
                  VK_VERSION_PATCH(f.deviceApiVersion),
                  static_cast<int>(caps.probedFormat));
}

} // namespace lsfg
