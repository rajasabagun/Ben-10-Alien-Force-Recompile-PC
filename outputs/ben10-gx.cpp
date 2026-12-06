#include "guest_abi/guest_abi.h"
#include "ppc_runtime.h"
#include "ben10-gx-check.h"

#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <vector>
#include <stdexcept>
#include <thread>
#include <windows.h>

bool Ben10HasIosReplies();
void Ben10NotifyAuroraViRetrace();
void Ben10ServiceAudioDma(CpuContext*, uint32_t, const char*);
void Ben10WaitForViAudio(CpuContext*, uint32_t);
void Ben10ServiceCheckpointAudio(CpuContext*, uint32_t, const char*);
void Ben10ServiceYieldAudio(CpuContext*, const char*);
void Ben10DrainIosReplies(CpuContext* cpu);

namespace {
constexpr uint32_t kCpBase = 0xcc000000;
constexpr uint32_t kPeBase = 0xcc001000;
constexpr uint32_t kViBase = 0xcc002000;
constexpr uint32_t kPiFifoBase = 0xcc00300c;
constexpr uint16_t kCpIdle = 0x000c;
constexpr uint32_t kFifoAddressMask = 0x1fffffe0;
std::array<uint16_t, 32> cpRegisters{};
std::array<uint16_t, 6> peRegisters{};
std::array<uint16_t, 0x76 / 2> viRegisters{};
std::array<uint32_t, 3> piFifo{};
std::array<uint8_t, 5 + 16 * 4> packet{};
std::vector<uint8_t> fifoBatch;
std::vector<uint8_t> drawPacket;
size_t drawLength = 0;
unsigned drawStride = 0;
size_t submittedDraws = 0;
size_t displayLists = 0;
unsigned displayListDepth = 0;
size_t packetSize = 0;
size_t packetLength = 0;
size_t statePackets = 0;
size_t fifoBytes = 0;
uint32_t viStart = 0;
bool idleDrawDone = false;
std::array<uint8_t, 256> encoderRegisters{};
std::filesystem::path tracePath;
std::vector<uint8_t> trace;
using AuroraSubmit = int (*)(const uint8_t*, size_t, bool);
AuroraSubmit submitToAurora = nullptr;
void (*auroraViNotify)() = nullptr;
unsigned (*vertexSize)(unsigned) = nullptr;
int (*bindDrawArrays)(const uint8_t*, unsigned, const uint8_t* const*, const size_t*) = nullptr;
std::array<const uint8_t*, 16> arrayBases{};
std::array<size_t, 16> arrayAvailable{};
size_t indexedDraws = 0;
unsigned (*bindTexture)(unsigned, const void*, size_t) = nullptr;
unsigned (*loadTlutToAurora)(unsigned, const void*, unsigned, unsigned) = nullptr;
uint32_t tlutAddress = 0;
std::array<uint32_t, 8> textureAddresses{};
std::array<bool, 8> textureDirty{};
size_t textureBindings = 0;
unsigned (*prepareTextureCopy)(const void*, size_t, const uint32_t*, const uint32_t*) = nullptr;
std::array<uint32_t, 4> copySource{}, copyTarget{};
constexpr uint32_t kBpFullMask = 0x00ffffff;
std::array<uint32_t, 256> bpRegisters{};
uint32_t bpWriteMask = kBpFullMask;
uint32_t copyDestination = 0;
size_t textureCopies = 0;
uint32_t backgroundLoader = 0;
unsigned liveDisplayCopies = 0;
bool extendedGx = false;
bool continuousGx = false;
unsigned copyLimit = 0;

bool SubmitToAurora(const uint8_t* data, size_t size, bool present) {
    const int result = submitToAurora(data, size, present);
    if (result == 2) throw Ben10GxCheckComplete{};
    return result == 1;
}

void FlushFifoBatch() {
    if (!fifoBatch.empty() && submitToAurora) {
        if (!SubmitToAurora(fifoBatch.data(), fifoBatch.size(), false)) {
            throw std::runtime_error("Aurora could not submit batched GX state packets.");
        }
        fifoBatch.clear();
    }
}

void QueuePacket() {
    if (submitToAurora) {
        if (fifoBatch.capacity() < 65536) fifoBatch.reserve(65536);
        fifoBatch.insert(fifoBatch.end(), packet.data(), packet.data() + packetSize);
        if (fifoBatch.size() >= 49152) FlushFifoBatch();
    }
}

void SubmitPacket(bool present = false) {
    if (!present) {
        QueuePacket();
        return;
    }
    if (submitToAurora) {
        if (fifoBatch.capacity() < 65536) fifoBatch.reserve(65536);
        fifoBatch.insert(fifoBatch.end(), packet.data(), packet.data() + packetSize);
        const bool ok = SubmitToAurora(fifoBatch.data(), fifoBatch.size(), true);
        fifoBatch.clear();
        if (!ok) throw std::runtime_error("Aurora could not submit the live GX display copy packet.");
    }
}

void RecordPacket(const uint8_t* bytes, size_t length) {
    if (tracePath.empty()) return;
    constexpr size_t limit = 1 << 20;
    if (length > limit - trace.size()) throw std::runtime_error("GX trace exceeded 1 MiB.");
    trace.insert(trace.end(), bytes, bytes + length);
}

[[noreturn]] void StopAtGxWork(uint8_t opcode, const char* detail) {
    std::fprintf(stderr, "GX opcode 0x%02x: %s\n", opcode, detail);
    throw std::runtime_error("GX command requires a graphics backend.");
}

void AcceptByte(uint8_t byte) {
    ++fifoBytes;
    if (!drawPacket.empty()) {
        drawPacket.push_back(byte);
        if (drawPacket.size() == 3) {
            const unsigned count = (unsigned(drawPacket[1]) << 8) | drawPacket[2];
            drawLength = 3 + count * drawStride;
            drawPacket.reserve(drawLength);
        }
        if (drawPacket.size() == drawLength) {
            FlushFifoBatch();
            const int bound = bindDrawArrays ? bindDrawArrays(drawPacket.data(), drawStride, arrayBases.data(), arrayAvailable.data()) : 0;
            if (bound < 0) StopAtGxWork(drawPacket.front(), "indexed draw references an unavailable vertex array");
            if (!SubmitToAurora(drawPacket.data(), drawPacket.size(), false)) {
                throw std::runtime_error("Aurora could not consume the GX draw packet.");
            }
            if (bound > 0 && ++indexedDraws == 1) {
                std::fprintf(stderr, "Completed first indexed GX draw with %d bound arrays.\n", bound);
            }
            if (++submittedDraws == 1) {
                std::fprintf(stderr, "Submitted first live GX draw: opcode=0x%02x stride=%u payload=%zu bytes.\n",
                             drawPacket.front(), drawStride, drawPacket.size() - 3);
            }
            drawPacket.clear();
        }
        return;
    }
    if (packetSize == 0) {
        if (vertexSize && submitToAurora && byte >= 0x80 && byte < 0xc0 && (byte & 0xf8) != 0x88) {
            FlushFifoBatch();
            drawStride = vertexSize(byte & 7);
            if (drawStride == 0) StopAtGxWork(byte, "indexed or empty vertex layout");
            for (unsigned id = 0; bindTexture && id < textureDirty.size(); ++id) {
                if (!textureDirty[id]) continue;
                const uint32_t address = textureAddresses[id];
                constexpr uint32_t mem2End = Memory::kMem2PhysicalBase + 0x04000000;
                const size_t available = address < Memory::kMem1Size ? Memory::kMem1Size - address :
                    address >= Memory::kMem2PhysicalBase && address < mem2End ? mem2End - address : 0;
                if (address && available && bindTexture(id, Memory::GetPointer(address, available), available)) {
                    if (++textureBindings == 1) std::fprintf(stderr, "Bound first GX texture from guest RAM at %08x.\n", address);
                }
                textureDirty[id] = false;
            }
            drawLength = 0;
            drawPacket.push_back(byte);
            return;
        }
        switch (byte) {
        case 0x00: // Padding / NOP.
            return;
        case 0x48: // Invalidate the vertex cache.
            if (submitToAurora) {
                if (fifoBatch.capacity() < 65536) fifoBatch.reserve(65536);
                fifoBatch.push_back(byte);
            }
            RecordPacket(&byte, 1);
            ++statePackets;
            return;
        case 0x08: packetLength = 6; break; // Load one CP register.
        case 0x10: packetLength = 5; break; // XF count and address, then payload.
        case 0x40: packetLength = 9; break; // Call display list.
        case 0x61: packetLength = 5; break; // Load one BP register.
        default: StopAtGxWork(byte, "vertex work, guest-memory access, or an unsupported opcode");
        }
    }

    packet.at(packetSize++) = byte;
    if (packetSize != packetLength) return;
    if (packet[0] == 0x40) {
        const auto readWord = [](const uint8_t* bytes) {
            return (uint32_t(bytes[0]) << 24) | (uint32_t(bytes[1]) << 16) |
                   (uint32_t(bytes[2]) << 8) | bytes[3];
        };
        const auto address = readWord(packet.data() + 1);
        const auto length = readWord(packet.data() + 5);
        if (!submitToAurora || !extendedGx) StopAtGxWork(0x40, "display list requires live graphics");
        if (displayListDepth >= 16 || (address & 31) || (length & 31) ||
            length > 4 * 1024 * 1024 || (length && !Memory::Contains(address, length))) {
            StopAtGxWork(0x40, "invalid or nested display list exceeds limit");
        }
        packetSize = 0;
        if (length == 0) return;
        const auto* commands = Memory::GetPointer(address, length);
        if (displayLists == 0) {
            std::fprintf(stderr, "Decoding first GX display list: address=%08x bytes=%u.\n", address, length);
        }
        ++displayListDepth;
        for (size_t i = 0; i < length; ++i) AcceptByte(commands[i]);
        --displayListDepth;
        if (packetSize || !drawPacket.empty()) StopAtGxWork(0x40, "truncated command in display list");
        if (++displayLists == 1) std::fprintf(stderr, "Completed first GX display list.\n");
        return;
    }
    if (packet[0] == 0x10 && packetLength == 5) {
        const auto count = (uint32_t(packet[1]) << 8) | packet[2];
        if (count > 15) StopAtGxWork(packet[0], "invalid XF load length");
        packetLength += 4 * (count + 1);
        return;
    }
    if (packet[0] == 0x61) {
        const auto reg = packet[1];
        const uint32_t raw = (uint32_t(packet[2]) << 16) | (uint32_t(packet[3]) << 8) | packet[4];
        if (reg == 0xfe) {
            bpWriteMask = raw;
        } else {
            bpRegisters[reg] = (bpRegisters[reg] & ~bpWriteMask) | (raw & bpWriteMask);
            bpWriteMask = kBpFullMask;
        }
        const uint32_t value = bpRegisters[reg];
        const auto kind = reg & 0xfc;
        if (kind == 0x94 || kind == 0xb4 || kind == 0x88 || kind == 0xa8 || kind == 0x84 || kind == 0xa4) {
            const unsigned id = (reg & 3) + ((reg & 0x20) ? 4 : 0);
            if (kind == 0x94 || kind == 0xb4) {
                textureAddresses[id] = value << 5;
            }
            textureDirty[id] = true;
        }
        if (reg == 0x49 || reg == 0x4a) {
            const unsigned offset = reg == 0x49 ? 0 : 2;
            const unsigned bias = reg == 0x4a ? 1 : 0;
            copySource[offset] = (value & 1023) + bias;
            copySource[offset + 1] = ((value >> 10) & 1023) + bias;
        }
        if (reg == 0x4b) {
            copyDestination = value << 5;
        }
        switch (packet[1]) {
        case 0x45: // Draw done after the initialization packets.
            SubmitPacket();
            FlushFifoBatch();
            if (submitToAurora && !SubmitToAurora(nullptr, 0, false)) {
                throw std::runtime_error("Aurora could not drain the GX FIFO for draw-done.");
            }
            idleDrawDone = true;
            packetSize = 0;
            return;
        case 0x64: // TLUT base address in guest RAM (shifted right by 5).
            tlutAddress = (raw & 0x1fffff) << 5;
            SubmitPacket();
            packetSize = 0;
            return;
        case 0x65: { // Trigger TLUT load from guest RAM.
            const unsigned idx = raw & 0x3ff;
            const unsigned entries = ((raw >> 10) & 0x3ff) + 1;
            constexpr uint32_t mem2End = Memory::kMem2PhysicalBase + 0x04000000;
            const size_t available = tlutAddress < Memory::kMem1Size ? Memory::kMem1Size - tlutAddress :
                tlutAddress >= Memory::kMem2PhysicalBase && tlutAddress < mem2End ? mem2End - tlutAddress : 0;
            const size_t byteLength = entries * 2;
            FlushFifoBatch();
            if (loadTlutToAurora && available >= byteLength && tlutAddress) {
                loadTlutToAurora(idx, Memory::GetPointer(tlutAddress, available), 1 /* RGB5A3 */, entries);
            }
            SubmitPacket();
            packetSize = 0;
            return;
        }
        case 0x47: // Draw sync.
        case 0x48: // Draw sync with interrupt.
        case 0x52: // Aurora resolves display copies to its host texture.
            if (reg == 0x52 && submitToAurora && (value & (1u << 14)) != 0) {
                SubmitPacket(true);
                ++liveDisplayCopies;
                if (!continuousGx || liveDisplayCopies <= 5 || liveDisplayCopies % 60 == 0) {
                    std::fprintf(stderr, "Aurora submitted live GX display copy %u.\n", liveDisplayCopies);
                }
                packetSize = 0;
                if (liveDisplayCopies == 2 && !extendedGx) throw Ben10GxCheckComplete{};
                if (extendedGx && !continuousGx && submittedDraws != 0) {
                    std::fprintf(stderr, "Live GX check completed a display copy after %zu draw packets.\n",
                                 submittedDraws);
                    throw Ben10GxCheckComplete{};
                }
                if (copyLimit != 0 && liveDisplayCopies == copyLimit) {
                    if (submittedDraws == 0) throw std::runtime_error("GX soak reached its limit without a draw.");
                    std::fprintf(stderr, "GX soak completed %u display copies and %zu draws.\n",
                                 liveDisplayCopies, submittedDraws);
                    throw Ben10GxCheckComplete{};
                }
                return;
            }
            if (reg == 0x52 && (value & (1u << 14)) == 0 && prepareTextureCopy && copyDestination) {
                constexpr uint32_t mem2End = Memory::kMem2PhysicalBase + 0x04000000;
                const size_t available = copyDestination < Memory::kMem1Size ? Memory::kMem1Size - copyDestination :
                    copyDestination >= Memory::kMem2PhysicalBase && copyDestination < mem2End ? mem2End - copyDestination : 0;
                FlushFifoBatch();
                if (available && prepareTextureCopy(Memory::GetPointer(copyDestination, available), available,
                                                    copySource.data(), copyTarget.data())) {
                    SubmitPacket();
                    if (++textureCopies == 1) std::fprintf(stderr,
                        "Queued first GX EFB texture copy: destination=%08x %ux%u format=%x.\n",
                        copyDestination, copyTarget[0], copyTarget[1], copyTarget[2]);
                    packetSize = 0;
                    return;
                }
                std::fprintf(stderr, "Unsupported GX texture copy: destination=%08x %ux%u format=%x.\n",
                             copyDestination, copyTarget[0], copyTarget[1], copyTarget[2]);
            }
            std::fprintf(stderr, "GX BP register 0x%02x value 0x%02x%02x%02x\n",
                         packet[1], packet[2], packet[3], packet[4]);
            StopAtGxWork(packet[0], "BP command needs rendering or GPU completion");
        }
    }
    // Raw array bases are guest addresses. Aurora expects host bindings.
    if (packet[0] == 0x08 && (packet[1] & 0xf0) == 0xa0) {
        const unsigned slot = packet[1] & 15;
        const uint32_t address = ((uint32_t(packet[2]) << 24) | (uint32_t(packet[3]) << 16) |
                                  (uint32_t(packet[4]) << 8) | packet[5]) & 0x1fffffff;
        constexpr uint32_t mem2End = Memory::kMem2PhysicalBase + 0x04000000;
        const size_t available = address < Memory::kMem1Size ? Memory::kMem1Size - address :
            address >= Memory::kMem2PhysicalBase && address < mem2End ? mem2End - address : 0;
        arrayAvailable[slot] = available;
        arrayBases[slot] = available ? Memory::GetPointer(address, available) : nullptr;
    } else {
        SubmitPacket();
    }
    RecordPacket(packet.data(), packetSize);
    ++statePackets;
    packetSize = 0;
}

void AcceptWord(uint32_t value, unsigned width) {
    for (unsigned i = width; i != 0; --i) {
        AcceptByte(static_cast<uint8_t>(value >> (8 * (i - 1))));
    }
}

uint16_t CpWriteMask(uint32_t offset) {
    if (offset >= 0x20 && offset <= 0x3e && (offset & 1) == 0) {
        return (offset & 2) ? 0x1fff : 0xffe0;
    }
    switch (offset) {
    case 0x02: return 0x003f;
    case 0x06: return 0x0007;
    case 0x0a: return 0x00ff;
    default: return 0;
    }
}
}

void Ben10StoreLockedCache(CpuContext* cpu) {
    constexpr uint32_t cacheBase = 0xe0000000;
    constexpr uint32_t cacheSize = 0x4000;
    constexpr uint32_t lineSize = 32;
    constexpr uint32_t transferSize = 4096;
    const uint32_t destination = cpu->gpr[3] & 0x1fffffe0;
    const uint32_t source = cpu->gpr[4] & ~(lineSize - 1);
    const uint32_t bytes = cpu->gpr[5];
    if (bytes == 0) {
        cpu->gpr[3] = 0;
        return;
    }
    if (source < cacheBase || source >= cacheBase + cacheSize || bytes > cacheBase + cacheSize - source) {
        throw std::runtime_error("Locked-cache store exceeds the Wii cache range.");
    }
    const uint32_t length = (bytes + lineSize - 1) & ~(lineSize - 1);
    std::memmove(Memory::GetPointer(destination, length), Memory::GetPointer(source, length), length);
    cpu->gpr[3] = (length + transferSize - 1) / transferSize;
    static bool logged = false;
    if (!logged) {
        std::fprintf(stderr, "Copied THP pixels from Wii locked cache to guest RAM (%u bytes).\n", length);
        logged = true;
    }
}

void Ben10CompleteIdleGx(CpuContext* cpu, uint32_t stack) {
    if (!idleDrawDone) return;
    idleDrawDone = false;
    CpuContext interrupt = *cpu;
    interrupt.gpr[1] = stack;
    interrupt.gpr[3] = 22; // PE finish interrupt.
    interrupt.gpr[4] = Memory::Read32(0x800000d4);
    InvokeIndirectCpu(0x803924fcu, &interrupt);
    if (!continuousGx || liveDisplayCopies < 5) std::fprintf(stderr, "Delivered GX draw-done.\n");
}

namespace {
struct CThreadSlot {
    void* fiber = nullptr;
    bool active = false;
    bool done = false;
    uint32_t obj = 0;
    uint32_t runFn = 0;
    uint32_t completeFn = 0;
    CpuContext cpu{};
};

void* mainFiber = nullptr;
std::array<CThreadSlot, 8> cthreadSlots{};

void EnsureMainFiber() {
    if (!mainFiber) {
        mainFiber = IsThreadAFiber() ? GetCurrentFiber() : ConvertThreadToFiber(nullptr);
    }
}

bool HasActiveCThreads() {
    for (const auto& s : cthreadSlots) {
        if (s.active && !s.done) return true;
    }
    return false;
}

bool IsRunningInCThreadFiber() {
    if (!mainFiber || !IsThreadAFiber()) return false;
    void* cur = GetCurrentFiber();
    return cur != nullptr && cur != mainFiber;
}

void CALLBACK CThreadFiberEntry(void* param) {
    auto* slot = static_cast<CThreadSlot*>(param);
    Memory::Write8(slot->obj + 812, 1);
    slot->cpu.gpr[3] = slot->obj;
    InvokeIndirectCpu(slot->runFn, &slot->cpu);
    Memory::Write8(slot->obj + 812, 0);
    if (slot->completeFn >= 0x80004000u && slot->completeFn < 0x80500000u) {
        slot->cpu.gpr[3] = slot->obj;
        InvokeIndirectCpu(slot->completeFn, &slot->cpu);
    }
    slot->done = true;
    SwitchToFiber(mainFiber);
}

void PumpLoaderFiber() {
    if (!mainFiber || !IsThreadAFiber() || GetCurrentFiber() != mainFiber) return;
    for (auto& slot : cthreadSlots) {
        if (slot.active && !slot.done && slot.fiber) {
            SwitchToFiber(slot.fiber);
        }
        if (slot.active && slot.done && slot.fiber) {
            DeleteFiber(slot.fiber);
            slot.fiber = nullptr;
            slot.active = false;
            slot.done = false;
        }
    }
}
}

bool Ben10RunStartupLoader(CpuContext* cpu) {
    if (!extendedGx) return false;
    const auto threadObj = cpu->gpr[3];
    if (threadObj > UINT32_MAX - 816 || !Memory::Contains(threadObj, 816)) return false;
    // Every cThread stores its embedded OSThread pointer at +4 pointing to (this + 16).
    if (Memory::Read32(threadObj + 4) != threadObj + 16) return false;
    const auto vtable = Memory::Read32(threadObj);
    if (!Memory::Contains(vtable, 20)) return false;
    const uint32_t runFn = Memory::Read32(vtable + 12);
    const uint32_t completeFn = Memory::Read32(vtable + 16);
    if (runFn < 0x80004000u || runFn >= 0x80500000u) return false;

    EnsureMainFiber();
    PumpLoaderFiber();

    CThreadSlot* target = nullptr;
    for (auto& s : cthreadSlots) {
        if (s.active && s.obj == threadObj) {
            if (!s.done) return true; // Already running cooperatively.
            if (s.fiber) DeleteFiber(s.fiber);
            s = {};
        }
        if (!s.active && !target) target = &s;
    }
    if (!target) throw std::runtime_error("Exceeded maximum concurrent guest cThread fibers.");

    if (runFn == 0x8015fce4u) backgroundLoader = threadObj;
    std::fprintf(stderr, "Starting guest cThread fiber: caller=%08x object=%08x run=%08x.\n",
                 cpu->lr, threadObj, runFn);

    target->obj = threadObj;
    target->runFn = runFn;
    target->completeFn = completeFn;
    target->cpu = *cpu;
    target->cpu.gpr[3] = threadObj;

    // Give each cThread its own dedicated guest PowerPC stack (from cThread+808 bottom & cThread+12 size)
    // so concurrent cutscenes and streaming never corrupt the main thread's guest stack!
    const uint32_t stackBot = Memory::Read32(threadObj + 808);
    const uint32_t stackSz  = Memory::Read32(threadObj + 12);
    if (stackBot >= 0x80000000u && stackSz >= 512 && Memory::Contains(stackBot, stackSz)) {
        const uint32_t sp = ((stackBot + stackSz) & ~15u) - 32;
        Memory::Write32(sp, 0);
        Memory::Write32(sp + 4, 0);
        target->cpu.gpr[1] = sp;
    }

    target->active = true;
    target->done = false;
    target->fiber = CreateFiber(0, CThreadFiberEntry, target);
    if (!target->fiber) throw std::runtime_error("Failed to create guest cThread fiber.");

    if (GetCurrentFiber() == mainFiber) {
        SwitchToFiber(target->fiber);
        PumpLoaderFiber();
    }
    return true;
}
namespace {
struct LoaderWaitFrame {
    uint32_t stack;
    uint32_t link;
    uint32_t sda;
    uint32_t loader;
    std::chrono::steady_clock::time_point deadline;
};
std::vector<LoaderWaitFrame> loaderWaitFrames;
}

bool Ben10YieldLoaderWait(CpuContext* cpu) {
    if (!extendedGx) return false;

    Ben10ServiceYieldAudio(cpu, "cThread yield");
    CpuContext callback = *cpu;
    Ben10DrainIosReplies(&callback);

    // If a worker cThread yields (waiting on DVD stream, cutscene buffer, or audio), switch back to main fiber immediately!
    if (IsRunningInCThreadFiber()) {
        SwitchToFiber(mainFiber);
        return true;
    }

    // Cinematic skip check and profile minimum-load-time polls.
    if (cpu->lr == 0x80193d54 || cpu->lr == 0x80189cbc || cpu->lr == 0x8018a148 ||
        cpu->lr == 0x801a0ed4 || cpu->lr == 0x801a0fb4 || cpu->lr == 0x801a122c) {
        if (HasActiveCThreads()) PumpLoaderFiber();
        return true;
    }

    // Check timeout only if inside tracked gcBackgroundLoader::Wait frame.
    if (!loaderWaitFrames.empty() && cpu->lr == 0x80160be0) {
        if (std::chrono::steady_clock::now() >= loaderWaitFrames.back().deadline) {
            const auto loader = loaderWaitFrames.back().loader;
            std::fprintf(stderr, "Guest loader wait timed out: caller=%08x loader=%08x running=%u.\n",
                         cpu->lr, loader, Memory::Read8(loader + 812));
            throw std::runtime_error("Background loading did not complete after servicing IOS replies.");
        }
    }

    // Pump any active background loader / cutscene stream fibers without 15ms OS sleep stutter!
    if (HasActiveCThreads()) {
        PumpLoaderFiber();
        return true;
    }

    if (cpu->lr == 0x80160be0 || cpu->lr == 0x80193e68 || cpu->lr == 0x8001b188) {
        YieldProcessor();
        return true;
    }
    return true;
}
void Ben10BeginLoaderWait(CpuContext* cpu) {
    loaderWaitFrames.push_back({cpu->gpr[1], cpu->lr, cpu->gpr[13], cpu->gpr[3],
                                std::chrono::steady_clock::now() + std::chrono::seconds(30)});
}

void Ben10CheckLoaderWaitContext(uint32_t stack, uint32_t sda, uint32_t loader) {
    if (loaderWaitFrames.empty()) throw std::runtime_error("Missing guest loader wait frame.");
    const auto frame = loaderWaitFrames.back();
    const auto savedLink = Memory::Contains(frame.stack + 4, 4) ? Memory::Read32(frame.stack + 4) : 0;
    if (frame.stack - 16 == stack && savedLink == frame.link && sda == frame.sda && loader == frame.loader) return;
    std::fprintf(stderr, "Loader wait context changed: stack=%08x/%08x link=%08x/%08x SDA=%08x/%08x object=%08x/%08x.\n",
                 frame.stack - 16, stack, frame.link, savedLink, frame.sda, sda, frame.loader, loader);
    throw std::runtime_error("Guest context was corrupted while waiting for the background loader.");
}
void Ben10CheckLoaderWaitReturn(uint32_t stack, uint32_t sda, uint32_t loader) {
    Ben10CheckLoaderWaitContext(stack, sda, loader);
    loaderWaitFrames.pop_back();
}
void Ben10DeliverViRetrace(CpuContext* cpu, uint32_t stack) {
    if (auroraViNotify) auroraViNotify();
    static auto statsStart = std::chrono::steady_clock::now();
    static unsigned statsRetraces = 0;
    ++statsRetraces;
    if (std::chrono::steady_clock::now() - statsStart >= std::chrono::seconds(2)) {
        static unsigned previousCopies = 0;
        static size_t previousStatsDraws = 0;
        const auto now = std::chrono::steady_clock::now();
        const double seconds = std::chrono::duration<double>(now - statsStart).count();
        std::fprintf(stderr, "Runtime rate: VI %.1f Hz, GX copies %.1f/s, draws %.1f/s.\n",
                     statsRetraces / seconds, (liveDisplayCopies - previousCopies) / seconds,
                     double(submittedDraws - previousStatsDraws) / seconds);
        previousCopies = liveDisplayCopies;
        previousStatsDraws = submittedDraws;
        statsRetraces = 0;
        statsStart = now;
    }
    // Sample the translated caller chain once the startup draw loop goes quiet.
    static size_t previousDraws = 0;
    static unsigned lastDrawCopy = 0;
    static bool reportedQuiet = false;
    if (submittedDraws != previousDraws) {
        previousDraws = submittedDraws;
        lastDrawCopy = liveDisplayCopies;
        reportedQuiet = false;
    }
    if (continuousGx && previousDraws != 0 && !reportedQuiet && liveDisplayCopies - lastDrawCopy >= 30) {
        reportedQuiet = true;
        std::fprintf(stderr, "GX idle after copy %u, last draw at copy %u; guest return chain: %08x",
                     liveDisplayCopies, lastDrawCopy, cpu->lr);
        uint32_t frame = stack;
        for (unsigned depth = 0; depth < 16 && Memory::Contains(frame, 8); ++depth) {
            const auto parent = Memory::Read32(frame);
            if (parent <= frame || !Memory::Contains(parent, 8)) break;
            std::fprintf(stderr, " %08x", Memory::Read32(parent + 4));
            frame = parent;
        }
        std::fputc('\n', stderr);
        if (backgroundLoader != 0) {
            std::fprintf(stderr, "Background loader running flag at idle: %u\n",
                         Memory::Read8(backgroundLoader + 812));
        }
    }
    // This boot-only pump delivers one field through the SDK's VI handler.
    PumpLoaderFiber();
    Ben10WaitForViAudio(cpu, stack);
    const auto counter = cpu->gpr[13] - 23092;
    const auto previous = Memory::Read32(counter);
    viRegisters[0x30 / 2] |= 0x8000;
    CpuContext interrupt = *cpu;
    interrupt.gpr[1] = stack;
    interrupt.gpr[3] = 24; // VI interrupt.
    interrupt.gpr[4] = Memory::Read32(0x800000d4);
    InvokeIndirectCpu(0x803820a4u, &interrupt);
    Ben10ServiceAudioDma(cpu, stack, "video retrace completion");
    if (Memory::Read32(counter) == previous) {
        throw std::runtime_error("VI retrace handler did not advance the guest counter.");
    }
    if (!continuousGx || liveDisplayCopies < 5) {
        std::fprintf(stderr, "Delivered VI retrace %u.\n", Memory::Read32(counter));
    }
}

void Ben10SetGxTracePath(const std::filesystem::path& path) { tracePath = path; }

void Ben10SetAuroraSubmit(AuroraSubmit submit) { submitToAurora = submit; }
void Ben10SetAuroraViNotify(void (*notify)()) { auroraViNotify = notify; }
void Ben10SetAuroraArrayBinding(int (*bind)(const uint8_t*, unsigned, const uint8_t* const*, const size_t*)) { bindDrawArrays = bind; }
void Ben10SetAuroraVertexSize(unsigned (*size)(unsigned)) { vertexSize = size; }
void Ben10TrackTexCopySource(CpuContext* cpu) {
    copySource = {cpu->gpr[3] & 0xffff, cpu->gpr[4] & 0xffff, cpu->gpr[5] & 0xffff, cpu->gpr[6] & 0xffff};
}

void Ben10TrackTexCopyDestination(CpuContext* cpu) {
    copyTarget = {cpu->gpr[3] & 0xffff, cpu->gpr[4] & 0xffff, cpu->gpr[5], cpu->gpr[6] & 0xff};
}

void Ben10SetAuroraTextureCopy(unsigned (*prepare)(const void*, size_t, const uint32_t*, const uint32_t*)) {
    prepareTextureCopy = prepare;
}
void Ben10SetAuroraTextureBinding(unsigned (*bind)(unsigned, const void*, size_t)) { bindTexture = bind; }
void Ben10SetAuroraLoadTlut(unsigned (*load)(unsigned, const void*, unsigned, unsigned)) { loadTlutToAurora = load; }
void Ben10SetExtendedGx(bool enabled) { extendedGx = enabled; }
void Ben10SetContinuousGx(bool continuous, unsigned limit) {
    continuousGx = continuous;
    copyLimit = limit;
}

bool Ben10CheckBootSleep(CpuContext* cpu) {
    if (!extendedGx) return false;
    constexpr uint32_t semaphoreWaitReturn = 0x80373de8;
    constexpr uint32_t videoQueue = 0x8049d49c;
    if (cpu->lr == semaphoreWaitReturn && cpu->gpr[3] == videoQueue && idleDrawDone) {
        Ben10CompleteIdleGx(cpu, cpu->gpr[1]);
        if (Memory::Read32(videoQueue - 4) != 0) return true;
    }
    if (Ben10HasIosReplies()) {
        Ben10DrainIosReplies(cpu);
        return true;
    }
    if (IsRunningInCThreadFiber()) {
        SwitchToFiber(mainFiber);
        return true;
    }
    if (HasActiveCThreads()) {
        PumpLoaderFiber();
        return true;
    }
    std::fprintf(stderr, "Guest thread sleep: LR=%08x queue=%08x\n", cpu->lr, cpu->gpr[3]);
    throw std::runtime_error("Guest thread sleep requires an interrupt or scheduler backend.");
}

bool Ben10WriteVideoEncoder(CpuContext* cpu) {
    const auto device = cpu->gpr[3];
    const auto address = cpu->gpr[4];
    const auto length = cpu->gpr[5];
    if (device != 0xe0 || length == 0 || length > 257 || address == 0 ||
        !Memory::Contains(address, length)) return false;
    const auto* bytes = Memory::GetPointer(address, length);
    auto reg = bytes[0];
    for (uint32_t i = 1; i < length; ++i) encoderRegisters[reg++] = bytes[i];
    cpu->gpr[3] = 1; // AV encoder acknowledged the write.
    return true;
}

void Ben10ReportGxStartup() {
    if (fifoBytes == 0) return;
    std::fprintf(stderr, "GX decoded %zu state packets and %zu FIFO bytes.\n", statePackets, fifoBytes);
    if (liveDisplayCopies != 0 || submittedDraws != 0) {
        std::fprintf(stderr, "GX submitted %u display copies and %zu draw packets before stopping.\n",
                     liveDisplayCopies, submittedDraws);
    }
    if (!tracePath.empty()) {
        std::ofstream stream(tracePath, std::ios::binary | std::ios::trunc);
        if (stream.write(reinterpret_cast<const char*>(trace.data()), trace.size())) {
            std::fprintf(stderr, "Saved %zu bytes of complete GX state packets.\n", trace.size());
        } else {
            std::fprintf(stderr, "Could not save the GX trace.\n");
        }
    }
}

bool Ben10GxRead16(uint32_t address, uint16_t& value) {
    const auto viOffset = address - kViBase;
    if (viOffset < viRegisters.size() * 2 && !(viOffset & 1)) {
        value = viRegisters[viOffset / 2];
        if (viOffset == 0x2c || viOffset == 0x2e) {
            // Approximate the NTSC scan position from the Wii time base.
            constexpr uint32_t ticksPerLine = 3861;
            constexpr uint32_t linesPerField = 263;
            const auto elapsed = PPC_Mftb() - viStart;
            const auto line = 1 + (elapsed / ticksPerLine) % linesPerField;
            const auto dot = 1 + (elapsed % ticksPerLine) * 858 / ticksPerLine;
            value = static_cast<uint16_t>(viOffset == 0x2c ? line : dot);
        }
        return true;
    }
    const auto peOffset = address - kPeBase;
    if (peOffset < peRegisters.size() * 2 && !(peOffset & 1)) {
        value = peRegisters[peOffset / 2];
        return true;
    }
    const auto offset = address - kCpBase;
    if (offset == 0) {
        value = kCpIdle;
        return true;
    }
    if (offset == 4) {
        value = 0;
        return true;
    }
    if (!CpWriteMask(offset)) return false;
    value = cpRegisters[offset / 2];
    return true;
}

bool Ben10GxWrite16(uint32_t address, uint16_t value) {
    const auto viOffset = address - kViBase;
    if (viOffset < viRegisters.size() * 2 && !(viOffset & 1)) {
        if (viOffset == 2) {
            if (value & 2u) {
                for (unsigned offset = 0x30; offset <= 0x3c; offset += 4) {
                    viRegisters[offset / 2] = 0;
                }
            }
            if ((value & 1u) && !(viRegisters[1] & 1u)) viStart = PPC_Mftb();
            value &= ~2u; // The reset command self-clears.
        }
        viRegisters[viOffset / 2] = value;
        return true;
    }
    const auto peOffset = address - kPeBase;
    if (peOffset < peRegisters.size() * 2 && !(peOffset & 1)) {
        peRegisters[peOffset / 2] = peOffset == 0x0a ? value & 3u : value;
        return true;
    }
    const auto offset = address - kCpBase;
    if (offset == 4) return true; // The initial FIFO has no pending watermark or metric state.
    const auto mask = CpWriteMask(offset);
    if (!mask) return false;
    cpRegisters[offset / 2] = value & mask;
    return true;
}

bool Ben10GxRead32(uint32_t address, uint32_t& value) {
    const auto offset = address - kPiFifoBase;
    if (offset >= 12 || (offset & 3)) return false;
    value = piFifo[offset / 4];
    return true;
}

bool Ben10GxWrite32(uint32_t address, uint32_t value) {
    const auto offset = address - kPiFifoBase;
    if (offset >= 12 || (offset & 3)) return false;
    piFifo[offset / 4] = value & kFifoAddressMask;
    return true;
}

extern "C" void GX_HLE_FIFO_Write8(uint8_t value) { AcceptByte(value); }
extern "C" void GX_HLE_FIFO_Write16(uint16_t value) { AcceptWord(value, 2); }
extern "C" void GX_HLE_FIFO_Write32(uint32_t value) { AcceptWord(value, 4); }
extern "C" void GX_HLE_FIFO_WriteFloat(float value) { AcceptWord(std::bit_cast<uint32_t>(value), 4); }
extern "C" void GX_HLE_FIFO_WriteBurst(const uint8_t* bytes, uint32_t length) {
    for (uint32_t i = 0; i < length; ++i) AcceptByte(bytes[i]);
}
