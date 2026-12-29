#pragma once
// ============================================================================
// lsfg_dll — load the LSFG 4 / v3.3 SPIR-V shader chain directly from the
// user's own lsfg-vk.dll (PE RCDATA type 10).
//
// The 26 compute shaders are NOT redistributable and are never bundled.
// The DLL is mmap'd READ-ONLY and parsed strictly as data; it is never loaded
// as a library or executed. Unlike legacy LSFG 3.1 (Lossless.dll), lsfg-vk.dll
// ships ready-to-use SPIR-V modules directly, so no DXBC translation and no
// on-disk shader cache are needed.
//
// Derived from Eden Emulator Project's lossless_dll.{h,cpp}
// (GPL-3.0-or-later, Camille LaVey / Eden Emulator Project, upstream lsfg-vk),
// with explicit legacy Lossless.dll detection, mmap reading, overflow-safe PE
// parsing, and SPIR-V header validation for Machlator.
// ============================================================================

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace lsfg {

enum class DllStatus {
    Ok = 0,
    NotInstalled,          // no such file / cannot open
    UnreadableFile,        // empty or mmap/stat failed
    NotPortableExecutable, // malformed DOS/PE headers or resource tables
    LegacyDll,             // looks like legacy LSFG 3.1 Lossless.dll (DXBC)
    MissingShaders,        // valid PE, but required LSFG 4 SPIR-V IDs missing
};

using ShaderModules = std::map<uint32_t, std::vector<uint32_t>>;

namespace PerformanceShader {
constexpr uint32_t MIPMAPS = 0u;
constexpr uint32_t GENERATE = 1u;
constexpr std::array<uint32_t, 5> GAMMA{75u, 76u, 77u, 78u, 79u};
constexpr std::array<uint32_t, 5> DELTA_MOTION{80u, 81u, 82u, 83u, 84u};
constexpr std::array<uint32_t, 4> ALPHA{85u, 86u, 87u, 88u};
constexpr std::array<uint32_t, 5> DELTA_DETAIL{89u, 90u, 91u, 92u, 93u};
constexpr std::array<uint32_t, 5> BETA{94u, 95u, 96u, 97u, 98u};
} // namespace PerformanceShader

constexpr size_t kShaderCount = 26u;

// Canonical list of the 26 required shader IDs (0, 1, 75..98).
const std::vector<uint32_t>& shaderIds();

const char* statusName(DllStatus status);
const char* statusHint(DllStatus status);

// Validate an lsfg-vk.dll on disk without copying out shader words.
DllStatus validateDll(const std::string& dllPath);

// Parse lsfg-vk.dll and copy all 26 validated SPIR-V modules into outModules.
DllStatus loadShaderModules(const std::string& dllPath, ShaderModules& outModules);

} // namespace lsfg
