#include "memory.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <vector>
#include <windows.h>

bool Ben10DiscTraceEnabled() {
    static const bool enabled = GetEnvironmentVariableW(L"BEN10_TRACE_DISC", nullptr, 0) != 0;
    return enabled;
}

namespace {
namespace fs = std::filesystem;
constexpr uint32_t kGuestFst = 0x81700000;
constexpr uint32_t kDiscOk = 1;
constexpr uint32_t kDiscError = 2;
constexpr uint32_t kBadArgument = 128;

struct Extent {
    uint64_t offset;
    uint64_t size;
    fs::path path;
};
std::vector<Extent> extents;
std::ifstream discStream;
fs::path discStreamPath;
bool discStreamIsMovie = false;
std::array<uint8_t, 32> discId{};
std::vector<uint8_t> titleMetadata;
std::array<uint8_t, 0xd8> ticketView{};
uint32_t coverRegister = 0;
uint32_t lastLength = 0;

uint32_t Word(const std::vector<uint8_t>& bytes, size_t offset) {
    return (uint32_t(bytes.at(offset)) << 24) | (uint32_t(bytes.at(offset + 1)) << 16) |
           (uint32_t(bytes.at(offset + 2)) << 8) | bytes.at(offset + 3);
}

std::vector<uint8_t> Load(const fs::path& path, uint64_t maximum) {
    const auto size = fs::file_size(path);
    if (size > maximum) throw std::runtime_error("Disc metadata is larger than expected.");
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    std::ifstream stream(path, std::ios::binary);
    if (!stream.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) {
        throw std::runtime_error("Cannot read disc metadata.");
    }
    return bytes;
}

void IndexFst(const fs::path& directory, const std::vector<uint8_t>& fst) {
    const auto count = Word(fst, 8);
    if (Word(fst, 0) != 0x01000000 || count == 0 || count > fst.size() / 12) {
        throw std::runtime_error("Invalid Wii filesystem table.");
    }
    const size_t strings = 12u * count;
    struct Folder { fs::path path; uint32_t end; };
    std::vector<Folder> folders{{directory, count}};
    for (uint32_t i = 1; i < count; ++i) {
        while (i == folders.back().end) folders.pop_back();
        const auto row = 12u * i;
        const auto typeAndName = Word(fst, row);
        const auto type = typeAndName >> 24;
        const auto start = strings + (typeAndName & 0xffffff);
        if (start >= fst.size() || type > 1) throw std::runtime_error("Invalid FST entry.");
        const auto terminator = std::find(fst.begin() + start, fst.end(), 0);
        if (terminator == fst.end()) throw std::runtime_error("Unterminated FST name.");
        const std::string_view name(reinterpret_cast<const char*>(fst.data() + start),
                                    terminator - (fst.begin() + start));
        if (name.empty() || name == "." || name == ".." ||
            name.find_first_of("/\\:") != std::string_view::npos) {
            throw std::runtime_error("Invalid FST path component.");
        }
        auto path = folders.back().path / fs::path(name);
        const auto endOrSize = Word(fst, row + 8);
        if (type == 1) {
            if (endOrSize <= i || endOrSize > folders.back().end) {
                throw std::runtime_error("Invalid FST directory range.");
            }
            folders.push_back({std::move(path), endOrSize});
        } else if (endOrSize != 0) {
            extents.push_back({uint64_t(Word(fst, row + 4)) * 4, endOrSize, std::move(path)});
        }
    }
}

bool ReadPartition(uint64_t offset, uint32_t length, uint8_t* output) {
    if (length == 0) return true;
    const auto limit = std::upper_bound(extents.begin(), extents.end(), offset,
        [](uint64_t address, const Extent& extent) { return address < extent.offset; });
    // A disc can contain two FST entries for the same data. Check each matching
    // range until one backed by an extracted file supplies the complete read.
    for (auto it = limit; it != extents.begin();) {
        --it;
        const auto within = offset - it->offset;
        if (within >= it->size) continue;
        const auto available = it->size - within;
        const auto dataLength = std::min<uint64_t>(length, available);
        if (dataLength < length) {
            // The SDK rounds file DMA lengths to 32 bytes. Preserve any
            // adjacent file bytes within that trailing range.
            const auto paddedLength = (available + 31) & ~uint64_t{31};
            if (length != paddedLength) continue;
        }
        const bool opening = discStreamPath != it->path || !discStream.is_open();
        discStream.clear();
        if (opening) {
            if (discStream.is_open()) discStream.close();
            discStream.open(it->path, std::ios::binary);
            discStreamPath = it->path;
            discStreamIsMovie = it->path.extension() == ".thp";
        }
        if (discStream.seekg(within) && discStream.read(reinterpret_cast<char*>(output), dataLength)) {
            if (discStreamIsMovie && (opening || Ben10DiscTraceEnabled())) {
                std::fprintf(stderr, "THP disc read: %s offset=%llx bytes=%u\n",
                             it->path.filename().string().c_str(),
                             static_cast<unsigned long long>(within), length);
            }
            std::fill(output + dataLength, output + length, 0);
            if (dataLength < length) {
                const auto end = offset + length;
                for (auto next = limit; next != extents.end() && next->offset < end; ++next) {
                    if (next->offset < offset + dataLength) return false;
                    const auto count = std::min(next->size, end - next->offset);
                    std::ifstream adjacent(next->path, std::ios::binary);
                    if (!adjacent.read(reinterpret_cast<char*>(output + (next->offset - offset)), count)) {
                        return false;
                    }
                }
                std::fprintf(stderr, "Disc DMA supplied %u file bytes and %u aligned trailing bytes.\n",
                             static_cast<unsigned>(dataLength), static_cast<unsigned>(length - dataLength));
            }
            return true;
        }
    }
    return false;
}
}

void Ben10MountDisc(const std::filesystem::path& root) {
    const auto sys = root / "sys";
    const auto boot = Load(sys / "boot.bin", 0x440);
    const auto fst = Load(sys / "fst.bin", 0x100000);
    if (boot.size() != 0x440 || std::memcmp(boot.data(), "RWTEG9\0\0", 8) != 0 ||
        Word(boot, 0x18) != 0x5d1c9ea3 || uint64_t(Word(boot, 0x428)) * 4 != fst.size()) {
        throw std::runtime_error("Expected the extracted RWTEG9 revision 0 data partition.");
    }
    const auto ticket = Load(root / "ticket.bin", 0x2a4);
    titleMetadata = Load(root / "tmd.bin", 0x49e4);
    if (ticket.size() != 0x2a4 || Word(ticket, 0) != 0x00010001 ||
        Word(ticket, 0x1dc) != 0x00010000 || Word(ticket, 0x1e0) != 0x52575445 ||
        titleMetadata.size() < 0x1e4 || Word(titleMetadata, 0x18c) != 0x00010000 ||
        Word(titleMetadata, 0x190) != 0x52575445) {
        throw std::runtime_error("Disc ticket or TMD does not match RWTEG9.");
    }
    ticketView[0] = ticket.at(0x1bc);
    std::copy_n(ticket.begin() + 0x1d0, ticketView.size() - 4, ticketView.begin() + 4);
    std::copy_n(boot.begin(), discId.size(), discId.begin());
    extents.push_back({0, boot.size(), sys / "boot.bin"});
    extents.push_back({0x440, 0x2000, sys / "bi2.bin"});
    extents.push_back({0x2440, fs::file_size(sys / "apploader.img"), sys / "apploader.img"});
    extents.push_back({uint64_t(Word(boot, 0x420)) * 4,
                       fs::file_size(sys / "main.dol"), sys / "main.dol"});
    extents.push_back({uint64_t(Word(boot, 0x424)) * 4, fst.size(), sys / "fst.bin"});
    IndexFst(root / "files", fst);
    std::sort(extents.begin(), extents.end(),
              [](const Extent& a, const Extent& b) { return a.offset < b.offset; });
    std::memcpy(Memory::GetPointer(0x80000000, discId.size()), discId.data(), discId.size());
    std::memcpy(Memory::GetPointer(kGuestFst, fst.size()), fst.data(), fst.size());
    Memory::Write32(0x80000038, kGuestFst);
    Memory::Write32(0x8000003c, static_cast<uint32_t>(fst.size()));
    std::fprintf(stderr, "Mounted RWTEG9 disc filesystem (%zu indexed extents).\n", extents.size());
}

bool Ben10DiscIoctl(uint32_t request, uint32_t& result) {
    const auto command = Memory::Read32(request + 12);
    const auto input = Memory::Read32(request + 16);
    const auto inputSize = Memory::Read32(request + 20);
    const auto output = Memory::Read32(request + 24);
    const auto outputSize = Memory::Read32(request + 28);
    const auto canOutput = [&](uint32_t size) {
        return output != 0 && outputSize >= size && Memory::Contains(output, size);
    };
    result = kDiscOk;
    switch (command) {
    case 0x12: // Drive inquiry.
        if (!canOutput(32)) break;
        std::memset(Memory::GetPointer(output, 32), 0, 32);
        Memory::Write32(output, 2);
        Memory::Write32(output + 4, 0x20060526);
        Memory::Write32(output + 8, 0x41000000);
        return true;
    case 0x70: // Read the disc ID.
        if (!canOutput(32)) break;
        std::memcpy(Memory::GetPointer(output, 32), discId.data(), 32);
        return true;
    case 0x71: { // Partition-relative read, in four-byte words.
        if (input == 0 || inputSize < 12 || !Memory::Contains(input, 12)) break;
        const auto length = Memory::Read32(input + 4);
        const auto offset = uint64_t(Memory::Read32(input + 8)) * 4;
        if (length != 0 && !canOutput(length)) break;
        std::vector<uint8_t> bytes(length);
        if (!ReadPartition(offset, length, bytes.data())) {
            std::fprintf(stderr, "Disc read outside extracted data: offset=%llx length=%x\n",
                         static_cast<unsigned long long>(offset), length);
            result = kDiscError;
            return true;
        }
        if (length != 0) std::memcpy(Memory::GetPointer(output, length), bytes.data(), length);
        lastLength = length;
        return true;
    }
    case 0x7a:
    case 0x83:
    case 0x88:
    case 0x95:
    case 0x96:
        if (!canOutput(4)) break;
        Memory::Write32(output, command == 0x7a ? coverRegister :
                                command == 0x83 ? lastLength : command == 0x88 ? 2 : 0);
        return true;
    case 0x85: coverRegister &= ~2u; return true;
    case 0x86: coverRegister &= ~4u; return true;
    case 0x89: coverRegister |= 2u; return true;
    default:
        return false;
    }
    result = kBadArgument;
    return true;
}

bool Ben10DiscEsIoctlv(uint32_t request) {
    const auto command = Memory::Read32(request + 12);
    if (command != 0x1b && command != 0x39 && command != 0x3a) return false;
    const uint32_t inputs = command == 0x39 ? 0 : 1;
    const auto vectors = Memory::Read32(request + 24);
    if (Memory::Read32(request + 16) != inputs || Memory::Read32(request + 20) != 1 ||
        vectors == 0 || !Memory::Contains(vectors, (inputs + 1) * 8)) return false;
    const auto outVector = vectors + inputs * 8;
    const auto output = Memory::Read32(outVector);
    const auto outputSize = Memory::Read32(outVector + 4);
    if (output == 0 || !Memory::Contains(output, outputSize)) return false;
    const auto input = inputs ? Memory::Read32(vectors) : 0;
    if (command == 0x1b) {
        if (Memory::Read32(vectors + 4) != 0 || outputSize != ticketView.size()) return false;
        std::memcpy(Memory::GetPointer(output, outputSize), ticketView.data(), ticketView.size());
    } else if (command == 0x39) {
        if (outputSize != 4) return false;
        Memory::Write32(output, static_cast<uint32_t>(titleMetadata.size()));
    } else {
        if (input == 0 || Memory::Read32(vectors + 4) != 4 || !Memory::Contains(input, 4) ||
            Memory::Read32(input) != outputSize || outputSize < titleMetadata.size()) return false;
        std::memcpy(Memory::GetPointer(output, outputSize), titleMetadata.data(), titleMetadata.size());
    }
    if (input != 0) Memory::Write32(vectors, input | 0x80000000u);
    Memory::Write32(outVector, output | 0x80000000u);
    std::fprintf(stderr, "IOS ES supplied disc metadata for ioctlv 0x%x.\n", command);
    return true;
}

void Ben10CheckDiscRead(const std::filesystem::path& root) {
    constexpr uint32_t request = 0x80004000;
    constexpr uint32_t input = request + 32;
    constexpr uint32_t output = input + 32;
    constexpr uint32_t bannerOffsetWords = 0x110cd28b;
    constexpr uint32_t sampleSize = 32;
    std::array<uint8_t, sampleSize> expected{};
    std::ifstream banner(root / "files/banner.tpl", std::ios::binary);
    if (!banner.read(reinterpret_cast<char*>(expected.data()), expected.size())) {
        throw std::runtime_error("Cannot read banner.tpl for the disc diagnostic.");
    }
    Memory::Write32(request + 12, 0x71);
    Memory::Write32(request + 16, input);
    Memory::Write32(request + 20, 32);
    Memory::Write32(request + 24, output);
    Memory::Write32(request + 28, sampleSize);
    Memory::Write32(input + 4, sampleSize);
    Memory::Write32(input + 8, bannerOffsetWords);
    uint32_t result = 0;
    if (!Ben10DiscIoctl(request, result) || result != kDiscOk ||
        std::memcmp(Memory::GetPointer(output, sampleSize), expected.data(), sampleSize) != 0) {
        throw std::runtime_error("Disc ioctl read did not match the extracted banner.tpl bytes.");
    }
    std::fprintf(stderr, "DI partition read matched the first 32 bytes of banner.tpl.\n");
}
