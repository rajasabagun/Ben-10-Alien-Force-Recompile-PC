#include "memory.h"
#include "ppc_runtime.h"
#include "timebase_contract.h"
#include "guest_abi/guest_abi.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>
#include <windows.h>
#include <mmsystem.h>

bool Ben10MixAxCommands(uint32_t address, uint32_t words, uint32_t microcodeHash, uint32_t& pcmAddress);

namespace AxDspHle {
uint32_t HashEctorGuest(uint32_t address, uint32_t length);
}

namespace {
// Wii SDK boot uses the DSP init mailbox and polls ARAM transfer completion.
constexpr uint32_t kMailboxToDspHigh = 0xcc005000;
constexpr uint32_t kMailboxToDspLow = 0xcc005002;
constexpr uint32_t kMailboxFromDspHigh = 0xcc005004;
constexpr uint32_t kMailboxFromDspLow = 0xcc005006;
constexpr uint32_t kControl = 0xcc00500a;
constexpr uint32_t kAramInfo = 0xcc005012;
constexpr uint32_t kDmaRamAddress = 0xcc005020;
constexpr uint32_t kDmaAramAddress = 0xcc005024;
constexpr uint32_t kDmaCount = 0xcc005028;
constexpr uint32_t kAudioDmaHigh = 0xcc005030;
constexpr uint32_t kAudioDmaLow = 0xcc005032;
constexpr uint32_t kAudioDmaControl = 0xcc005036;
constexpr uint32_t kAudioDmaBlocksLeft = 0xcc00503a;
constexpr uint16_t kAudioDmaEnable = 0x8000;
constexpr uint16_t kAudioDmaBlocks = 0x7fff;
constexpr uint32_t kAudioControl = 0xcd006c00;
constexpr uint32_t kAudioVolume = 0xcd006c04;
constexpr uint32_t kAudioSampleCounter = 0xcd006c08;
constexpr uint32_t kAudioInterruptTiming = 0xcd006c0c;
constexpr uint32_t kAudioPlaying = 1u;
constexpr uint32_t kAudioCounterReset = 0x20u;
constexpr uint32_t kAudioControlMask = 0x57u;
constexpr uint16_t kReset = 0x0001;
constexpr uint16_t kHalt = 0x0004;
constexpr uint16_t kAramInterrupt = 0x0020;
constexpr uint16_t kInterruptFlags = 0x00a8;
constexpr uint16_t kInterruptMasks = 0x0150;
constexpr uint16_t kInitCode = 0x0400;
constexpr uint16_t kInit = 0x0800;
constexpr uint32_t kInitReply = 0x80544348;
constexpr uint32_t kDmaAddressMask = 0x03ffffe0;
constexpr uint32_t kDmaToRam = 0x80000000;

uint16_t control = kHalt | kInit;
uint16_t aramInfo = 0;
uint32_t initCodeStart = 0;
uint32_t mailbox = 0;
uint16_t outboundHigh = 0;
size_t dspBootWord = 0;
bool dspBooting = false;
bool dspTaskReady = false;
bool dspTaskStarted = false;
uint16_t audioDmaHigh = 0;
uint16_t audioDmaLow = 0;
uint16_t audioDmaControl = 0;
bool audioDmaCompleting = false;
unsigned audioCompletions = 0;
using AudioClock = std::chrono::steady_clock;
AudioClock::time_point lastAudioService{};
const char* lastAudioCheckpoint = nullptr;
uint64_t audioFrameCredit = 0;
uint32_t scheduledAudioRate = 0;
uint64_t audioCatchupClamps = 0;
std::chrono::microseconds longestAudioServiceGap{};
uint16_t axCommandWords = 0;
uint32_t axPcmAddress = UINT32_MAX;
bool axYieldPending = false;
uint32_t dspIramAddress = 0;
uint32_t dspMicrocodeHash = 0;
constexpr uint32_t dspBootCommands[] = {
    0x80f3a001, 0x80f3c002, 0x80f3a002, 0x80f3b002, 0x80f3d001,
};
uint32_t ramAddress = 0;
uint32_t aramAddress = 0;
uint32_t audioControl = 0x42u; // 48 kHz streaming rate, 32 kHz DMA rate.
uint32_t audioVolume = 0;
uint32_t audioInterruptTiming = 0;
uint32_t audioSamples = 0;
uint32_t audioClockStart = 0;
uint64_t audioFraction = 0;

void UpdateAudioClock() {
    const uint32_t now = PPC_Mftb();
    if (audioControl & kAudioPlaying) {
        constexpr uint64_t clockHz = TimeBaseContract::kTicksPerSecond;
        const uint64_t rate = (audioControl & 2) ? 48000 : 32000;
        const uint32_t elapsed = now - audioClockStart;
        const uint64_t fraction = (elapsed % clockHz) * rate + audioFraction;
        audioSamples += static_cast<uint32_t>((elapsed / clockHz) * rate + fraction / clockHz);
        audioFraction = fraction % clockHz;
    }
    audioClockStart = now;
}

bool AudioPlaybackEnabled() {
    // Enabled by default for full gameplay audio without requiring manual env var toggling.
    static const bool enabled = [] {
        wchar_t buf[2]{};
        if (GetEnvironmentVariableW(L"BEN10_AUDIO", buf, 2) > 0 && buf[0] == L'0') return false;
        return true;
    }();
    return enabled;
}

bool MovieAudioActive() {
    // THPSimpleAudioStart and THPSimpleAudioStop set this flag in the guest player.
    constexpr uint32_t thpAudioPlaying = 0x8049d625;
    return Memory::Contains(thpAudioPlaying, 1) && Memory::Read8(thpAudioPlaying) != 0;
}

bool AudioClockEnabled() {
    return AudioPlaybackEnabled() || MovieAudioActive();
}

class WindowsAudio {
public:
    ~WindowsAudio() { Close(); }

    void Finish() {
        if (submitted != 0) {
            std::fprintf(stderr, "Windows audio summary: %llu buffers queued, %llu queue underruns, %llu buffers dropped, %u ms final prebuffer, %llu catch-up limits, %lld ms longest service gap.\n",
                         static_cast<unsigned long long>(submitted),
                         static_cast<unsigned long long>(underruns),
                         static_cast<unsigned long long>(dropped), prebufferMs,
                         static_cast<unsigned long long>(audioCatchupClamps),
                         static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                             longestAudioServiceGap).count()));
        }
        Close();
    }

    void Submit(uint32_t source, unsigned bytes, uint32_t rate, bool fromAx) {
        if (rate != sampleRate) {
            Close();
            sampleRate = rate;
            const WAVEFORMATEX format{WAVE_FORMAT_PCM, 2, rate, rate * 4, 4, 16, 0};
            const MMRESULT result = waveOutOpen(&device, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL);
            if (result == MMSYSERR_NOERROR) {
                std::fprintf(stderr, "Windows audio opened at %u Hz.\n", rate);
                BeginBuffering();
            } else {
                device = nullptr;
                std::fprintf(stderr, "Windows audio could not open (error %u).\n", result);
            }
        }
        if (!device) return;

        if (!buffering && !std::any_of(slots.begin(), slots.end(), [](const auto& item) {
                return (item.header.dwFlags & WHDR_INQUEUE) != 0;
            })) {
            if (submitted != 0) {
                ++underruns;
                prebufferMs = std::min(prebufferMs + 12u, 96u);
            }
            BeginBuffering();
        }

        Slot& slot = slots[next];
        if (slot.header.dwFlags & WHDR_INQUEUE) {
            ++dropped;
            return;
        }
        if (slot.header.dwFlags & WHDR_PREPARED) {
            if (waveOutUnprepareHeader(device, &slot.header, sizeof(WAVEHDR)) != MMSYSERR_NOERROR) return;
        }
        slot.samples.resize(bytes / 2);
        bool nonzero = false;
        for (unsigned i = 0; i < bytes; i += 4) {
            // Wii DMA stores right then left. Windows PCM stores left then right.
            slot.samples[i / 2] = Memory::Read16(source + i + 2);
            slot.samples[i / 2 + 1] = Memory::Read16(source + i);
            nonzero |= slot.samples[i / 2] != 0 || slot.samples[i / 2 + 1] != 0;
        }
        slot.header = {};
        slot.header.lpData = reinterpret_cast<char*>(slot.samples.data());
        slot.header.dwBufferLength = bytes;
        MMRESULT result = waveOutPrepareHeader(device, &slot.header, sizeof(WAVEHDR));
        if (result == MMSYSERR_NOERROR) result = waveOutWrite(device, &slot.header, sizeof(WAVEHDR));
        if (result != MMSYSERR_NOERROR) {
            std::fprintf(stderr, "Windows audio submission failed (error %u).\n", result);
            Close();
            return;
        }
        ++submitted;
        if (buffering) {
            bufferedFrames += bytes / 4;
            if (bufferedFrames >= sampleRate * prebufferMs / 1000) {
                if (waveOutRestart(device) != MMSYSERR_NOERROR) {
                    std::fprintf(stderr, "Windows audio could not restart after buffering.\n");
                    Close();
                    return;
                }
                buffering = false;
            }
        }
        if (!loggedSubmission) {
            std::fprintf(stderr, "Windows audio queued the first PCM buffer.\n");
            loggedSubmission = true;
        }
        if (nonzero && !loggedSound) {
            std::fprintf(stderr, "Windows audio queued nonzero game PCM (%u stereo frames).\n", bytes / 4);
            loggedSound = true;
        }
        if (nonzero && fromAx && !loggedAxSound) {
            std::fprintf(stderr, "Windows audio queued nonzero AX PCM (%u stereo frames).\n", bytes / 4);
            loggedAxSound = true;
        }
        next = (next + 1) % slots.size();
    }

private:
    void BeginBuffering() {
        bufferedFrames = 0;
        buffering = waveOutPause(device) == MMSYSERR_NOERROR;
    }

    void Close() {
        if (!device) return;
        waveOutReset(device);
        for (auto& slot : slots) {
            if (slot.header.dwFlags & WHDR_PREPARED) {
                waveOutUnprepareHeader(device, &slot.header, sizeof(WAVEHDR));
            }
            slot.header = {};
        }
        waveOutClose(device);
        device = nullptr;
        next = 0;
        buffering = false;
    }

    struct Slot {
        WAVEHDR header{};
        std::vector<uint16_t> samples;
    };
    std::array<Slot, 80> slots{};
    HWAVEOUT device = nullptr;
    uint32_t sampleRate = 0;
    size_t next = 0;
    uint32_t bufferedFrames = 0;
    unsigned prebufferMs = 36;
    uint64_t submitted = 0;
    uint64_t underruns = 0;
    uint64_t dropped = 0;
    bool buffering = false;
    bool loggedSubmission = false;
    bool loggedSound = false;
    bool loggedAxSound = false;
};

WindowsAudio& AudioOutput() {
    static WindowsAudio output;
    return output;
}

bool AudioDmaProbeEnabled() {
    static const bool enabled = GetEnvironmentVariableW(L"BEN10_PROBE_AUDIO_DMA", nullptr, 0) != 0;
    return enabled;
}

void TraceDspMicrocode(uint32_t size) {
    dspMicrocodeHash = AxDspHle::HashEctorGuest(dspIramAddress, size);
    std::fprintf(stderr, "AX DSP microcode: address=%08x bytes=%u ector=%08x.\n",
                 dspIramAddress, size, dspMicrocodeHash);
}

void TraceAxCommandList(uint32_t address, unsigned words) {
    // Wii AX command layout with a volume word on OUTPUT and OUTPUT_DPL2.
    constexpr unsigned arguments[] = {2, 2, 2, 2, 2, 5, 5, 5, 13, 13, 4, 5, 5, 8, 0};
    for (unsigned offset = 0; offset < words;) {
        const uint16_t opcode = Memory::Read16(address + 2 * offset++);
        if (opcode == 0x0e) return;
        if (opcode >= std::size(arguments) || arguments[opcode] > words - offset) {
            std::fprintf(stderr, "AX command list has an invalid opcode or length at word %u.\n", offset - 1);
            return;
        }
        const auto operand = [&](unsigned index) { return Memory::Read16(address + 2 * (offset + index)); };
        if (opcode == 0x04) {
            uint32_t pb = (uint32_t(operand(0)) << 16) | operand(1);
            unsigned voices = 0;
            unsigned active = 0;
            while (pb && voices < 256 && !(pb & 1) && Memory::Contains(pb, 18)) {
                ++voices;
                active += Memory::Read16(pb + 16) == 1;
                pb = Memory::Read32(pb);
            }
            std::fprintf(stderr, "AX PROCESS: %u active voices across %u parameter blocks%s.\n",
                         active, voices, pb ? " (incomplete chain)" : "");
        }
        if (opcode == 0x0b || opcode == 0x0c) {
            const uint32_t pcm = ((uint32_t(operand(3)) << 16) | operand(4)) & 0x1fffffff;
            const uint32_t dma = (uint32_t(audioDmaHigh) << 16) | audioDmaLow;
            std::fprintf(stderr, "AX OUTPUT: PCM=%08x DMA=%08x.\n", pcm, dma);
        }
        offset += arguments[opcode];
    }
    std::fprintf(stderr, "AX command list has no END opcode.\n");
}

bool IsAudioClockRegister(uint32_t address) {
    return address == 0xcd800180 || address == 0xcd8001cc || address == 0xcd8001d0;
}

void WriteControl(uint16_t value) {
    const bool startInit = (control & kInit) && !(value & (kInit | kReset));
    const uint16_t pending = control & kInterruptFlags & ~value;
    control = pending | (value & (kHalt | kInit | kInterruptMasks)) | (control & kInitCode);
    if (value & kReset) {
        control &= ~kInitCode;
        mailbox = 0;
        audioDmaControl = 0;
        audioFrameCredit = 0;
        lastAudioService = {};
        axPcmAddress = UINT32_MAX;
    } else if (startInit) {
        control |= kInitCode;
        initCodeStart = PPC_Mftb();
        mailbox = kInitReply;
    }
}
}

namespace {
void CompleteAudioDma(CpuContext* cpu, uint32_t stack, uint32_t rate) {
    const uint32_t source = (uint32_t(audioDmaHigh) << 16) | audioDmaLow;
    const unsigned length = (audioDmaControl & kAudioDmaBlocks) * 32;
    if (!length || !Memory::Contains(source, length)) {
        throw std::runtime_error("Audio DMA probe found an invalid buffer.");
    }

    static bool loggedSound = false;
    ++audioCompletions;
    const bool trace = AudioDmaProbeEnabled() && audioCompletions <= 64;
    if (trace || !loggedSound) {
        size_t nonzero = 0;
        for (unsigned i = 0; i < length; i += 2) nonzero += Memory::Read16(source + i) != 0;
        if (trace || nonzero) {
            std::fprintf(stderr, "Audio DMA probe %u: %08x, %zu/%u nonzero PCM samples.\n",
                         audioCompletions, source, nonzero, length / 2);
        }
        loggedSound |= nonzero != 0;
    }
    if (AudioClockEnabled()) {
        const bool fromAx = source == axPcmAddress;
        if (fromAx) axPcmAddress = UINT32_MAX;
        AudioOutput().Submit(source, length, rate, fromAx);
    }
    control |= 0x0008; // Audio DMA interrupt pending.
    CpuContext interrupt = *cpu;
    interrupt.gpr[1] = stack;
    interrupt.gpr[3] = 5;
    interrupt.gpr[4] = Memory::Read32(0x800000d4);
    struct CompletionScope {
        CompletionScope() { audioDmaCompleting = true; }
        ~CompletionScope() { audioDmaCompleting = false; }
    } completion;
    InvokeIndirectCpu(0x80386ca0u, &interrupt);
    if (trace) std::fprintf(stderr, "Audio DMA completion callback returned.\n");
    if (axYieldPending) {
        axYieldPending = false;
        mailbox = 0xdcd10002;
        control |= 0x80;
        interrupt = *cpu;
        interrupt.gpr[1] = stack;
        interrupt.gpr[3] = 7;
        interrupt.gpr[4] = Memory::Read32(0x800000d4);
        InvokeIndirectCpu(0x8038eb9cu, &interrupt);
        if (trace) std::fprintf(stderr, "AX DSP yield handler returned.\n");
    }
}
}

void Ben10ServiceAudioDma(CpuContext* cpu, uint32_t stack, const char* checkpoint) {
    if (audioDmaCompleting) return;
    const uint32_t rate = (audioControl & 0x40) ? 32000 : 48000;
    if (!(audioDmaControl & kAudioDmaEnable)) {
        lastAudioService = {};
        audioFrameCredit = 0;
        return;
    }
    if (!AudioClockEnabled()) {
        lastAudioService = {};
        audioFrameCredit = 0;
        if (AudioDmaProbeEnabled() && audioCompletions < 64) CompleteAudioDma(cpu, stack, rate);
        return;
    }

    using namespace std::chrono;
    const auto now = AudioClock::now();
    if (lastAudioService == AudioClock::time_point{} || rate != scheduledAudioRate) {
        lastAudioService = now;
        scheduledAudioRate = rate;
        lastAudioCheckpoint = checkpoint;
        audioFrameCredit = 0;
        return;
    }
    // Limit catch-up after loading stalls and keep fractional stereo frames.
    constexpr auto maxCatchup = microseconds{96000};
    const auto elapsed = duration_cast<microseconds>(now - lastAudioService);
    if (elapsed > maxCatchup) {
        ++audioCatchupClamps;
        if (audioCatchupClamps <= 24 || elapsed > longestAudioServiceGap) {
            std::fprintf(stderr, "Audio service gap: %lld ms at %s, caller=%08x stack=%08x, previous=%s.\n",
                         static_cast<long long>(duration_cast<milliseconds>(elapsed).count()),
                         checkpoint, cpu->lr, stack, lastAudioCheckpoint);
        }
    }
    longestAudioServiceGap = std::max(longestAudioServiceGap, elapsed);
    lastAudioService = now;
    lastAudioCheckpoint = checkpoint;
    audioFrameCredit += uint64_t(std::min(elapsed, maxCatchup).count()) * rate;
    while (audioDmaControl & kAudioDmaEnable) {
        const uint64_t cost = uint64_t(audioDmaControl & kAudioDmaBlocks) * 8 * 1000000;
        if (cost == 0 || audioFrameCredit < cost) break;
        audioFrameCredit -= cost;
        CompleteAudioDma(cpu, stack, rate);
    }
}

void Ben10ServiceLoadingAudio(CpuContext* cpu) {
    if (AudioClockEnabled()) Ben10ServiceAudioDma(cpu, cpu->gpr[1], "IOS completion");
}

void Ben10ServiceBeforeFlip(CpuContext* cpu) {
    if (AudioClockEnabled()) Ben10ServiceAudioDma(cpu, cpu->gpr[1], "frame flip entry");
}

void Ben10ServiceCheckpointAudio(CpuContext* cpu, uint32_t stack, const char* checkpoint) {
    if (AudioClockEnabled()) Ben10ServiceAudioDma(cpu, stack, checkpoint);
}

void Ben10ServiceYieldAudio(CpuContext* cpu, const char* checkpoint) {
    using namespace std::chrono;
    if (AudioClockEnabled() && AudioClock::now() - lastAudioService >= milliseconds{2}) {
        Ben10ServiceAudioDma(cpu, cpu->gpr[1], checkpoint);
    }
}

namespace {
void WaitUntilRetraceDeadline(AudioClock::time_point deadline) {
    using TimerTicks = std::chrono::duration<int64_t, std::ratio<1, 10000000>>;
    using namespace std::chrono;
    const auto remaining = deadline - AudioClock::now();
    if (remaining <= AudioClock::duration::zero()) return;
    // Sleep via high-res timer until 1ms before deadline, then spin-wait for sub-ms precision.
    constexpr auto spinWindow = milliseconds{1};
    if (remaining > spinWindow) {
        static const std::unique_ptr<void, decltype(&CloseHandle)> timer(
            CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                   TIMER_MODIFY_STATE | SYNCHRONIZE),
            CloseHandle);
        LARGE_INTEGER due{};
        due.QuadPart = -std::chrono::ceil<TimerTicks>(remaining - spinWindow).count();
        if (timer && SetWaitableTimer(timer.get(), &due, 0, nullptr, nullptr, FALSE)) {
            WaitForSingleObject(timer.get(), INFINITE);
        } else {
            std::this_thread::sleep_until(deadline - spinWindow);
        }
    }
    while (AudioClock::now() < deadline) {
        YieldProcessor();
    }
}
}

void Ben10WaitForViAudio(CpuContext* cpu, uint32_t stack) {
    using namespace std::chrono;
    static const bool unlockFps = [] {
        wchar_t buf[8]{};
        return GetEnvironmentVariableW(L"BEN10_UNLOCK_FPS", buf, 8) > 0 && buf[0] == L'1';
    }();
    static uint64_t retraceCount = 0;
    if ((++retraceCount % 120) == 0) {
        static auto reportAt = AudioClock::now();
        const auto now = AudioClock::now();
        std::fprintf(stderr, "VI retrace rate: %.1f Hz (unlock=%s).\n",
                     120000.0 / std::max<int64_t>(1, duration_cast<milliseconds>(now - reportAt).count()),
                     unlockFps ? "on" : "off");
        reportAt = now;
    }
    if (unlockFps) {
        // VI pacing is part of the guest simulation clock. Skipping it makes the
        // game run faster instead of producing valid extra frames. Keep a 60 Hz
        // simulation cadence until emulation has a decoupled fixed-step clock.
        if (AudioClockEnabled()) Ben10ServiceAudioDma(cpu, stack, "video retrace paced");
    }
    constexpr auto field = duration_cast<AudioClock::duration>(duration<int, std::ratio<1, 60>>{1});
    static auto lastRetrace = AudioClock::now();
    const auto end = lastRetrace + field;
    if (AudioClockEnabled()) {
        for (auto next = AudioClock::now() + milliseconds{3}; AudioClock::now() < end; next += milliseconds{3}) {
            WaitUntilRetraceDeadline(std::min(next, end));
            Ben10ServiceAudioDma(cpu, stack, "video retrace wait");
        }
    }
    // Rendering and guest execution already count toward the next field.
    WaitUntilRetraceDeadline(end);
    const auto now = AudioClock::now();
    // Preserve 60 Hz phase to prevent cumulative drift; resync only after large stalls.
    lastRetrace = (now - end > field * 2) ? now : end;
}

void Ben10FinishAudio() {
    AudioOutput().Finish();
}

bool Ben10DspRead16(uint32_t address, uint16_t& value) {
    switch (address) {
    case kAudioDmaHigh: value = audioDmaHigh; return true;
    case kAudioDmaLow: value = audioDmaLow; return true;
    case kAudioDmaControl: value = audioDmaControl; return true;
    case kAudioDmaBlocksLeft:
        if (!audioDmaCompleting) return false;
        value = 0;
        return true;
    case kMailboxToDspHigh:
        value = outboundHigh & 0x7fff;
        return true;
    case kControl:
        if ((control & kInitCode) && PPC_Mftb() - initCodeStart >= 130u) {
            control &= ~kInitCode;
        }
        value = control;
        return true;
    case kMailboxFromDspHigh:
        value = (control & kHalt) ? 0 : static_cast<uint16_t>(mailbox >> 16);
        return true;
    case kMailboxFromDspLow:
        value = (control & kHalt) ? 0 : static_cast<uint16_t>(mailbox);
        if (!(control & kHalt)) mailbox &= 0x7fffffffu;
        return true;
    case kAramInfo:
        value = aramInfo;
        return true;
    default:
        return false;
    }
}

bool Ben10DspWrite16(uint32_t address, uint16_t value) {
    switch (address) {
    case kAudioDmaHigh: audioDmaHigh = value & 0x1fff; return true;
    case kAudioDmaLow: audioDmaLow = value & 0xffe0; return true;
    case kAudioDmaControl:
        if ((value & kAudioDmaEnable) && !(audioDmaControl & kAudioDmaEnable)) {
            const uint32_t source = (uint32_t(audioDmaHigh) << 16) | audioDmaLow;
            const unsigned blocks = value & kAudioDmaBlocks;
            if (blocks == 0 || !Memory::Contains(source, blocks * 32)) {
                throw std::runtime_error("AX enabled audio DMA with an invalid guest buffer.");
            }
            std::fprintf(stderr, "AX configured audio DMA: address=%08x blocks=%u\n", source, blocks);
        }
        audioDmaControl = value;
        return true;
    case kControl:
        // DSP interrupt assertion requires a running DSP task.
        if (value & 2u) return false;
        WriteControl(value);
        return true;
    case kMailboxToDspHigh:
        outboundHigh = value;
        return dspBooting || audioDmaCompleting || value == 0;
    case kMailboxToDspLow: {
        const uint32_t word = (uint32_t(outboundHigh) << 16) | value;
        if (!dspBooting && audioDmaCompleting) {
            if (axCommandWords == 0) {
                if (word == 0xcdd10003) {
                    if (AudioDmaProbeEnabled() && audioCompletions <= 64) {
                        std::fprintf(stderr, "AX DSP task response: %08x.\n", word);
                    }
                    return true;
                }
                if ((word >> 16) != 0xbabe || (word & 0xffff) == 0 || (word & 0xffff) > 2048) {
                    std::fprintf(stderr, "AX mailbox unexpected command: %08x.\n", word);
                    return false;
                }
                axCommandWords = static_cast<uint16_t>(word);
                return true;
            }
            const uint32_t address = word & 0x1fffffff;
            if ((address & 1) || !Memory::Contains(address, size_t(axCommandWords) * 2)) return false;
            const bool trace = AudioDmaProbeEnabled() && audioCompletions <= 64;
            if (trace) {
                std::fprintf(stderr, "AX submitted %u DSP command words from %08x:", axCommandWords, address);
                for (unsigned i = 0; i < axCommandWords && i < 32; ++i) {
                    std::fprintf(stderr, " %04x", Memory::Read16(address + i * 2));
                }
                std::fputc('\n', stderr);
                TraceAxCommandList(address, axCommandWords);
            }
            if (!Ben10MixAxCommands(address, axCommandWords, dspMicrocodeHash, axPcmAddress)) {
                throw std::runtime_error("AX mixer rejected the guest command list or microcode.");
            }
            if (trace) std::fprintf(stderr, "AX mixer executed %u guest command words.\n", axCommandWords);
            axCommandWords = 0;
            axYieldPending = true;
            return true;
        }
        if (!dspBooting || dspBootWord >= 2 * std::size(dspBootCommands)) return false;
        if ((dspBootWord % 2) == 0 && word != dspBootCommands[dspBootWord / 2]) {
            throw std::runtime_error("Unexpected DSP task boot mailbox command.");
        }
        // The initial DSP boot sequence sends the IRAM source, destination, then byte count.
        if (dspBootWord == 1) dspIramAddress = word & 0x1fffffff;
        if (dspBootWord == 5) TraceDspMicrocode(word);
        if (++dspBootWord == 2 * std::size(dspBootCommands)) dspTaskReady = true;
        return true;
    }
    case kAramInfo:
        aramInfo = value;
        return true;
    default:
        return false;
    }
}

void Ben10BeginDspTask() {
    if (dspBooting || dspTaskStarted) throw std::runtime_error("Only the initial DSP task is supported.");
    if (control & kHalt) throw std::runtime_error("DSP task boot attempted while halted.");
    dspBooting = true;
    mailbox = 0x8071feed;
}

void Ben10CompleteDspTask(CpuContext* cpu, uint32_t stack) {
    if (!dspTaskReady) throw std::runtime_error("DSP task boot did not complete the mailbox exchange.");
    dspTaskReady = false;
    dspBooting = false;
    dspTaskStarted = true;
    mailbox = 0xdcd10000;
    control |= 0x80;
    CpuContext interrupt = *cpu;
    interrupt.gpr[1] = stack;
    interrupt.gpr[3] = 7;
    interrupt.gpr[4] = Memory::Read32(0x800000d4);
    InvokeIndirectCpu(0x8038eb9cu, &interrupt);
    if (Memory::Read32(cpu->gpr[13] - 22824) == 0) {
        throw std::runtime_error("DSP task initialization callback did not acknowledge startup.");
    }
    std::fprintf(stderr, "Delivered AX DSP task initialization interrupt.\n");
}

bool Ben10DspRead32(uint32_t address, uint32_t& value) {
    if (address == kAudioSampleCounter) {
        UpdateAudioClock();
        value = audioSamples;
        return true;
    }
    if (address == kAudioVolume || address == kAudioInterruptTiming) {
        value = address == kAudioVolume ? audioVolume : audioInterruptTiming;
        return true;
    }
    if (address == kAudioControl) {
        value = audioControl;
        return true;
    }
    if (IsAudioClockRegister(address)) {
        value = 0;
        return true;
    }
    return false;
}

bool Ben10DspWrite32(uint32_t address, uint32_t value) {
    if (IsAudioClockRegister(address)) return true;
    switch (address) {
    case kAudioVolume:
        audioVolume = value & 0xffff;
        return true;
    case kAudioInterruptTiming:
        audioInterruptTiming = value;
        return true;
    case kAudioControl:
        UpdateAudioClock();
        if (value & kAudioCounterReset) {
            audioSamples = 0;
            audioFraction = 0;
        }
        audioControl = value & kAudioControlMask;
        return true;
    case kDmaRamAddress:
        ramAddress = value & kDmaAddressMask;
        return true;
    case kDmaAramAddress:
        aramAddress = value & kDmaAddressMask;
        return true;
    case kDmaCount: {
        const auto length = value & kDmaAddressMask;
        if (length != 0) {
            auto* ram = Memory::GetPointer(ramAddress, length);
            auto* aram = Memory::GetPointer(Memory::kMem2PhysicalBase + aramAddress, length);
            if (value & kDmaToRam) {
                std::memmove(ram, aram, length);
            } else {
                std::memmove(aram, ram, length);
            }
        }
        // The diagnostic completes polled DMA synchronously.
        control |= kAramInterrupt;
        return true;
    }
    default:
        return false;
    }
}
