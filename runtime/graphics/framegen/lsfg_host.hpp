#pragma once

#include <cstdint>
#include <string>

#include "../vulkan/vk_context.hpp"

// Frame generation host: the runtime's side of the LSFG 4 / v3.3 engine, libmlr_lsfg.so (runtime/third_party/lsfg/
// lsfg_bridge.h): Eden's refactored LSFG 4 shader chain, loaded directly from the player's own lsfg-vk.dll (no DXBC
// translation, no shader cache). Nothing here links against the library: it is opened with dlopen, and a missing or
// broken one means "frame generation is unavailable" with the reason in the log, never a game that does not start.
//
// The present path (metal_runtime.cpp) drives it: begin_frame() -> process() -> generate() for every generated frame.
namespace machlator::gfx::framegen {

struct Config {
    std::string dll_path;       // the player's lsfg-vk.dll; empty = frame generation is unavailable in this run
    float display_hz = 60.0f;   // refresh rate of the display (the engine's pacer never plans more frames than it shows)
};
// Before the first frame (the runner). With a DLL, opens the library and validates lsfg-vk.dll directly.
void configure(const Config& cfg);

// The launcher's values at start, the in-game panel's afterwards (any thread). multiplier: 0 = off, 2 = x2, 3 = x3;
// flow_percent: LSFG's motion-field resolution, 25..100; performance: kept for ABI compatibility (LSFG 4 uses a single
// unified shader chain).
void set_live(uint32_t multiplier, uint32_t flow_percent, bool performance);
// Whether passes of our own repair the frames LSFG and FSR 3.1 make (lsfg_settle.hpp; own_motion and own_settle of
// metal_runtime_mtlfx_fsrfg.inl): fewer artifacts for more work of the GPU. On until told otherwise (any thread).
void set_repair(bool on);
bool repair();
// The multiplier set_live() was last given (0 = frame generation off). Also read by the runtime's built-in FSR 3.1
// frame generation (metal_runtime_mtlfx_fsrfg.inl), which shares the on / off switch and needs no library.
uint32_t multiplier();

// The engine can run in this run (the library is loaded; it may still fail capability checks or later).
bool armed();
// Frame generation is asked for and still possible (the library is loaded, multiplier >= 2, the engine has not
// failed): the present path then hands out composited drawables, whose offscreen texture is the engine's input.
bool wanted();
// The engine's name for the interface and the log: "LSFG".
const char* engine_name();
// One line for the in-game panel; "!" first marks a failure.
std::string status_text();

// --- present path: all of it on the presenting thread --------------------------------------------------------------
uint32_t begin_frame(vk::VkContext* vk, uint32_t w, uint32_t h, VkFormat fmt, uint32_t capacity,
                     uint32_t force_multiplier = 0);
void process(VkCommandBuffer cmd, VkImage src, uint32_t w, uint32_t h, uint32_t generations);
void generate(VkCommandBuffer cmd, uint32_t g, uint32_t target_index, VkImage target, VkImageView target_view,
              uint32_t w, uint32_t h);
bool chain_ready();
int64_t display_period_ns();
constexpr uint32_t kExtraSwapchainImages = 3;
float display_hz();
bool set_display_hz(float hz);
void reset_history();
void forget_targets();

void note_frame(uint32_t generated, uint32_t left_out);
struct Stats {
    uint64_t game_frames = 0;
    uint64_t generated = 0;
    uint64_t left_out = 0;
};
Stats stats();

}  // namespace machlator::gfx::framegen
