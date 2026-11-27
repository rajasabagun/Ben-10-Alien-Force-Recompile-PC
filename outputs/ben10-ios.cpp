#include "guest_abi/guest_abi.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <filesystem>
#include <fstream>
#include <windows.h>
#include <set>
#include <vector>
#include <stdexcept>
#include <string>

bool Ben10DiscIoctl(uint32_t request, uint32_t& result);
bool Ben10DiscTraceEnabled();
bool Ben10DiscEsIoctlv(uint32_t request);

void Ben10ServiceLoadingAudio(CpuContext* cpu);

namespace {
constexpr uint32_t kOpen = 1;
constexpr uint32_t kClose = 2;
constexpr uint32_t kRead = 3;
constexpr uint32_t kIoctl = 6;
constexpr uint32_t kStmEventHook = 0x1000;
constexpr uint32_t kStmVideoDimming = 0x5001;
constexpr uint32_t kImmediateFd = 1;
constexpr uint32_t kEventFd = 2;
constexpr uint32_t kFsFd = 3;
constexpr uint32_t kSysconfFd = 4;
constexpr uint32_t kEsFd = 5;
constexpr uint32_t kSettingsFd = 6;
constexpr uint32_t kDiFd = 7;
constexpr uint64_t kTitleId = 0x0001000052575445ull;

auto sysconf = [] {
    struct Entry { std::string_view name; uint8_t value; };
    constexpr Entry entries[] = {
        {"IPL.LNG", 1}, {"IPL.AR", 0}, {"IPL.PGS", 0}, {"IPL.E60", 1},
        {"BT.BAR", 1}, {"BT.SPKV", 0x58}, {"BT.MOT", 1},
    };
    std::array<uint8_t, 0x4000> data{};
    std::memcpy(data.data(), "SCv0", 4);
    std::memcpy(data.data() + data.size() - 4, "SCed", 4);
    auto write16 = [&](size_t offset, size_t value) {
        data[offset] = static_cast<uint8_t>(value >> 8);
        data[offset + 1] = static_cast<uint8_t>(value);
    };
    write16(4, std::size(entries));
    size_t table = 6;
    size_t offset = table + 2 * (std::size(entries) + 1);
    for (const auto& entry : entries) {
        write16(table, offset);
        table += 2;
        data[offset++] = static_cast<uint8_t>((3u << 5) | (entry.name.size() - 1));
        std::memcpy(data.data() + offset, entry.name.data(), entry.name.size());
        offset += entry.name.size();
        data[offset++] = entry.value;
    }
    write16(table, offset);
    return data;
}();

auto settings = [] {
    constexpr std::string_view lines[] = {
        "AREA=USA\r\n", "MODEL=RVL-001(USA)\r\n", "DVD=0\r\n", "MPCH=0x7FFE\r\n",
        "CODE=LU\r\n", "SERNO=123456789\r\n", "VIDEO=NTSC\r\n", "GAME=US\r\n",
    };
    std::array<uint8_t, 256> data{};
    uint32_t key = 0x73b5dbfa;
    size_t offset = 0;
    auto append = [&](char byte) {
        data.at(offset++) = static_cast<uint8_t>(byte ^ key);
        key = std::rotl(key, 1);
    };
    for (const auto line : lines) {
        auto wouldEncodeZero = [&] {
            auto trial = key;
            for (char byte : line) {
                if (static_cast<uint8_t>(byte ^ trial) == 0) return true;
                trial = std::rotl(trial, 1);
            }
            return false;
        };
        while (wouldEncodeZero()) append('\n');
        for (char byte : line) append(byte);
    }
    return data;
}();

struct Reply { uint32_t request; uint32_t result; };
std::deque<Reply> replies;
bool fsOpen = false;
bool esOpen = false;
bool diOpen = false;
bool sysconfOpen = false;
size_t sysconfCursor = 0;
bool settingsOpen = false;
size_t settingsCursor = 0;

bool immediateOpen = false;
bool eventOpen = false;
uint32_t pendingEvent = 0;

constexpr std::string_view kSaveRoot = "/title/00010000/52575445/data";
constexpr uint32_t kSaveFd = 8;
std::set<std::string> saveDirectories{std::string(kSaveRoot)};
std::map<std::string, std::vector<uint8_t>> saveFiles;
std::string openSave;
uint32_t saveMode = 0;
size_t saveCursor = 0;

bool IsSavePath(std::string_view path) {
    if (path == "/title/00010000/52575445/data/banner.bin") return true;
    if (!path.starts_with(kSaveRoot) || path.size() <= kSaveRoot.size() ||
        path[kSaveRoot.size()] != '/') return false;
    auto tail = path.substr(kSaveRoot.size() + 1);
    return !tail.empty() && tail.back() != '/' && tail.find("//") == std::string_view::npos &&
           tail.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-/") ==
               std::string_view::npos;
}

std::string SaveParent(const std::string& path) {
    return path.substr(0, path.rfind('/'));
}
std::filesystem::path saveImage;
bool saveDirty = false;

bool FlushSaveImage() {
    if (saveImage.empty() || !saveDirty) return true;
    auto temporary = saveImage;
    temporary += L".tmp";
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    file.write("B10S1", 5);
    for (const auto& [path, bytes] : saveFiles) {
        const uint8_t pathLength = static_cast<uint8_t>(path.size());
        const uint32_t length = static_cast<uint32_t>(bytes.size());
        file.put(pathLength);
        file.write(path.data(), pathLength);
        file.write(reinterpret_cast<const char*>(&length), sizeof(length));
        if (length) file.write(reinterpret_cast<const char*>(bytes.data()), length);
    }
    file.close();
    if (!file || !MoveFileExW(temporary.c_str(), saveImage.c_str(),
                              MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return false;
    saveDirty = false;
    return true;
}
std::string ReadDeviceName(uint32_t address, uint32_t limit = 64) {
    std::string name;
    for (uint32_t i = 0; i < limit && address <= UINT32_MAX - i; ++i) {
        if (!Memory::Contains(address + i, 1)) return {};
        const auto byte = Memory::Read8(address + i);
        if (byte == 0) return name;
        if (byte < 0x20 || byte > 0x7e) return {};
        name.push_back(static_cast<char>(byte));
    }
    return {};
}

void FreeRequest(CpuContext* cpu, uint32_t request) {
    // The guest allocated the request through iosAllocAligned. Release it via
    // the translated allocator, as the synchronous SDK submission path does.
    constexpr uint32_t heapIdOffset = 28036;
    cpu->gpr[3] = Memory::Read32(cpu->gpr[13] - heapIdOffset);
    cpu->gpr[4] = request;
    InvokeDirectCpu<0x803b4eecu>(cpu);
}

void Complete(CpuContext* cpu, uint32_t request, uint32_t result, bool asynchronous) {
    if (asynchronous) {
        if (Memory::Read32(request + 32) == 0) FreeRequest(cpu, request);
        else replies.push_back({request, result});
        cpu->gpr[3] = 0;
    } else {
        FreeRequest(cpu, request);
        cpu->gpr[3] = result;
        Ben10ServiceLoadingAudio(cpu);
    }
}
}

void Ben10PumpIosReplies(CpuContext* cpu) {
    // Deliver one completion at a boot checkpoint, after the
    // submitting call has returned. The callback may queue the next request.
    if (replies.empty()) return;
    const auto [request, result] = replies.front();
    replies.pop_front();
    CpuContext callback = *cpu;
    const auto target = Memory::Read32(request + 32);
    callback.gpr[3] = result;
    callback.gpr[4] = Memory::Read32(request + 36);
    const auto fd = Memory::Read32(request + 8);
    const auto operation = Memory::Read32(request + 12);
    InvokeIndirectCpu(target, &callback);
    if (fd == kDiFd && Ben10DiscTraceEnabled()) {
        std::fprintf(stderr, "Delivered DI callback for ioctl 0x%x.\n", operation);
    }
    FreeRequest(&callback, request);
    Ben10ServiceLoadingAudio(cpu);
}

void Ben10DrainIosReplies(CpuContext* cpu) {
    const auto ready = replies.size();
    if (ready == 0) Ben10ServiceLoadingAudio(cpu);
    for (size_t i = 0; i < ready; ++i) Ben10PumpIosReplies(cpu);
}

void Ben10LoadSaveImage(const std::filesystem::path& cache) {
    std::filesystem::create_directories(cache);
    saveImage = cache / "ben10-saves.bin";
    if (!std::filesystem::exists(saveImage)) return;
    if (std::filesystem::file_size(saveImage) > 8 * 1024 * 1024) {
        throw std::runtime_error("Ben 10 save image exceeds its size limit.");
    }
    std::ifstream file(saveImage, std::ios::binary);
    char header[5]{};
    if (!file.read(header, 5) || std::string_view(header, 5) != "B10S1") {
        throw std::runtime_error("Invalid Ben 10 save image header.");
    }
    for (int n; (n = file.get()) != EOF;) {
        std::string path(static_cast<size_t>(n), '\0');
        uint32_t length = 0;
        if (n > 63 || !file.read(path.data(), n) || !IsSavePath(path) ||
            !file.read(reinterpret_cast<char*>(&length), sizeof(length)) || length > 1024 * 1024 ||
            saveFiles.contains(path) || saveDirectories.contains(path)) {
            throw std::runtime_error("Invalid Ben 10 save image entry.");
        }
        std::vector<uint8_t> data(length);
        if (length && !file.read(reinterpret_cast<char*>(data.data()), length)) {
            throw std::runtime_error("Truncated Ben 10 save image.");
        }
        saveFiles.emplace(path, std::move(data));
        for (auto parent = SaveParent(path); parent != kSaveRoot; parent = SaveParent(parent)) {
            if (saveFiles.contains(parent)) throw std::runtime_error("Conflicting Ben 10 save image entries.");
            saveDirectories.insert(parent);
        }
    }
    if (file.bad()) throw std::runtime_error("Could not read Ben 10 save image.");
    std::fprintf(stderr, "IOS FS restored %zu save files.\n", saveFiles.size());
}
bool Ben10HasIosReplies() { return !replies.empty(); }

void Ben10InitDisconnectedWud(CpuContext* cpu) {
    constexpr uint32_t status = 0x804d9c80 + 1800;
    constexpr uint8_t ready = 3;
    const bool firstInit = Memory::Read8(status) != ready;
    if (firstInit) {
        Memory::Write8(status, ready);
        std::fprintf(stderr, "WUD initialized with no paired Wii Remotes.\n");
    }
    cpu->gpr[3] = firstInit;
}

bool Ben10HandleIosRequest(CpuContext* cpu) {
    const uint32_t request = cpu->gpr[3];
    const bool asynchronous = cpu->gpr[4] != 0;
    if (request == 0 || !Memory::Contains(request, 64)) return false;

    const auto command = Memory::Read32(request);
    const auto fd = Memory::Read32(request + 8);
    const auto argument = Memory::Read32(request + 12);
    if (command == kOpen) {
        const auto device = ReadDeviceName(argument);
        uint32_t result = 0;
        if (device == "/dev/stm/immediate") {
            immediateOpen = true;
            result = kImmediateFd;
        } else if (device == "/dev/stm/eventhook") {
            eventOpen = true;
            result = kEventFd;
        } else if (device == "/dev/usb/oh1/57e/305") {
            throw std::runtime_error("Wii Remote initialization requires the IOS Bluetooth USB service.");
        } else if (device == "/dev/net/kd/request" || device == "/dev/net/kd/time") {
            // WiiConnect24 is absent in this local boot diagnostic.
            constexpr uint32_t noDevice = static_cast<uint32_t>(-6);
            Complete(cpu, request, noDevice, asynchronous);
            return true;
        } else if (device == "/title/00000001/00000002/data/play_rec.dat") {
            constexpr uint32_t noFile = static_cast<uint32_t>(-106);
            Complete(cpu, request, noFile, asynchronous);
            return true;
        } else if (IsSavePath(device)) {
            const auto mode = Memory::Read32(request + 16);
            if (!saveFiles.contains(device)) result = static_cast<uint32_t>(-106);
            else if (!openSave.empty() || mode < 1 || mode > 3) result = static_cast<uint32_t>(-101);
            else {
                openSave = device;
                saveMode = mode;
                saveCursor = 0;
                result = kSaveFd;
            }
        } else if (device == "/dev/es") {
            esOpen = true;
            result = kEsFd;
        } else if (device == "/dev/di") {
            diOpen = true;
            result = kDiFd;
        } else if (device == "/dev/fs") {
            fsOpen = true;
            result = kFsFd;
        } else if (device == "/shared2/sys/SYSCONF" && fsOpen &&
                   Memory::Read32(request + 16) == 1 && !sysconfOpen) {
            sysconfOpen = true;
            sysconfCursor = 0;
            result = kSysconfFd;
        } else if (device == "/title/00000001/00000002/data/setting.txt" && fsOpen &&
                   Memory::Read32(request + 16) == 1 && !settingsOpen) {
            settingsOpen = true;
            settingsCursor = 0;
            result = kSettingsFd;
        } else {
            return false;
        }
        std::fprintf(stderr, "IOS HLE opened %s (fd %u)\n", device.c_str(), result);
        Complete(cpu, request, result, asynchronous);
        return true;
    }

    if (command == kIoctl && fd == kEventFd && eventOpen &&
        argument == kStmEventHook && asynchronous && pendingEvent == 0) {
        // STM owns this request until the reset or power event is triggered.
        pendingEvent = request;
        cpu->gpr[3] = 0;
        std::fprintf(stderr, "IOS HLE registered the STM event hook\n");
        return true;
    }

    if (command == kIoctl && fd == kImmediateFd && immediateOpen &&
        argument == kStmVideoDimming) {
        std::fprintf(stderr, "IOS HLE acknowledged STM video dimming.\n");
        Complete(cpu, request, 0, asynchronous);
        return true;
    }

    if (fd == kSaveFd && !openSave.empty()) {
        auto& data = saveFiles.at(openSave);
        uint32_t result = static_cast<uint32_t>(-101);
        if (command == kClose) {
            result = FlushSaveImage() ? 0 : static_cast<uint32_t>(-103);
            openSave.clear();
        } else if (command == kRead || command == 4) {
            const auto length = Memory::Read32(request + 16);
            if ((saveMode & (command == kRead ? 1 : 2)) && length <= 1024 * 1024 &&
                (length == 0 || Memory::Contains(argument, length))) {
                if (command == kRead) {
                    const auto count = std::min<size_t>(length, data.size() - saveCursor);
                    if (count) std::memcpy(Memory::GetPointer(argument, count), data.data() + saveCursor, count);
                    saveCursor += count;
                    if (count) std::fprintf(stderr, "IOS FS read %zu bytes from %s.\n", count, openSave.c_str());
                    result = static_cast<uint32_t>(count);
                } else if (saveCursor + length <= 1024 * 1024) {
                    data.resize(std::max(data.size(), saveCursor + length));
                    if (length) std::memcpy(data.data() + saveCursor, Memory::GetPointer(argument, length), length);
                    saveCursor += length;
                    result = length;
                    saveDirty = true;
                    std::fprintf(stderr, "IOS FS wrote %u bytes to %s (in memory).\n", length, openSave.c_str());
                }
            }
        } else if (command == 5) {
            const auto origin = Memory::Read32(request + 16);
            const int64_t base = origin == 0 ? 0 : origin == 1 ? int64_t(saveCursor) : int64_t(data.size());
            const int64_t position = base + std::bit_cast<int32_t>(argument);
            if (origin <= 2 && position >= 0 && position <= int64_t(data.size())) {
                saveCursor = static_cast<size_t>(position);
                result = static_cast<uint32_t>(position);
            }
        } else return false;
        Complete(cpu, request, result, asynchronous);
        return true;
    }
    if (command == kIoctl && fd == kFsFd && fsOpen && (argument == 3 || argument == 9)) {
        const auto input = Memory::Read32(request + 16);
        if (!input || Memory::Read32(request + 20) < 0x4c || !Memory::Contains(input, 0x4c)) return false;
        const auto path = ReadDeviceName(input + 6);
        if (!IsSavePath(path)) {
            std::fprintf(stderr, "Unsupported IOS FS create path: %s\n", path.c_str());
            return false;
        }
        uint32_t result = 0;
        if (saveDirectories.contains(path) || saveFiles.contains(path)) result = static_cast<uint32_t>(-105);
        else if (!saveDirectories.contains(SaveParent(path))) result = static_cast<uint32_t>(-106);
        else {
            if (argument == 3) saveDirectories.insert(path);
            else saveFiles.try_emplace(path);
            std::fprintf(stderr, "IOS FS created %s %s (in memory).\n", argument == 3 ? "directory" : "file", path.c_str());
        }
        Complete(cpu, request, result, asynchronous);
        return true;
    }
    uint32_t discResult;
    if (command == kIoctl && fd == kFsFd && fsOpen && argument == 6) {
        const auto input = Memory::Read32(request + 16);
        const auto inputSize = Memory::Read32(request + 20);
        const auto path = ReadDeviceName(input, std::min(inputSize, 64u));
        if (path.starts_with("/title/00010000/52575445/data/") ||
            path == "/title/00010000/52575445/data") {
            const bool exists = saveDirectories.contains(path) || saveFiles.contains(path);
            if (exists) {
                const auto output = Memory::Read32(request + 24);
                if (!output || Memory::Read32(request + 28) < 0x4c || !Memory::Contains(output, 0x4c)) return false;
                auto* bytes = Memory::GetPointer(output, 0x4c);
                std::memset(bytes, 0, 0x4c);
                std::memcpy(bytes + 6, path.data(), path.size());
                bytes[70] = 3; // Owner read/write.
            }
            std::fprintf(stderr, "IOS FS metadata lookup: %s (%s)\n", path.c_str(), exists ? "present" : "missing");
            Complete(cpu, request, exists ? 0 : static_cast<uint32_t>(-106), asynchronous);
            return true;
        }
        std::fprintf(stderr, "Unhandled IOS FS metadata path: %s\n", path.c_str());
    }
    if (command == kIoctl && fd == kDiFd && diOpen && Ben10DiscIoctl(request, discResult)) {
        if (Ben10DiscTraceEnabled() || discResult != 1) {
            std::fprintf(stderr, "IOS DI completed ioctl 0x%x (result %u)\n", argument, discResult);
        }
        Complete(cpu, request, discResult, asynchronous);
        return true;
    }

    constexpr uint32_t ioctlv = 7;
    if (command == ioctlv && fd == kFsFd && fsOpen && argument == 12) {
        const auto vectors = Memory::Read32(request + 24);
        if (Memory::Read32(request + 16) != 1 || Memory::Read32(request + 20) != 2 ||
            !vectors || !Memory::Contains(vectors, 24)) return false;
        const auto path = ReadDeviceName(Memory::Read32(vectors), std::min(Memory::Read32(vectors + 4), 64u));
        constexpr std::array<std::string_view, 9> systemDirectories{
            "/meta", "/ticket", "/title", "/shared1", "/shared2", "/sys", "/tmp", "/import", "/shared2/title",
        };
        const bool titleCategory = path.starts_with("/title/") && path.size() == 15 &&
            path.find_first_not_of("0123456789abcdefABCDEF", 7) == std::string::npos;
        if (!titleCategory && std::find(systemDirectories.begin(), systemDirectories.end(), path) == systemDirectories.end() &&
            path != "/title/00010000/52575445/data" && !path.starts_with("/title/00010000/52575445/data/")) {
            std::fprintf(stderr, "Unhandled IOS FS usage query: %s\n", path.c_str());
            return false;
        }
        uint32_t totalBlocks = 0;
        uint32_t totalInodes = 0;
        for (const auto& [filePath, fileData] : saveFiles) {
            if (filePath.starts_with(path)) {
                // NAND filesystem uses 16KB clusters (blocks)
                const uint32_t blocks = (static_cast<uint32_t>(fileData.size()) + 0x3FFF) / 0x4000;
                totalBlocks += (blocks == 0) ? 1 : blocks;
                totalInodes += 1;
            }
        }
        for (const auto& dirPath : saveDirectories) {
            if (dirPath.starts_with(path)) {
                totalInodes += 1;
            }
        }

        // Vector 0 is the path (input)
        // Vector 1 is out: number of blocks used (32-bit big-endian)
        // Vector 2 is out: number of inodes used (32-bit big-endian)
        for (uint32_t offset : {8u, 16u}) {
            const auto out = Memory::Read32(vectors + offset);
            if (!out || Memory::Read32(vectors + offset + 4) < 4 || !Memory::Contains(out, 4)) return false;
        }
        const auto blocksAddr = Memory::Read32(vectors + 8);
        const auto inodesAddr = Memory::Read32(vectors + 16);
        Memory::Write32(blocksAddr, totalBlocks);
        Memory::Write32(inodesAddr, totalInodes);
        for (uint32_t offset : {0u, 8u, 16u}) {
            const auto address = Memory::Read32(vectors + offset);
            Memory::Write32(vectors + offset, address | 0x80000000u);
        }
        std::fprintf(stderr, "IOS FS usage query: %s (blocks=%u inodes=%u).\n", path.c_str(), totalBlocks, totalInodes);
        Complete(cpu, request, 0, asynchronous);
        return true;
    }
    if (command == ioctlv && fd == kFsFd && fsOpen && argument == 4) {
        const auto inputs = Memory::Read32(request + 16);
        const auto outputs = Memory::Read32(request + 20);
        const auto vectors = Memory::Read32(request + 24);
        if (!((inputs == 1 && outputs == 1) || (inputs == 2 && outputs == 2)) ||
            !vectors || !Memory::Contains(vectors, 8 * (inputs + outputs))) return false;

        const auto path = ReadDeviceName(Memory::Read32(vectors), std::min(Memory::Read32(vectors + 4), 64u));
        if (path != "/title/00010000/52575445/data" && !path.starts_with("/title/00010000/52575445/data/")) {
            std::fprintf(stderr, "Unhandled IOS FS directory listing: %s\n", path.c_str());
            return false;
        }
        const auto countVector = vectors + 8 * (inputs + outputs - 1);
        const auto count = Memory::Read32(countVector);
        if (!count || Memory::Read32(countVector + 4) < 4 || !Memory::Contains(count, 4)) return false;
        const auto directory = path.back() == '/' ? path.substr(0, path.size() - 1) : path;
        const bool exists = saveDirectories.contains(directory);
        uint32_t entries = 0;
        if (exists) {
            std::set<std::string> names;
            const auto addChild = [&](const std::string& child) {
                if (SaveParent(child) == directory) names.insert(child.substr(directory.size() + 1));
            };
            for (const auto& child : saveDirectories) addChild(child);
            for (const auto& [child, bytes] : saveFiles) addChild(child);
            if (inputs == 1) entries = static_cast<uint32_t>(names.size());
            else {
                const auto maximum = Memory::Read32(vectors + 8);
                const auto namesOut = Memory::Read32(vectors + 16);
                const auto capacity = Memory::Read32(vectors + 20);
                if (!maximum || Memory::Read32(vectors + 12) < 4 || !Memory::Contains(maximum, 4) ||
                    (capacity && (!namesOut || !Memory::Contains(namesOut, capacity)))) return false;
                size_t cursor = 0;
                for (const auto& name : names) {
                    if (entries >= Memory::Read32(maximum) || name.size() + 1 > capacity - cursor) break;
                    std::memcpy(Memory::GetPointer(namesOut + static_cast<uint32_t>(cursor), name.size() + 1),
                                name.c_str(), name.size() + 1);
                    cursor += name.size() + 1;
                    ++entries;
                }
            }
            Memory::Write32(count, entries);
        }
        for (uint32_t offset = 0; offset < 8 * (inputs + outputs); offset += 8) {
            const auto address = Memory::Read32(vectors + offset);
            if (address) Memory::Write32(vectors + offset, address | 0x80000000u);
        }
        std::fprintf(stderr, "IOS FS listed %s: %u entries.\n", path.c_str(), entries);
        Complete(cpu, request, exists ? 0 : static_cast<uint32_t>(-106), asynchronous);
        return true;
    }
    if (command == ioctlv && fd == kEsFd && esOpen && argument == 0x16) {
        const auto vectors = Memory::Read32(request + 24);
        if (Memory::Read32(request + 16) != 1 || Memory::Read32(request + 20) != 2 ||
            vectors == 0 || !Memory::Contains(vectors, 24)) return false;
        const auto count = Memory::Read32(vectors + 16);
        if (count == 0 || Memory::Read32(vectors + 20) < 4 ||
            !Memory::Contains(count, 4)) return false;
        Memory::Write32(count, 0); // No limited-use content consumption records.
        for (uint32_t offset = 0; offset < 24; offset += 8) {
            const auto address = Memory::Read32(vectors + offset);
            if (address != 0) Memory::Write32(vectors + offset, address | 0x80000000u);
        }
        Complete(cpu, request, 0, asynchronous);
        return true;
    }
    if (command == ioctlv && fd == kEsFd && esOpen && Ben10DiscEsIoctlv(request)) {
        Complete(cpu, request, 0, asynchronous);
        return true;
    }
    constexpr uint32_t esGetTitleDirectory = 0x1d;
    constexpr uint32_t esGetTitleId = 0x20;
    if (command == ioctlv && fd == kEsFd && esOpen &&
        (argument == esGetTitleDirectory || argument == esGetTitleId)) {
        const auto inputCount = argument == esGetTitleDirectory ? 1u : 0u;
        const auto vectors = Memory::Read32(request + 24);
        if (Memory::Read32(request + 16) != inputCount || Memory::Read32(request + 20) != 1 ||
            vectors == 0 || !Memory::Contains(vectors, 8 * (inputCount + 1))) return false;
        const auto outVector = vectors + 8 * inputCount;
        const auto out = Memory::Read32(outVector);
        const auto outSize = Memory::Read32(outVector + 4);
        if (out == 0) return false;
        if (argument == esGetTitleDirectory) {
            const auto in = Memory::Read32(vectors);
            if (in == 0 || Memory::Read32(vectors + 4) < 8 || !Memory::Contains(in, 8)) return false;
            const auto title = Memory::Read64(in);
            char directory[32]{};
            const auto size = std::snprintf(directory, sizeof(directory), "/title/%08x/%08x/data",
                                            static_cast<uint32_t>(title >> 32),
                                            static_cast<uint32_t>(title));
            if (size < 0 || static_cast<size_t>(size) >= sizeof(directory) ||
                outSize <= static_cast<uint32_t>(size) ||
                !Memory::Contains(out, static_cast<size_t>(size) + 1)) return false;
            std::memcpy(Memory::GetPointer(out, static_cast<size_t>(size) + 1),
                        directory, static_cast<size_t>(size) + 1);
            Memory::Write32(vectors, in | 0x80000000u);
        } else {
            if (outSize < 8 || !Memory::Contains(out, 8)) return false;
            Memory::Write64(out, kTitleId);
        }
        Memory::Write32(outVector, out | 0x80000000u);
        Complete(cpu, request, 0, asynchronous);
        return true;
    }
    const bool readSysconf = fd == kSysconfFd && sysconfOpen;
    const bool readSettings = fd == kSettingsFd && settingsOpen;
    if (command == kRead && (readSysconf || readSettings)) {
        auto& cursor = readSysconf ? sysconfCursor : settingsCursor;
        const auto* bytes = readSysconf ? sysconf.data() : settings.data();
        const auto fileSize = readSysconf ? sysconf.size() : settings.size();
        const auto size = std::min<size_t>(Memory::Read32(request + 16), fileSize - cursor);
        if (size != 0) {
            if (argument == 0 || !Memory::Contains(argument, size)) return false;
            std::memcpy(Memory::GetPointer(argument, size), bytes + cursor, size);
            cursor += size;
        }
        std::fprintf(stderr, "IOS HLE read %zu bytes from %s\n",
                     size, readSysconf ? "SYSCONF" : "setting.txt");
        Complete(cpu, request, static_cast<uint32_t>(size), asynchronous);
        return true;
    }
    if (command == kClose) {
        if (fd == kImmediateFd && immediateOpen) {
            immediateOpen = false;
        } else if (fd == kEventFd && eventOpen && pendingEvent == 0) {
            eventOpen = false;
        } else if (fd == kSysconfFd && sysconfOpen) {
            sysconfOpen = false;
        } else if (fd == kSettingsFd && settingsOpen) {
            settingsOpen = false;
        } else if (fd == kEsFd && esOpen) {
            esOpen = false;
        } else if (fd == kDiFd && diOpen) {
            diOpen = false;
        } else if (fd == kFsFd && fsOpen) {
            fsOpen = false;
        } else {
            return false;
        }
        Complete(cpu, request, 0, asynchronous);
        return true;
    }
    return false;
}
