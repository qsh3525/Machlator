// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <map>
#include <string>

#include "lsfg_dll.h"
#include "lsfg_vkd.h"

namespace lsfg {

class Device;

struct LsfgPushConstants {
    uint32_t first_iteration;
    uint32_t iteration;
};
static_assert(sizeof(LsfgPushConstants) == 8);

class LsfgShaders {
public:
    LsfgShaders() = default;
    LsfgShaders(const Device& device, const std::string& dll_path);
    ~LsfgShaders();

    LsfgShaders(const LsfgShaders&) = delete;
    LsfgShaders& operator=(const LsfgShaders&) = delete;

    [[nodiscard]] bool IsValid() const { return valid; }
    [[nodiscard]] DllStatus Status() const { return dll_status; }
    [[nodiscard]] VkDescriptorSetLayout SetLayout() const { return set_layout; }
    [[nodiscard]] VkPipelineLayout Layout() const { return pipeline_layout; }
    [[nodiscard]] VkPipeline Pipeline(uint32_t shader_id) const;

private:
    void Release();

    VkDevice device{VK_NULL_HANDLE};
    VkDescriptorSetLayout set_layout{VK_NULL_HANDLE};
    VkPipelineLayout pipeline_layout{VK_NULL_HANDLE};
    std::map<uint32_t, VkPipeline> pipelines;
    DllStatus dll_status{DllStatus::NotInstalled};
    bool valid{};
};

} // namespace lsfg
