#pragma once
// C interface of libmlr_lsfg.so: native LSFG 4 / v3.3 frame generation (Eden's refactored implementation,
// GPL-3.0-or-later: LICENSE, origin in THIRD_PARTY_NOTICES.md).
// The 26 SPIR-V compute shaders are NOT bundled: the player supplies their own lsfg-vk.dll (PE 3.3.0.0).
// It is mmap'd read-only as data (never loaded or executed); no DXBC translation and no shader cache are used.
//
// Order of use: lsfgb_set_log, lsfgb_start(dll) once; then per presented frame lsfgb_status() -> lsfgb_init(...)
// once -> lsfgb_prepare(...) when the frame size or a setting changed -> lsfgb_plan(...) -> lsfgb_process(...) ->
// lsfgb_generate(...) for each generated frame.
#include <stdint.h>
#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LSFGB_API __attribute__((visibility("default")))

enum {
    LSFGB_IDLE = 0,
    LSFGB_VALIDATED = 2, // DLL validated and ready for lsfgb_init() (matches old LSFGB_CACHED value)
    LSFGB_READY = 3,
    LSFGB_NO_DLL = -1,
    LSFGB_FAILED = -2,
};

typedef void (*lsfgb_log_fn)(int prio, const char *tag, const char *msg);
LSFGB_API void lsfgb_set_log(lsfgb_log_fn fn);

// dll: path to the player's lsfg-vk.dll. Validated immediately (no shader cache needed). Idempotent.
LSFGB_API void lsfgb_start(const char *dll);
LSFGB_API int lsfgb_status(void);
LSFGB_API const char *lsfgb_reason(void);

// Build the LSFG 4 compute pipelines directly from lsfg-vk.dll on the host's device. Returns 1 when ready.
LSFGB_API int lsfgb_init(PFN_vkGetInstanceProcAddr gipa, VkInstance inst, VkPhysicalDevice pd, VkDevice dev);

// Whether Machlator's settle repair passes run after GENERATE (from the next lsfgb_prepare on).
LSFGB_API void lsfgb_set_settle(int on);

// Prepare the chain for a w x h input of fmt, multiplier (2 or 3), display refresh (Hz), flow scale (0.25..1).
// `performance` is kept for ABI compatibility and ignored (LSFG 4 ships a single unified shader chain).
LSFGB_API int lsfgb_prepare(uint32_t w, uint32_t h, VkFormat fmt, uint32_t multiplier, float refresh_hz,
                            float flow_scale, int performance);

LSFGB_API uint32_t lsfgb_plan(uint32_t capacity, uint64_t source_frames);
LSFGB_API void lsfgb_process(VkCommandBuffer cb, VkImage src, uint32_t w, uint32_t h, uint32_t generations);
LSFGB_API void lsfgb_generate(VkCommandBuffer cb, uint32_t g, uint32_t target_index, VkImage target,
                              VkImageView target_view, uint32_t w, uint32_t h);
LSFGB_API void lsfgb_reset(void);
LSFGB_API void lsfgb_destroy(void);

#ifdef __cplusplus
}
#endif
