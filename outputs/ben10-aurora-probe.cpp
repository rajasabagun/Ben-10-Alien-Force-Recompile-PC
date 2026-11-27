#include <aurora/aurora.h>
#include <dolphin/gx/GXAurora.h>
#include <dolphin/gx/GXVert.h>

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace {
std::vector<uint8_t> ReadTrace(const std::filesystem::path& path) {
    const auto size = std::filesystem::file_size(path);
    if (size == 0 || size > (1u << 20)) throw std::runtime_error("Invalid GX trace size.");
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    std::ifstream file(path, std::ios::binary);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) {
        throw std::runtime_error("Could not read the GX trace.");
    }
    return bytes;
}

size_t PacketLength(const std::vector<uint8_t>& bytes, size_t start) {
    switch (bytes[start]) {
    case 0x48: return 1;
    case 0x08: return 6;
    case 0x61: return 5;
    case 0x10:
        if (bytes.size() - start >= 5 && bytes[start + 1] == 0 && bytes[start + 2] < 16) {
            return 5 + 4 * (1 + bytes[start + 2]);
        }
        break;
    }
    throw std::runtime_error("Trace contains an unsupported GX packet.");
}

void Replay(const std::vector<uint8_t>& bytes) {
    size_t packets = 0;
    size_t deferred = 0;
    for (size_t start = 0; start < bytes.size();) {
        const size_t length = PacketLength(bytes, start);
        if (length > bytes.size() - start) throw std::runtime_error("Incomplete GX packet.");
        // Aurora expects host pointers and lengths for vertex arrays.
        if (bytes[start] == 0x08 && (bytes[start + 1] & 0xf0) == 0xa0) {
            ++deferred;
        } else {
            for (size_t i = start; i < start + length; ++i) GXCmd1u8(bytes[i]);
            ++packets;
        }
        start += length;
    }
    AuroraGXSync();
    std::fprintf(stderr, "Aurora replayed %zu state packets; %zu guest array bindings deferred.\n",
                 packets, deferred);
}
}

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fprintf(stderr, "Usage: ben10-aurora-probe TRACE CACHE_DIRECTORY\n");
        return 1;
    }
    try {
        const auto trace = ReadTrace(argv[1]);
        std::filesystem::create_directories(argv[2]);
        AuroraConfig config{};
        config.appName = "Ben 10 GX diagnostic";
        config.userPath = argv[2];
        config.cachePath = argv[2];
        config.desiredBackend = BACKEND_AUTO;
        config.windowWidth = 640;
        config.windowHeight = 480;
        config.msaa = 1;
        config.startHidden = true;
        config.logLevel = LOG_WARNING;
        const auto info = aurora_initialize(0, nullptr, &config);
        if (info.initializationStatus != AURORA_INITIALIZATION_SUCCESS) {
            throw std::runtime_error(info.initializationError ? info.initializationError :
                                                              "Aurora initialization failed.");
        }
        struct Shutdown { ~Shutdown() { aurora_shutdown(); } } shutdown;
        std::fprintf(stderr, "Aurora graphics backend: %d.\n", int(info.backend));
        aurora_update();
        if (!aurora_begin_frame()) throw std::runtime_error("Aurora could not begin a frame.");
        Replay(trace);
        aurora_end_frame();
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
