#include <array>
#include <cstdint>

namespace {
constexpr uint32_t kSiBase = 0xcd006400;
constexpr uint32_t kPoll = 0x30;
constexpr uint32_t kControl = 0x34;
constexpr uint32_t kStatus = 0x38;
constexpr uint32_t kClock = 0x3c;
constexpr uint32_t kBuffer = 0x80;
constexpr uint32_t kTransferComplete = 0x80000000;
constexpr uint32_t kCommunicationError = 0x20000000;
constexpr uint32_t kNoResponseChannel0 = 0x08000000;

std::array<uint32_t, 12> channelRegisters{};
std::array<uint32_t, 32> buffer{};
uint32_t poll = 492u << 16;
uint32_t control = 0;
uint32_t status = 0;
uint32_t clockLock = 0;

uint32_t* Register(uint32_t offset) {
    if ((offset & 3) != 0) return nullptr;
    if (offset < kPoll) return &channelRegisters[offset / 4];
    if (offset >= kBuffer && offset < kBuffer + 4 * buffer.size()) {
        return &buffer[(offset - kBuffer) / 4];
    }
    switch (offset) {
    case kPoll: return &poll;
    case kControl: return &control;
    case kStatus: return &status;
    case kClock: return &clockLock;
    default: return nullptr;
    }
}
}

bool Ben10SiRead32(uint32_t address, uint32_t& value) {
    const auto* reg = Register(address - kSiBase);
    if (!reg) return false;
    value = *reg;
    return true;
}

bool Ben10SiWrite32(uint32_t address, uint32_t value) {
    const auto offset = address - kSiBase;
    auto* reg = Register(offset);
    if (!reg) return false;
    switch (offset) {
    case kControl: {
        constexpr uint32_t writable = 0x487f7f06;
        const uint32_t pending = control & kTransferComplete & ~value;
        control = (control & kCommunicationError) | pending | (value & writable);
        if (value & 1u) {
            // There are no devices attached to the four GameCube SI channels.
            const auto channel = (value >> 1) & 3u;
            status |= kNoResponseChannel0 >> (8 * channel);
            control |= kTransferComplete | kCommunicationError;
        }
        return true;
    }
    case kStatus:
        status &= ~(value & 0x0f0f0f0f);
        return true;
    case kClock:
        clockLock = value & 1u;
        return true;
    default:
        *reg = value;
        return true;
    }
}
