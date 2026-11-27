#include "memory.h"

#include <array>
#include <cstdint>
#include <cstdio>

namespace {
constexpr uint32_t kExiBase = 0xcd006800;
constexpr uint32_t kChannelStride = 20;
constexpr uint32_t kTransferComplete = 8;
constexpr uint32_t kChipSelectMask = 0x380;
constexpr uint32_t kIplSelect = 0x100;
constexpr uint32_t kSramBase = 0x800000;

struct Channel {
    uint32_t status;
    uint32_t writableBits;
    uint32_t pendingBits;
    uint32_t dmaAddress = 0;
    uint32_t dmaLength = 0;
    uint32_t immediate = 0;
};

Channel channels[] = {
    {0x0800, 0x27f5, 0x080a},
    {0x0880, 0x07f5, 0x080a},
    {0x0000, 0x03f5, 0x000a},
};

auto sram = [] {
    std::array<uint8_t, 0x44> bytes{};
    bytes[0x17] = 0x2c; // English, stereo, initial setup complete.
    bytes[0x05] = 0x2c; // Additive checksum of the settings.
    bytes[0x06] = 0xff;
    bytes[0x07] = 0xd0;
    return bytes;
}();
uint32_t iplCommand = 0;
unsigned commandBytes = 0;
size_t iplCursor = 0;
uint8_t uartControl = 0;

Channel* FindChannel(uint32_t address, uint32_t& reg) {
    const auto offset = address - kExiBase;
    if (offset >= kChannelStride * std::size(channels) || (offset & 3)) return nullptr;
    reg = offset % kChannelStride;
    return &channels[offset / kChannelStride];
}

bool TransferIplByte(bool write, uint8_t& data) {
    if (commandBytes < 4) {
        if (!write) return false;
        iplCommand = (iplCommand << 8) | data;
        ++commandBytes;
        return true;
    }
    const auto address = (iplCommand >> 6) & 0x1ffffff;
    if (address >= kSramBase && address < kSramBase + sram.size()) {
        auto& byte = sram[(address - kSramBase + iplCursor++) % sram.size()];
        if (write) byte = data;
        else data = byte;
        return true;
    }
    if (address == 0xc00000) {
        if (write) uartControl = data;
        else data = uartControl;
        return true;
    }
    if (address == 0xc00004) {
        if (!write) data = 0; // Empty transmit queue.
        return true;
    }
    // Barnacle probes the diagnostic UART. This build has no serial accessory.
    if (address >= 0x800400 && address < 0x800450) {
        if (!write) data = 0;
        return true;
    }
    std::fprintf(stderr, "Unsupported EXI IPL command %08x (address %08x)\n", iplCommand, address);
    return false;
}

bool Transfer(Channel& channel, uint32_t control) {
    if (!(control & 1u)) return true;
    const auto select = channel.status & kChipSelectMask;
    const auto direction = (control >> 2) & 3u;
    if (!select || (select & (select - 1)) || direction > 1) return false;
    const bool write = direction == 1;
    const bool ipl = &channel == &channels[0] && select == kIplSelect;
    if (control & 2u) {
        if (!ipl || commandBytes != 4 ||
            ((iplCommand >> 6) & 0x1ffffff) - kSramBase >= sram.size() ||
            channel.dmaLength > sram.size()) return false;
        if (channel.dmaLength != 0) {
            auto* ram = Memory::GetPointer(channel.dmaAddress, channel.dmaLength);
            for (uint32_t i = 0; i < channel.dmaLength; ++i) {
                TransferIplByte(write, ram[i]);
            }
        }
    } else {
        const auto length = ((control >> 4) & 3u) + 1;
        uint32_t result = 0;
        for (uint32_t i = 0; i < length; ++i) {
            const auto shift = 24 - 8 * i;
            auto byte = static_cast<uint8_t>(write ? channel.immediate >> shift : 0);
            if (ipl && !TransferIplByte(write, byte)) return false;
            result |= static_cast<uint32_t>(byte) << shift;
        }
        if (!write) channel.immediate = result;
    }
    channel.status |= kTransferComplete;
    return true;
}
}

bool Ben10ExiRead32(uint32_t address, uint32_t& value) {
    uint32_t reg;
    const auto* channel = FindChannel(address, reg);
    if (!channel) return false;
    switch (reg) {
    case 0: value = channel->status; return true;
    case 4: value = channel->dmaAddress; return true;
    case 8: value = channel->dmaLength; return true;
    case 12: value = 0; return true; // Transfers complete synchronously.
    case 16: value = channel->immediate; return true;
    default: return false;
    }
}

bool Ben10ExiWrite32(uint32_t address, uint32_t value) {
    uint32_t reg;
    auto* channel = FindChannel(address, reg);
    if (!channel) return false;
    switch (reg) {
    case 0:
        if (channel == &channels[0] && (value & kChipSelectMask) == kIplSelect &&
            (channel->status & kChipSelectMask) != kIplSelect) {
            iplCommand = 0;
            commandBytes = 0;
            iplCursor = 0;
        }
        channel->status = (value & channel->writableBits) |
                          (channel->status & channel->pendingBits & ~value);
        return true;
    case 4: channel->dmaAddress = value; return true;
    case 8: channel->dmaLength = value; return true;
    case 12: return Transfer(*channel, value);
    case 16: channel->immediate = value; return true;
    default: return false;
    }
}


