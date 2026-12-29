// See lsfg_bridge.h. Glue between runtime/graphics/framegen/lsfg_host.cpp and the native LSFG 4 engine.
#define MLR_LSFG_LOG_IMPL 1
#include "lsfg_bridge.h"
#include "lsfg_dll.h"
#include "lsfg_engine.h"
#include "lsfg_host_table.h"
#include "lsfg_log_redirect.h"
#include "lsfg_probe.h"
#include "lsfg_vkd.h"

#include <android/log.h>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>

#undef __android_log_print

namespace {
std::atomic<lsfgb_log_fn> g_log_sink{nullptr};
}

extern "C" int mlr_lsfg_log(int prio, const char *tag, const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (lsfgb_log_fn sink = g_log_sink.load(std::memory_order_acquire)) {
        sink(prio, tag ? tag : "Lsfg", buf);
    } else {
        __android_log_print(prio, tag ? tag : "Lsfg", "%s", buf);
    }
    return n;
}

#define LB_LOGI(...) mlr_lsfg_log(ANDROID_LOG_INFO, "LsfgBridge", __VA_ARGS__)
#define LB_LOGE(...) mlr_lsfg_log(ANDROID_LOG_ERROR, "LsfgBridge", __VA_ARGS__)

namespace {

std::atomic<int> g_status{LSFGB_IDLE};
std::mutex g_mu;
char g_reason[256] = "not started";
std::string g_dll;
std::unique_ptr<lsfg::Engine> g_engine;
bool g_init_tried = false;
std::atomic<bool> g_settle{true};
VkTable g_table{};
VkDevice g_dev = VK_NULL_HANDLE;
PFN_vkDeviceWaitIdle g_wait_idle = nullptr;

void set_reason(const char *fmt, const char *a = "", const char *b = "") {
    std::lock_guard<std::mutex> lk(g_mu);
    snprintf(g_reason, sizeof g_reason, fmt, a, b);
}

template <typename T>
void load_dev(T &fn, PFN_vkGetDeviceProcAddr gdpa, VkDevice dev, const char *name) {
    fn = reinterpret_cast<T>(gdpa(dev, name));
}
template <typename T>
void load_inst(T &fn, PFN_vkGetInstanceProcAddr gipa, VkInstance inst, const char *name) {
    fn = reinterpret_cast<T>(gipa(inst, name));
}

} // namespace

extern "C" {

void lsfgb_set_log(lsfgb_log_fn fn) { g_log_sink.store(fn, std::memory_order_release); }

void lsfgb_start(const char *dll_path) {
    int expected = LSFGB_IDLE;
    if (!dll_path || !*dll_path) {
        if (g_status.compare_exchange_strong(expected, LSFGB_NO_DLL)) {
            set_reason("no lsfg-vk.dll was given");
        }
        return;
    }
    if (!g_status.compare_exchange_strong(expected, LSFGB_VALIDATED)) return;

    const std::string dll(dll_path);
    const lsfg::DllStatus st = lsfg::validateDll(dll);
    if (st == lsfg::DllStatus::NotInstalled) {
        set_reason("lsfg-vk.dll not found: %s", dll_path);
        g_status.store(LSFGB_NO_DLL);
        return;
    }
    if (st != lsfg::DllStatus::Ok) {
        set_reason("%s (%s)", lsfg::statusHint(st), dll_path);
        LB_LOGE("DLL validation failed: %s (%s)", lsfg::statusHint(st), dll_path);
        g_status.store(LSFGB_FAILED);
        return;
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_dll = dll;
        snprintf(g_reason, sizeof g_reason, "lsfg-vk.dll validated (%s)", dll.c_str());
    }
    LB_LOGI("LSFG 4 DLL validated: %s (direct SPIR-V, no cache needed)", dll.c_str());
}

int lsfgb_status(void) { return g_status.load(); }

const char *lsfgb_reason(void) { return g_reason; }

int lsfgb_init(PFN_vkGetInstanceProcAddr gipa, VkInstance inst, VkPhysicalDevice pd, VkDevice dev) {
    if (g_engine) return g_engine->valid();
    if (g_status.load() != LSFGB_VALIDATED || g_init_tried) return 0;
    g_init_tried = true;
    if (!gipa) {
        set_reason("no vkGetInstanceProcAddr");
        g_status.store(LSFGB_FAILED);
        return 0;
    }
    auto gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(inst, "vkGetDeviceProcAddr"));
    if (!gdpa) {
        set_reason("no vkGetDeviceProcAddr");
        g_status.store(LSFGB_FAILED);
        return 0;
    }

    VkTable &t = g_table;
#define D(fn) load_dev(t.fn, gdpa, dev, "vk" #fn)
    D(AllocateDescriptorSets); D(AllocateMemory); D(BindBufferMemory); D(BindImageMemory);
    D(CmdBindDescriptorSets); D(CmdBindPipeline); D(CmdCopyImage); D(CmdDispatch);
    D(CmdPipelineBarrier); D(CmdPushConstants); D(CreateBuffer); D(CreateComputePipelines);
    D(CreateDescriptorPool); D(CreateDescriptorSetLayout); D(CreateImage); D(CreateImageView);
    D(CreatePipelineLayout); D(CreateSampler); D(CreateShaderModule); D(DestroyBuffer);
    D(DestroyDescriptorPool); D(DestroyDescriptorSetLayout); D(DestroyImage); D(DestroyImageView);
    D(DestroyPipeline); D(DestroyPipelineLayout); D(DestroySampler); D(DestroyShaderModule);
    D(FreeMemory); D(GetBufferMemoryRequirements); D(GetImageMemoryRequirements);
    D(MapMemory); D(UnmapMemory); D(UpdateDescriptorSets);
#undef D
#define I(fn) load_inst(t.fn, gipa, inst, "vk" #fn)
    I(GetPhysicalDeviceMemoryProperties); I(GetPhysicalDeviceProperties);
    I(GetPhysicalDeviceFeatures2); I(GetPhysicalDeviceFormatProperties);
#undef I
    if (!t.GetPhysicalDeviceFeatures2) {
        t.GetPhysicalDeviceFeatures2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
            gipa(inst, "vkGetPhysicalDeviceFeatures2KHR"));
    }
    g_dev = dev;
    g_wait_idle = reinterpret_cast<PFN_vkDeviceWaitIdle>(gdpa(dev, "vkDeviceWaitIdle"));

    lsfg::Caps caps;
    caps.features = lsfg::queryFeatures(t, pd);
    caps.chainFormatsOk = lsfg::probeChainFormats(t, pd, caps.missingChainFormat);
    caps.probedFormat = VK_FORMAT_R8G8B8A8_UNORM;
    caps.targetFormatOk = lsfg::probeTargetFormat(t, pd, caps.probedFormat);
    lsfg::explain(caps);
    LB_LOGI("%s", caps.reason);
    if (!caps.supported()) {
        set_reason("%s", caps.reason);
        g_status.store(LSFGB_FAILED);
        return 0;
    }

    if (!lsfgVkdInit(t)) {
        set_reason("a Vulkan function the LSFG 4 chain needs did not resolve");
        g_status.store(LSFGB_FAILED);
        return 0;
    }

    std::string dll;
    { std::lock_guard<std::mutex> lk(g_mu); dll = g_dll; }
    auto e = std::make_unique<lsfg::Engine>();
    if (!e->init(dev, pd, dll)) {
        set_reason("%s (%s)", lsfg::statusHint(e->lastDllStatus()), dll.c_str());
        g_status.store(LSFGB_FAILED);
        return 0;
    }
    g_engine = std::move(e);
    set_reason("ready (%s)", caps.reason);
    g_status.store(LSFGB_READY);
    return 1;
}

void lsfgb_set_settle(int on) { g_settle.store(on != 0, std::memory_order_relaxed); }

int lsfgb_prepare(uint32_t w, uint32_t h, VkFormat fmt, uint32_t multiplier, float refresh_hz,
                  float flow_scale, int performance) {
    (void)performance;
    if (!g_engine || !g_engine->valid()) return 0;
    g_engine->configure(multiplier < 2 ? 2 : multiplier, /*targetRate=*/0, flow_scale, refresh_hz);
    g_engine->setSettle(g_settle.load(std::memory_order_relaxed));
    if (g_engine->needsRebuild(w, h, fmt) && g_wait_idle) g_wait_idle(g_dev);
    if (!g_engine->prepare(w, h, fmt)) {
        if (g_engine->unavailable()) {
            std::lock_guard<std::mutex> lk(g_mu);
            snprintf(g_reason, sizeof g_reason, "LSFG 4 chain could not be built at %ux%u", w, h);
            g_status.store(LSFGB_FAILED);
        }
        return 0;
    }
    return 1;
}

uint32_t lsfgb_plan(uint32_t capacity, uint64_t source_frames) {
    return g_engine && g_engine->valid() ? g_engine->plan(capacity, source_frames) : 0;
}

void lsfgb_process(VkCommandBuffer cb, VkImage src, uint32_t w, uint32_t h, uint32_t generations) {
    if (g_engine && g_engine->valid()) g_engine->process(cb, src, w, h, generations);
}

void lsfgb_generate(VkCommandBuffer cb, uint32_t g, uint32_t target_index, VkImage target,
                    VkImageView target_view, uint32_t w, uint32_t h) {
    if (g_engine && g_engine->valid()) {
        g_engine->generateInto(cb, g, target_index, target, target_view, w, h);
    }
}

void lsfgb_reset(void) {
    if (g_engine) {
        g_engine->reset();
        g_engine->forgetTargets();
    }
}

void lsfgb_destroy(void) {
    g_engine.reset();
    g_init_tried = false;
    if (g_status.load() == LSFGB_READY) g_status.store(LSFGB_VALIDATED);
}

} // extern "C"
