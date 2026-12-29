// See lsfg_dll.h.
// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "lsfg_dll.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace lsfg {
namespace {

constexpr uint16_t DOS_MAGIC = 0x5A4Du;
constexpr uint32_t PE_SIGNATURE = 0x00004550u;
constexpr uint16_t PE32_MAGIC = 0x010Bu;
constexpr uint16_t PE32_PLUS_MAGIC = 0x020Bu;

constexpr size_t DOS_LFANEW_OFFSET = 0x3Cu;
constexpr size_t COFF_HEADER_SIZE = 20u;
constexpr size_t OPTIONAL_HEADER_SIZE_OFFSET = 16u;
constexpr size_t SECTION_HEADER_SIZE = 40u;
constexpr size_t DATA_DIRECTORY_ENTRY_SIZE = 8u;
constexpr size_t DATA_DIRECTORY_OFFSET_PE32 = 96u;
constexpr size_t DATA_DIRECTORY_OFFSET_PE32_PLUS = 112u;
constexpr size_t DATA_DIRECTORY_COUNT_OFFSET_PE32 = 92u;
constexpr size_t DATA_DIRECTORY_COUNT_OFFSET_PE32_PLUS = 108u;
constexpr size_t RESOURCE_DATA_DIRECTORY_INDEX = 2u;

constexpr size_t RESOURCE_DIRECTORY_SIZE = 16u;
constexpr size_t RESOURCE_NAMED_COUNT_OFFSET = 12u;
constexpr size_t RESOURCE_ID_COUNT_OFFSET = 14u;
constexpr size_t RESOURCE_ENTRY_SIZE = 8u;
constexpr uint32_t RESOURCE_SUBDIRECTORY_FLAG = 0x80000000u;
constexpr uint32_t RESOURCE_TYPE_RCDATA = 10u;

constexpr uint16_t MAX_SECTIONS = 128u;
constexpr uint32_t MAX_RESOURCE_ENTRIES = 4096u;

constexpr uint32_t SPIRV_MAGIC = 0x07230203u;
constexpr uint32_t DXBC_MAGIC = 0x43425844u; // 'DXBC'
constexpr size_t SPIRV_HEADER_BYTES = 5u * sizeof(uint32_t);
constexpr uint32_t SPIRV_VERSION_MIN = 0x00010000u;
constexpr uint32_t SPIRV_VERSION_MAX = 0x00010600u;

// Legacy LSFG 3.1 (Lossless.dll) DXBC resource IDs used only for explicit detection.
constexpr std::array<uint32_t, 3> LEGACY_DXBC_PROBE_IDS{255u, 256u, 280u};

struct ByteSpan {
    const uint8_t* data = nullptr;
    size_t size = 0;

    bool valid() const { return data != nullptr && size > 0; }
};

struct Section {
    uint32_t virtual_address = 0;
    uint32_t virtual_size = 0;
    uint32_t raw_address = 0;
    uint32_t raw_size = 0;
};

struct ResourceEntry {
    uint32_t id = 0;
    uint32_t offset = 0;
    bool is_directory = false;
    bool is_named = false;
};

class MappedFile {
public:
    MappedFile() = default;
    ~MappedFile() { close(); }

    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;

    DllStatus open(const std::string& path) {
        fd_ = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd_ < 0) {
            return (errno == ENOENT || errno == ENOTDIR) ? DllStatus::NotInstalled
                                                        : DllStatus::UnreadableFile;
        }
        struct stat st{};
        if (::fstat(fd_, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
            close();
            return DllStatus::UnreadableFile;
        }
        size_ = static_cast<size_t>(st.st_size);
        void* p = ::mmap(nullptr, size_, PROT_READ, MAP_PRIVATE, fd_, 0);
        if (p == MAP_FAILED) {
            size_ = 0;
            close();
            return DllStatus::UnreadableFile;
        }
        data_ = static_cast<const uint8_t*>(p);
        return DllStatus::Ok;
    }

    ByteSpan span() const { return ByteSpan{data_, size_}; }

private:
    void close() {
        if (data_ && size_) {
            ::munmap(const_cast<uint8_t*>(data_), size_);
        }
        data_ = nullptr;
        size_ = 0;
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }

    int fd_ = -1;
    const uint8_t* data_ = nullptr;
    size_t size_ = 0;
};

class ImageReader {
public:
    explicit ImageReader(ByteSpan image) : image_{image} {}

    template <typename T>
    bool read(size_t offset, T& outValue) const {
        if (offset > image_.size || image_.size - offset < sizeof(T)) {
            return false;
        }
        std::memcpy(&outValue, image_.data + offset, sizeof(T));
        return true;
    }

    bool slice(size_t offset, size_t size, ByteSpan& outSlice) const {
        if (offset > image_.size || image_.size - offset < size) {
            return false;
        }
        outSlice = ByteSpan{image_.data + offset, size};
        return true;
    }

private:
    ByteSpan image_;
};

bool findPeHeader(const ImageReader& reader, size_t& outPeOffset) {
    uint16_t dosMagic = 0;
    if (!reader.read(0, dosMagic) || dosMagic != DOS_MAGIC) {
        return false;
    }
    uint32_t peOffset = 0;
    if (!reader.read(DOS_LFANEW_OFFSET, peOffset)) {
        return false;
    }
    uint32_t peSignature = 0;
    if (!reader.read(peOffset, peSignature) || peSignature != PE_SIGNATURE) {
        return false;
    }
    outPeOffset = static_cast<size_t>(peOffset);
    return true;
}

bool findResourceDirectoryRva(const ImageReader& reader, size_t optOffset, uint32_t& outRva) {
    uint16_t optMagic = 0;
    if (!reader.read(optOffset, optMagic)) {
        return false;
    }
    size_t countOffset = 0;
    size_t dirOffset = 0;
    if (optMagic == PE32_MAGIC) {
        countOffset = optOffset + DATA_DIRECTORY_COUNT_OFFSET_PE32;
        dirOffset = optOffset + DATA_DIRECTORY_OFFSET_PE32;
    } else if (optMagic == PE32_PLUS_MAGIC) {
        countOffset = optOffset + DATA_DIRECTORY_COUNT_OFFSET_PE32_PLUS;
        dirOffset = optOffset + DATA_DIRECTORY_OFFSET_PE32_PLUS;
    } else {
        return false;
    }
    uint32_t numDirs = 0;
    if (!reader.read(countOffset, numDirs) || numDirs <= RESOURCE_DATA_DIRECTORY_INDEX) {
        outRva = 0;
        return true;
    }
    const size_t entryOffset = dirOffset + RESOURCE_DATA_DIRECTORY_INDEX * DATA_DIRECTORY_ENTRY_SIZE;
    return reader.read(entryOffset, outRva);
}

bool readSections(const ImageReader& reader, size_t peOffset, std::vector<Section>& outSections) {
    uint16_t sectionCount = 0;
    uint16_t optHeaderSize = 0;
    if (!reader.read(peOffset + 4u + 2u, sectionCount) ||
        !reader.read(peOffset + 4u + OPTIONAL_HEADER_SIZE_OFFSET, optHeaderSize)) {
        return false;
    }
    if (sectionCount == 0 || sectionCount > MAX_SECTIONS) {
        return false;
    }
    const size_t coffEnd = peOffset + 4u + COFF_HEADER_SIZE;
    if (coffEnd < peOffset || coffEnd + optHeaderSize < coffEnd) {
        return false;
    }
    const size_t tableOffset = coffEnd + optHeaderSize;
    outSections.clear();
    outSections.reserve(sectionCount);
    for (size_t i = 0; i < sectionCount; ++i) {
        const size_t offset = tableOffset + i * SECTION_HEADER_SIZE;
        Section s{};
        if (!reader.read(offset + 8u, s.virtual_size) ||
            !reader.read(offset + 12u, s.virtual_address) ||
            !reader.read(offset + 16u, s.raw_size) ||
            !reader.read(offset + 20u, s.raw_address)) {
            return false;
        }
        outSections.push_back(s);
    }
    return true;
}

bool rvaToFileOffset(const std::vector<Section>& sections, uint32_t rva, size_t& outOffset) {
    for (const Section& s : sections) {
        const uint32_t span = std::max(s.virtual_size, s.raw_size);
        if (span == 0 || rva < s.virtual_address) {
            continue;
        }
        const uint32_t rel = rva - s.virtual_address;
        if (rel < s.raw_size) {
            outOffset = static_cast<size_t>(s.raw_address) + static_cast<size_t>(rel);
            return true;
        }
    }
    return false;
}

bool readResourceEntries(const ImageReader& reader, size_t dirOffset,
                         std::vector<ResourceEntry>& outEntries) {
    uint16_t namedCount = 0;
    uint16_t idCount = 0;
    if (!reader.read(dirOffset + RESOURCE_NAMED_COUNT_OFFSET, namedCount) ||
        !reader.read(dirOffset + RESOURCE_ID_COUNT_OFFSET, idCount)) {
        return false;
    }
    const uint32_t total = static_cast<uint32_t>(namedCount) + static_cast<uint32_t>(idCount);
    if (total > MAX_RESOURCE_ENTRIES) {
        return false;
    }
    outEntries.clear();
    outEntries.reserve(total);
    for (uint32_t i = 0; i < total; ++i) {
        const size_t offset = dirOffset + RESOURCE_DIRECTORY_SIZE + static_cast<size_t>(i) * RESOURCE_ENTRY_SIZE;
        uint32_t name = 0;
        uint32_t data = 0;
        if (!reader.read(offset, name) || !reader.read(offset + 4u, data)) {
            return false;
        }
        outEntries.push_back(ResourceEntry{
            name & ~RESOURCE_SUBDIRECTORY_FLAG,
            data & ~RESOURCE_SUBDIRECTORY_FLAG,
            (data & RESOURCE_SUBDIRECTORY_FLAG) != 0,
            (name & RESOURCE_SUBDIRECTORY_FLAG) != 0,
        });
    }
    return true;
}

bool readResourceLeaf(const ImageReader& reader, const std::vector<Section>& sections,
                      size_t leafOffset, ByteSpan& outData) {
    uint32_t dataRva = 0;
    uint32_t dataSize = 0;
    if (!reader.read(leafOffset, dataRva) || !reader.read(leafOffset + 4u, dataSize) || dataSize == 0) {
        return false;
    }
    size_t dataOffset = 0;
    if (!rvaToFileOffset(sections, dataRva, dataOffset)) {
        return false;
    }
    return reader.slice(dataOffset, dataSize, outData);
}

using ResourceSpans = std::map<uint32_t, ByteSpan>;

bool collectRcData(const ImageReader& reader, const std::vector<Section>& sections,
                   size_t resourceBase, ResourceSpans& outResources) {
    std::vector<ResourceEntry> typeEntries;
    if (!readResourceEntries(reader, resourceBase, typeEntries)) {
        return false;
    }
    for (const ResourceEntry& typeEntry : typeEntries) {
        if (typeEntry.is_named || typeEntry.id != RESOURCE_TYPE_RCDATA || !typeEntry.is_directory) {
            continue;
        }
        std::vector<ResourceEntry> nameEntries;
        if (!readResourceEntries(reader, resourceBase + typeEntry.offset, nameEntries)) {
            return false;
        }
        for (const ResourceEntry& nameEntry : nameEntries) {
            if (!nameEntry.is_directory) {
                continue;
            }
            // lsfg-vk.dll stores the MIPMAPS SPIR-V module as a single named RCDATA entry.
            const uint32_t id = nameEntry.is_named ? PerformanceShader::MIPMAPS : nameEntry.id;

            std::vector<ResourceEntry> langEntries;
            if (!readResourceEntries(reader, resourceBase + nameEntry.offset, langEntries)) {
                return false;
            }
            for (const ResourceEntry& langEntry : langEntries) {
                if (langEntry.is_directory) {
                    continue;
                }
                ByteSpan data{};
                if (!readResourceLeaf(reader, sections, resourceBase + langEntry.offset, data)) {
                    continue;
                }
                outResources[id] = data;
                break;
            }
        }
    }
    return true;
}

bool isValidSpirvModule(ByteSpan blob) {
    if (blob.size <= SPIRV_HEADER_BYTES || (blob.size % sizeof(uint32_t)) != 0) {
        return false;
    }
    ImageReader reader(blob);
    uint32_t magic = 0;
    uint32_t version = 0;
    uint32_t bound = 0;
    if (!reader.read(0, magic) || !reader.read(4, version) || !reader.read(12, bound)) {
        return false;
    }
    return magic == SPIRV_MAGIC && version >= SPIRV_VERSION_MIN && version <= SPIRV_VERSION_MAX &&
           bound > 0;
}

bool looksLikeLegacyDxbc(const ResourceSpans& resources) {
    for (const uint32_t id : LEGACY_DXBC_PROBE_IDS) {
        const auto it = resources.find(id);
        if (it == resources.end() || it->second.size < sizeof(uint32_t)) {
            return false;
        }
        uint32_t magic = 0;
        std::memcpy(&magic, it->second.data, sizeof(magic));
        if (magic != DXBC_MAGIC) {
            return false;
        }
    }
    return true;
}

bool hasAllPerformanceShaders(const ResourceSpans& resources) {
    for (const uint32_t id : shaderIds()) {
        const auto it = resources.find(id);
        if (it == resources.end() || !isValidSpirvModule(it->second)) {
            return false;
        }
    }
    return true;
}

DllStatus parseShaderSpans(ByteSpan image, ResourceSpans& outResources) {
    const ImageReader reader(image);
    size_t peOffset = 0;
    if (!findPeHeader(reader, peOffset)) {
        return DllStatus::NotPortableExecutable;
    }
    uint32_t resourceRva = 0;
    if (!findResourceDirectoryRva(reader, peOffset + 4u + COFF_HEADER_SIZE, resourceRva)) {
        return DllStatus::NotPortableExecutable;
    }
    if (resourceRva == 0) {
        return DllStatus::MissingShaders;
    }
    std::vector<Section> sections;
    if (!readSections(reader, peOffset, sections)) {
        return DllStatus::NotPortableExecutable;
    }
    size_t resourceBase = 0;
    if (!rvaToFileOffset(sections, resourceRva, resourceBase)) {
        return DllStatus::NotPortableExecutable;
    }
    outResources.clear();
    if (!collectRcData(reader, sections, resourceBase, outResources)) {
        return DllStatus::MissingShaders;
    }
    if (hasAllPerformanceShaders(outResources)) {
        return DllStatus::Ok;
    }
    if (looksLikeLegacyDxbc(outResources)) {
        return DllStatus::LegacyDll;
    }
    return DllStatus::MissingShaders;
}

} // namespace

const std::vector<uint32_t>& shaderIds() {
    static const std::vector<uint32_t> ids = [] {
        using namespace PerformanceShader;
        std::vector<uint32_t> out;
        out.reserve(kShaderCount);
        out.push_back(MIPMAPS);
        out.push_back(GENERATE);
        for (const uint32_t id : GAMMA) out.push_back(id);
        for (const uint32_t id : DELTA_MOTION) out.push_back(id);
        for (const uint32_t id : ALPHA) out.push_back(id);
        for (const uint32_t id : DELTA_DETAIL) out.push_back(id);
        for (const uint32_t id : BETA) out.push_back(id);
        return out;
    }();
    return ids;
}

const char* statusName(DllStatus status) {
    switch (status) {
    case DllStatus::Ok: return "ok";
    case DllStatus::NotInstalled: return "not installed";
    case DllStatus::UnreadableFile: return "unreadable file";
    case DllStatus::NotPortableExecutable: return "not a PE DLL";
    case DllStatus::LegacyDll: return "legacy Lossless.dll (LSFG 3.1 DXBC)";
    case DllStatus::MissingShaders: return "missing LSFG 4 SPIR-V shaders";
    }
    return "unknown";
}

const char* statusHint(DllStatus status) {
    switch (status) {
    case DllStatus::Ok: return "lsfg-vk.dll ready";
    case DllStatus::NotInstalled: return "lsfg-vk.dll not found";
    case DllStatus::UnreadableFile: return "lsfg-vk.dll could not be read";
    case DllStatus::NotPortableExecutable: return "file is not a valid Windows DLL";
    case DllStatus::LegacyDll: return "legacy Lossless.dll detected; please provide lsfg-vk.dll (LSFG 3.3 / v4)";
    case DllStatus::MissingShaders: return "missing required LSFG 4 SPIR-V modules (IDs 0, 1, 75..98)";
    }
    return "lsfg-vk.dll error";
}

DllStatus validateDll(const std::string& dllPath) {
    MappedFile file;
    const DllStatus openStatus = file.open(dllPath);
    if (openStatus != DllStatus::Ok) {
        return openStatus;
    }
    ResourceSpans spans;
    return parseShaderSpans(file.span(), spans);
}

DllStatus loadShaderModules(const std::string& dllPath, ShaderModules& outModules) {
    MappedFile file;
    const DllStatus openStatus = file.open(dllPath);
    if (openStatus != DllStatus::Ok) {
        return openStatus;
    }
    ResourceSpans spans;
    const DllStatus parseStatus = parseShaderSpans(file.span(), spans);
    if (parseStatus != DllStatus::Ok) {
        return parseStatus;
    }

    outModules.clear();
    for (const uint32_t id : shaderIds()) {
        const ByteSpan blob = spans.at(id);
        std::vector<uint32_t> words(blob.size / sizeof(uint32_t));
        std::memcpy(words.data(), blob.data, blob.size);
        outModules.emplace(id, std::move(words));
    }
    return DllStatus::Ok;
}

} // namespace lsfg
