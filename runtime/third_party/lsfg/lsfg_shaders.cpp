// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "lsfg_shaders.hpp"
#include "lsfg_chain.hpp"
#include "lsfg_common.hpp"

#include <vector>

#include <android/log.h>

#define LOG_TAG "LsfgShaders"
#define SHADER_LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define SHADER_LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

namespace lsfg {

LsfgShaders::LsfgShaders(const Device& device_, const std::string& dll_path)
    : device{device_.Handle()} {
    ShaderModules code;
    dll_status = loadShaderModules(dll_path, code);
    if (dll_status != DllStatus::Ok) {
        SHADER_LOGE("Failed to load LSFG 4 shaders from %s: %s",
                    dll_path.c_str(), statusHint(dll_status));
        return;
    }

    std::vector<VkDescriptorSetLayoutBinding> bindings;
    bindings.reserve(LSFG_BINDINGS.size());
    for (uint32_t i = 0; i < LSFG_BINDINGS.size(); ++i) {
        VkDescriptorSetLayoutBinding b{};
        b.binding = i;
        b.descriptorType = LSFG_BINDINGS[i].type;
        b.descriptorCount = LSFG_BINDINGS[i].count;
        b.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        bindings.push_back(b);
    }

    VkDescriptorSetLayoutCreateInfo set_ci{};
    set_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    set_ci.bindingCount = static_cast<uint32_t>(bindings.size());
    set_ci.pBindings = bindings.data();
    if (vkd.CreateDescriptorSetLayout(device, &set_ci, nullptr, &set_layout) != VK_SUCCESS) {
        SHADER_LOGE("vkCreateDescriptorSetLayout failed for LSFG 4 chain");
        Release();
        return;
    }

    const VkPushConstantRange push_range{
        VK_SHADER_STAGE_COMPUTE_BIT,
        0,
        sizeof(LsfgPushConstants),
    };
    VkPipelineLayoutCreateInfo pl_ci{};
    pl_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pl_ci.setLayoutCount = 1;
    pl_ci.pSetLayouts = &set_layout;
    pl_ci.pushConstantRangeCount = 1;
    pl_ci.pPushConstantRanges = &push_range;
    if (vkd.CreatePipelineLayout(device, &pl_ci, nullptr, &pipeline_layout) != VK_SUCCESS) {
        SHADER_LOGE("vkCreatePipelineLayout failed for LSFG 4 chain");
        Release();
        return;
    }

    for (const auto& [id, words] : code) {
        VkShaderModuleCreateInfo sm_ci{};
        sm_ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        sm_ci.codeSize = words.size() * sizeof(uint32_t);
        sm_ci.pCode = words.data();
        VkShaderModule module = VK_NULL_HANDLE;
        if (vkd.CreateShaderModule(device, &sm_ci, nullptr, &module) != VK_SUCCESS) {
            SHADER_LOGE("vkCreateShaderModule failed for LSFG 4 shader %u", id);
            Release();
            return;
        }

        VkComputePipelineCreateInfo cp_ci{};
        cp_ci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cp_ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cp_ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cp_ci.stage.module = module;
        cp_ci.stage.pName = "main";
        cp_ci.layout = pipeline_layout;

        VkPipeline pipeline = VK_NULL_HANDLE;
        const VkResult res = vkd.CreateComputePipelines(device, VK_NULL_HANDLE, 1, &cp_ci,
                                                        nullptr, &pipeline);
        vkd.DestroyShaderModule(device, module, nullptr);
        if (res != VK_SUCCESS) {
            SHADER_LOGE("vkCreateComputePipelines failed for LSFG 4 shader %u (%d)", id, static_cast<int>(res));
            Release();
            return;
        }
        pipelines.emplace(id, pipeline);
    }

    valid = pipelines.size() == kShaderCount;
    if (valid) {
        SHADER_LOGI("Created %zu LSFG 4 compute pipelines (single unified layout, 56 bindings)",
                    pipelines.size());
    } else {
        SHADER_LOGE("Expected %zu LSFG 4 pipelines, got %zu", kShaderCount, pipelines.size());
        Release();
    }
}

LsfgShaders::~LsfgShaders() { Release(); }

void LsfgShaders::Release() {
    if (device != VK_NULL_HANDLE) {
        for (auto& [id, pipeline] : pipelines) {
            if (pipeline) vkd.DestroyPipeline(device, pipeline, nullptr);
        }
        if (pipeline_layout) vkd.DestroyPipelineLayout(device, pipeline_layout, nullptr);
        if (set_layout) vkd.DestroyDescriptorSetLayout(device, set_layout, nullptr);
    }
    pipelines.clear();
    pipeline_layout = VK_NULL_HANDLE;
    set_layout = VK_NULL_HANDLE;
    valid = false;
}

VkPipeline LsfgShaders::Pipeline(uint32_t shader_id) const {
    const auto it = pipelines.find(shader_id);
    return it != pipelines.end() ? it->second : VK_NULL_HANDLE;
}

} // namespace lsfg
