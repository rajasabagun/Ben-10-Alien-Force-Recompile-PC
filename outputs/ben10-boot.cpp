#include "abi_bridge.h"
#include "guest_small_data.h"
#include "memory.h"
#include "recomp_mod_loader.h"
#include "RuntimeConfig.h"
#include "system_bridge.h"
#include "timebase_contract.h"
#include "ben10-gx-check.h"

#include <windows.h>
#include <xinput.h>

#include <cstdio>
#include <cstring>
#include <charconv>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>

extern "C" void InitializeDataSections();
void Ben10ReportGxStartup();
void Ben10SetGxTracePath(const std::filesystem::path& path);
void Ben10LoadSaveImage(const std::filesystem::path& cache);
void Ben10SetAuroraSubmit(int (*submit)(const uint8_t*, size_t, bool));
void Ben10SetAuroraViNotify(void (*)());
void Ben10SetContinuousGx(bool continuous, unsigned copyLimit);
void Ben10SetAuroraArrayBinding(int (*bind)(const uint8_t*, unsigned, const uint8_t* const*, const size_t*));
void Ben10SetAuroraVertexSize(unsigned (*size)(unsigned));
void Ben10SetAuroraTextureCopy(unsigned (*prepare)(const void*, size_t, const uint32_t*, const uint32_t*));
void Ben10SetAuroraTextureBinding(unsigned (*bind)(unsigned, const void*, size_t));
void Ben10SetExtendedGx(bool enabled);
bool Ben10GxRead16(uint32_t address, uint16_t& value);
bool Ben10GxWrite16(uint32_t address, uint16_t value);
bool Ben10GxRead32(uint32_t address, uint32_t& value);
bool Ben10GxWrite32(uint32_t address, uint32_t value);
void Ben10MountDisc(const std::filesystem::path& root);
void Ben10CheckDiscRead(const std::filesystem::path& root);
bool Ben10SiRead32(uint32_t address, uint32_t& value);
bool Ben10SiWrite32(uint32_t address, uint32_t value);
bool Ben10ExiRead32(uint32_t address, uint32_t& value);
bool Ben10ExiWrite32(uint32_t address, uint32_t value);
bool Ben10DspRead16(uint32_t address, uint16_t& value);
bool Ben10DspWrite16(uint32_t address, uint16_t value);
bool Ben10DspRead32(uint32_t address, uint32_t& value);
bool Ben10DspWrite32(uint32_t address, uint32_t value);

namespace GuestSmallData {
const uint32_t kSda1Base = RuntimeConfig::SDA1_BASE;
const uint32_t kSda2Base = RuntimeConfig::SDA2_BASE;
}

namespace RecompMod {
std::atomic<bool> g_executableWriteGuardEnabled{false};
std::atomic<uint8_t> g_executableWriteGuardPages[kExecutableWriteGuardPageCount]{};
std::atomic<uint8_t> g_executableWriteGuardCoarsePages[kExecutableWriteGuardCoarsePageCount]{};
std::atomic<uint8_t> g_executableWriteGuardMidPages[kExecutableWriteGuardMidPageCount]{};

uint32_t CurrentTranslatedExecutionAddress() noexcept { return g_currentTranslatedExecutionAddress; }

bool HandleExecutableWrite(uint32_t, size_t, uint64_t) { return false; }
}

void SystemBridge::DumpCpuState(const CpuContext* cpu) {
    if (cpu) {
        std::fprintf(stderr, "Guest PC=%08x LR=%08x CTR=%08x SP=%08x\n",
                     cpu->pc, cpu->lr, cpu->ctr, cpu->gpr[1]);
    }
}

namespace RuntimeCrash {
void WriteCrashArtifacts(std::string_view reason, std::string_view details,
                         const uint32_t* target) noexcept {
    std::fprintf(stderr, "%.*s\n", static_cast<int>(reason.size()), reason.data());
    if (!details.empty()) {
        std::fprintf(stderr, "%.*s\n", static_cast<int>(details.size()), details.data());
    }
    if (target) {
        std::fprintf(stderr, "Guest target=%08x\n", *target);
    }
    SystemBridge::DumpCpuState(TryGetCpuContext());
}

[[noreturn]] void FatalMissingGuestTarget(uint32_t target, CpuContext* cpu) noexcept {
    std::fprintf(stderr, "Missing translated target %08x\n", target);
    SystemBridge::DumpCpuState(cpu);
    std::exit(EXIT_FAILURE);
}
}


namespace {
int runtimeExitCode = EXIT_SUCCESS;
bool keyboardRemote = false;
void (*readRemoteButtons)(uint32_t*) = nullptr;
bool (*readAuroraGamepad)(unsigned, uint32_t*, uint32_t*, uint32_t*) = nullptr;
}

namespace {
struct PadBindConfig {
    WORD btnA = XINPUT_GAMEPAD_A;
    WORD btnB = XINPUT_GAMEPAD_B;
    WORD btn1 = XINPUT_GAMEPAD_X;
    WORD btn2 = XINPUT_GAMEPAD_Y;
    WORD btnPlus = XINPUT_GAMEPAD_START;
    WORD btnMinus = XINPUT_GAMEPAD_BACK;
    WORD btnZ = XINPUT_GAMEPAD_LEFT_SHOULDER;
    WORD btnC = XINPUT_GAMEPAD_RIGHT_SHOULDER;
};

const PadBindConfig& GetPadBinds() {
    static const PadBindConfig cfg = [] {
        PadBindConfig c{};
        wchar_t exePath[MAX_PATH]{};
        if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) > 0) {
            const auto ini = (std::filesystem::path(exePath).parent_path() / L"ben10-settings.ini").wstring();
            auto rd = [&](const wchar_t* k, WORD defVal) -> WORD {
                return static_cast<WORD>(GetPrivateProfileIntW(L"Gamepad", k, defVal, ini.c_str()));
            };
            c.btnA = rd(L"BtnA", c.btnA);
            c.btnB = rd(L"BtnB", c.btnB);
            c.btn1 = rd(L"Btn1", c.btn1);
            c.btn2 = rd(L"Btn2", c.btn2);
            c.btnPlus = rd(L"BtnPlus", c.btnPlus);
            c.btnMinus = rd(L"BtnMinus", c.btnMinus);
            c.btnZ = rd(L"BtnZ", c.btnZ);
            c.btnC = rd(L"BtnC", c.btnC);
        }
        return c;
    }();
    return cfg;
}

bool PollGamepad(uint32_t chan, uint32_t& outBtns, uint32_t& outStickX, uint32_t& outStickY) {
    if (chan > 1) return false;
    using FnXInputGetState = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
    static FnXInputGetState fnGetState = []() -> FnXInputGetState {
        HMODULE mod = LoadLibraryW(L"xinput1_4.dll");
        if (!mod) mod = LoadLibraryW(L"xinput9_1_0.dll");
        return mod ? reinterpret_cast<FnXInputGetState>(GetProcAddress(mod, "XInputGetState")) : nullptr;
    }();
    if (fnGetState) {
        XINPUT_STATE xs{};
        if (fnGetState(chan, &xs) == ERROR_SUCCESS) {
            const auto& cfg = GetPadBinds();
            const WORD b = xs.Gamepad.wButtons;
            uint32_t wpad = 0;
            if (b & XINPUT_GAMEPAD_DPAD_LEFT) wpad |= 0x0001;
            if (b & XINPUT_GAMEPAD_DPAD_RIGHT) wpad |= 0x0002;
            if (b & XINPUT_GAMEPAD_DPAD_DOWN) wpad |= 0x0004;
            if (b & XINPUT_GAMEPAD_DPAD_UP) wpad |= 0x0008;
            if (b & cfg.btnPlus) wpad |= 0x0010;
            if (b & cfg.btnMinus) wpad |= 0x1000;
            if (b & cfg.btnA) wpad |= 0x0800;
            if (b & cfg.btnB) wpad |= 0x0400;
            if (b & cfg.btn1) wpad |= 0x0200;
            if (b & cfg.btn2) wpad |= 0x0100;
            if ((b & cfg.btnZ) || xs.Gamepad.bLeftTrigger > 60) wpad |= 0x2000;
            if ((b & cfg.btnC) || xs.Gamepad.bRightTrigger > 60) wpad |= 0x4000;
            outBtns = wpad;

            auto normAxis = [](SHORT v) -> uint32_t {
                if (v > -7849 && v < 7849) return 0;
                float f = static_cast<float>(v) / 32767.0f;
                if (f > 1.0f) f = 1.0f;
                if (f < -1.0f) f = -1.0f;
                uint32_t bits = 0;
                std::memcpy(&bits, &f, 4);
                return bits;
            };
            outStickX = normAxis(xs.Gamepad.sThumbLX);
            outStickY = normAxis(xs.Gamepad.sThumbLY);
            return true;
        }
    }
    if (readAuroraGamepad) {
        return readAuroraGamepad(chan, &outBtns, &outStickX, &outStickY);
    }
    return false;
}

uint32_t prevPadBtns[2]{};
}

bool Ben10ProbeKeyboardRemote(CpuContext* cpu) {
    const uint32_t chan = cpu->gpr[3];
    if (!keyboardRemote || chan > 1) return false;
    if (chan == 1) {
        uint32_t b = 0, sx = 0, sy = 0;
        if (!PollGamepad(1, b, sx, sy)) return false;
    }
    const uint32_t type = cpu->gpr[4];
    if (type && Memory::Contains(type, 4)) Memory::Write32(type, 1); // WPAD_DEV_FREESTYLE
    cpu->gpr[3] = 0;
    return true;
}

bool Ben10GetKeyboardRemoteInfo(CpuContext* cpu) {
    const uint32_t chan = cpu->gpr[3];
    if (!keyboardRemote || chan > 1) return false;
    if (chan == 1) {
        uint32_t b = 0, sx = 0, sy = 0;
        if (!PollGamepad(1, b, sx, sy)) return false;
    }
    const auto out = cpu->gpr[4];
    cpu->gpr[3] = static_cast<uint32_t>(-4);
    if (!out || !Memory::Contains(out, 24)) return true;
    for (unsigned offset = 0; offset < 24; offset += 4) Memory::Write32(out + offset, 0);
    Memory::Write32(out + 8, 1); // Nunchuk attached.
    Memory::Write8(out + 20, 4); // Full battery.
    Memory::Write8(out + 21, static_cast<uint8_t>(1u << chan)); // Controller LED.
    cpu->gpr[3] = 0;
    return true;
}

bool Ben10ReadKeyboardRemote(CpuContext* cpu) {
    const uint32_t chan = cpu->gpr[3];
    if (!keyboardRemote || chan > 1) return false;
    constexpr unsigned statusSize = 132;
    const uint32_t out = cpu->gpr[4];
    uint32_t xBtns = 0, xStickX = 0, xStickY = 0;
    bool hasPad = PollGamepad(chan, xBtns, xStickX, xStickY);
    if (chan == 1 && !hasPad) {
        prevPadBtns[1] = 0;
        return false;
    }

    cpu->gpr[3] = 0;
    if (!cpu->gpr[5] || !out || !Memory::Contains(out, statusSize)) return true;

    uint32_t buttons[3]{};
    if (chan == 0 && readRemoteButtons) readRemoteButtons(buttons);
    if (hasPad) {
        const uint32_t padPressed = xBtns & ~prevPadBtns[chan];
        const uint32_t padReleased = prevPadBtns[chan] & ~xBtns;
        prevPadBtns[chan] = xBtns;
        buttons[0] |= xBtns;
        buttons[1] |= padPressed;
        buttons[2] |= padReleased;
    } else {
        prevPadBtns[chan] = 0;
    }

    for (unsigned offset = 0; offset < statusSize; offset += 4) Memory::Write32(out + offset, 0);
    Memory::Write32(out, buttons[0] & 0xffff);
    Memory::Write32(out + 4, buttons[1] & 0xffff);
    Memory::Write32(out + 8, buttons[2] & 0xffff);
    Memory::Write32(out + 20, 0x3f800000); // One g along Z.
    Memory::Write32(out + 24, 0x3f800000); // Acceleration magnitude.
    Memory::Write8(out + 92, 1); // WPAD_DEV_FREESTYLE
    Memory::Write8(out + 95, 5); // WPAD_FMT_FREESTYLE_ACC_DPD
    const auto axis = [&](uint32_t positive, uint32_t negative) -> uint32_t {
        if (!!(buttons[0] & positive) == !!(buttons[0] & negative)) return 0;
        return (buttons[0] & positive) ? 0x3f800000 : 0xbf800000;
    };
    Memory::Write32(out + 96, xStickX ? xStickX : axis(0x20000, 0x10000));
    Memory::Write32(out + 100, xStickY ? xStickY : axis(0x80000, 0x40000));
    Memory::Write32(out + 112, 0x3f800000); // Nunchuk Z acceleration.
    Memory::Write32(out + 116, 0x3f800000); // Nunchuk acceleration magnitude.
    cpu->gpr[3] = 1;
    return true;
}

void SetRuntimeExitCode(int code) { runtimeExitCode = code; }
void MarkFatalErrorReported() {
    if (runtimeExitCode == EXIT_SUCCESS) runtimeExitCode = EXIT_FAILURE;
}
void ShowRuntimeFatalPopup(std::string_view category, std::string_view details) noexcept {
    std::fprintf(stderr, "%.*s: %.*s\n", static_cast<int>(category.size()), category.data(),
                 static_cast<int>(details.size()), details.data());
}
extern "C" void DumpHostStackTraceForRuntimeHelper() {
    SystemBridge::DumpCpuState(TryGetCpuContext());
}

namespace {
constexpr uint32_t kPiInterruptMask = 0xcc003004;
constexpr uint32_t kPiResetCode = 0xcc003024;
constexpr uint32_t kPpcIpcMessage = 0xcd000000;
constexpr uint32_t kPpcIpcControl = 0xcd000004;
constexpr uint32_t kPpcIpcInterruptMask = 0xcd000034;
constexpr uint32_t kIpcBroadway = 0x40000000;
uint32_t piInterruptMask = 0;
uint32_t ppcIpcMessage = 0;
uint32_t ppcIpcControl = 0;

[[noreturn]] void StopAtIosRequest() {
    if (ppcIpcMessage <= 0x3fffffe0 && Memory::Contains(ppcIpcMessage, 0x20)) {
        const auto command = Memory::Read32(ppcIpcMessage);
        std::fprintf(stderr, "IOS IPC request %u at guest address %08x\n", command, ppcIpcMessage);
        if (command == 6 || command == 7) {
            std::fprintf(stderr, "IOS ioctl fd=%u code=0x%x\n",
                         Memory::Read32(ppcIpcMessage + 8), Memory::Read32(ppcIpcMessage + 12));
        }
        if (command == 1) { // IOS_Open
            const auto path = Memory::Read32(ppcIpcMessage + 12);
            char device[65]{};
            for (uint32_t i = 0; i < sizeof(device) - 1 && path <= UINT32_MAX - i; ++i) {
                if (!Memory::Contains(path + i, 1)) break;
                const auto byte = Memory::Read8(path + i);
                if (byte < 0x20 || byte > 0x7e) break;
                device[i] = static_cast<char>(byte);
            }
            std::fprintf(stderr, "IOS_Open device: %s\n", device);
        }
    } else {
        std::fprintf(stderr, "IOS IPC request pointer: %08x\n", ppcIpcMessage);
    }
    throw std::runtime_error("IOS IPC request requires a service backend.");
}

}

bool Ben10MmioRead32(uint32_t address, uint32_t& value) {
    if (Ben10DspRead32(address, value) || Ben10GxRead32(address, value)) return true;
    // DI config is read-only. Boot-ROM descrambling starts disabled.
    if (address == 0xcd006024) {
        value = 1;
        return true;
    }
    if (Ben10ExiRead32(address, value) || Ben10SiRead32(address, value)) return true;
    if (address == kPpcIpcControl) {
        value = ppcIpcControl;
        return true;
    }
    if (address == kPiResetCode) {
        value = 0; // Cold boot.
        return true;
    }
    if (address != kPiInterruptMask) return false;
    value = piInterruptMask;
    return true;
}

bool Ben10MmioWrite32(uint32_t address, uint32_t value) {
    if (Ben10DspWrite32(address, value) || Ben10GxWrite32(address, value)) return true;
    if (Ben10ExiWrite32(address, value) || Ben10SiWrite32(address, value)) return true;
    if (address == kPpcIpcMessage) {
        ppcIpcMessage = value;
        return true;
    }
    if (address == kPpcIpcControl) {
        ppcIpcControl = value & 0x39u;
        if (value & 1u) StopAtIosRequest();
        return true;
    }
    // The SDK uses this write to reset the idle PPC IPC controller at boot.
    if (address == kPpcIpcInterruptMask && value == kIpcBroadway) return true;
    if (address != kPiInterruptMask) return false;
    piInterruptMask = value;
    return true;
}

namespace {
uint16_t* BootRegister16(uint32_t address) {
    static uint16_t protectionType = 0;
    static uint16_t interruptMask = 0;
    static uint16_t interruptFlags = 0;
    static uint16_t memoryInterfaceControl = 0;
    switch (address) {
    case 0xcc004010: return &protectionType;
    case 0xcc00401c: return &interruptMask;
    case 0xcc00401e: return &interruptFlags;
    case 0xcc004020: return &memoryInterfaceControl;
    default: return nullptr;
    }
}
}

bool Ben10MmioRead16(uint32_t address, uint16_t& value) {
    if (Ben10DspRead16(address, value) || Ben10GxRead16(address, value)) return true;
    const auto* reg = BootRegister16(address);
    if (!reg) return false;
    value = *reg;
    return true;
}

bool Ben10MmioWrite16(uint32_t address, uint16_t value) {
    if (Ben10DspWrite16(address, value) || Ben10GxWrite16(address, value)) return true;
    auto* reg = BootRegister16(address);
    if (!reg) return false;
    *reg = value;
    return true;
}

namespace {
std::filesystem::path ExecutableFolder() {
    std::wstring modulePath(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, modulePath.data(), static_cast<DWORD>(modulePath.size()));
    if (length == 0 || length >= modulePath.size()) {
        throw std::runtime_error("Could not locate ben10-boot.exe.");
    }
    modulePath.resize(length);
    return std::filesystem::path(modulePath).parent_path();
}

class AuroraSession {
public:
    ~AuroraSession() {
        Stop();
        if (module_ && !initialized_) FreeLibrary(module_);
    }

    void Stop() {
        Ben10SetAuroraSubmit(nullptr);
        Ben10SetAuroraViNotify(nullptr);
        Ben10SetAuroraArrayBinding(nullptr);
        Ben10SetAuroraVertexSize(nullptr);
        Ben10SetAuroraTextureCopy(nullptr);
        Ben10SetAuroraTextureBinding(nullptr);
        readRemoteButtons = nullptr;
        if (shutdown_) {
            shutdown_();
            shutdown_ = nullptr;
        }
    }

    void Start(const std::filesystem::path& library, const std::filesystem::path& cache, bool visible) {
        std::filesystem::create_directories(cache);
        module_ = LoadLibraryExW(std::filesystem::absolute(library).c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!module_) throw std::runtime_error("Could not load the Aurora DLL or one of its dependencies.");
        auto init = reinterpret_cast<bool (*)(const char*, bool)>(GetProcAddress(module_, "Ben10AuroraInitV2"));
        auto submit = reinterpret_cast<int (*)(const uint8_t*, size_t, bool)>(
            GetProcAddress(module_, "Ben10AuroraSubmitV2"));
        auto shutdown = reinterpret_cast<void (*)()>(GetProcAddress(module_, "Ben10AuroraShutdown"));
        auto vertexSize = reinterpret_cast<unsigned (*)(unsigned)>(
            GetProcAddress(module_, "Ben10AuroraVertexSize"));
        auto readButtons = reinterpret_cast<void (*)(uint32_t*)>(GetProcAddress(module_, "Ben10AuroraReadButtons"));
        auto bindTexture = reinterpret_cast<unsigned (*)(unsigned, const void*, size_t)>(
            GetProcAddress(module_, "Ben10AuroraBindTexture"));
        auto loadTlut = reinterpret_cast<unsigned (*)(unsigned, const void*, unsigned, unsigned)>(
            GetProcAddress(module_, "Ben10AuroraLoadTlut"));
        if (visible && !readButtons) throw std::runtime_error("Aurora DLL is missing the keyboard input export.");
        if (!init || !submit || !shutdown || !vertexSize) throw std::runtime_error("Aurora DLL exports are missing.");
        cache_ = std::filesystem::absolute(cache).string();
        if (!init(cache_.c_str(), visible)) throw std::runtime_error("Could not start the Aurora renderer.");
        initialized_ = true;
        shutdown_ = shutdown;
        Ben10SetAuroraSubmit(submit);
        Ben10SetAuroraViNotify(reinterpret_cast<void (*)()>(GetProcAddress(module_, "Ben10AuroraNotifyViRetrace")));
        Ben10SetAuroraVertexSize(vertexSize);
        Ben10SetAuroraArrayBinding(reinterpret_cast<int (*)(const uint8_t*, unsigned, const uint8_t* const*, const size_t*)>(
            GetProcAddress(module_, "Ben10AuroraBindDrawArrays")));
        Ben10SetAuroraTextureBinding(bindTexture);
        if (loadTlut) Ben10SetAuroraLoadTlut(loadTlut);
        Ben10SetAuroraTextureCopy(reinterpret_cast<unsigned (*)(const void*, size_t, const uint32_t*, const uint32_t*)>(
            GetProcAddress(module_, "Ben10AuroraPrepareTextureCopy")));
        readRemoteButtons = readButtons;
        readAuroraGamepad = reinterpret_cast<bool (*)(unsigned, uint32_t*, uint32_t*, uint32_t*)>(
            GetProcAddress(module_, "Ben10AuroraReadGamepad"));
    }

private:
    HMODULE module_ = nullptr;
    bool initialized_ = false;
    void (*shutdown_)() = nullptr;
    std::string cache_;
};

void InitializeBootInfo() {
    constexpr uint32_t busClock = static_cast<uint32_t>(TimeBaseContract::kBusClockHz);
    constexpr uint32_t discId = 0x52575445; // RWTE from this disc's boot header.
    constexpr uint32_t mem1Size = 0x01800000;
    constexpr uint32_t mem2Size = 0x04000000;
    constexpr uint32_t ipcLow = 0x935e0000;
    constexpr uint32_t ipcHigh = 0x93600000;
    const struct { uint32_t address; uint32_t value; } words[] = {
        {0x80000000, discId},
        {0x80000004, 0x47390000}, // Maker G9, disc and revision bytes are zero.
        {0x80000028, mem1Size},
        {0x800000f0, mem1Size},
        {0x800000f8, busClock},
        {0x800000fc, busClock * 3},
        {0x80003100, mem1Size},
        {0x80003104, mem1Size},
        {0x80003108, 0x81800000},
        {0x80003118, mem2Size},
        {0x8000311c, mem2Size},
        {0x80003120, ipcHigh},
        {0x80003124, 0x90000800},
        {0x80003128, ipcLow},
        {0x80003130, ipcLow},
        {0x80003134, ipcHigh},
        {0x80003138, 2},
        {0x80003140, 0x00210e18}, // IOS33 version from the disc's requested IOS slot.
        {0x80003144, 0x00030110},
        {0x80003148, ipcHigh},
        {0x8000314c, 0x93620000},
        {0x80003180, discId},
        {0x80003194, discId},
    };
    for (const auto& word : words) Memory::Write32(word.address, word.value);
}
void LoadSettingsIniDefaults() {
    const auto iniPath = (ExecutableFolder() / L"ben10-settings.ini").wstring();
    if (!std::filesystem::exists(iniPath)) return;
    auto applyKey = [&](const wchar_t* iniKey, const wchar_t* envName) {
        wchar_t existing[16]{};
        if (GetEnvironmentVariableW(envName, existing, 16) > 0) return;
        wchar_t val[64]{};
        if (GetPrivateProfileStringW(L"Display", iniKey, L"", val, 64, iniPath.c_str()) > 0) {
            SetEnvironmentVariableW(envName, val);
        }
    };
    applyKey(L"Backend", L"BEN10_BACKEND");
    applyKey(L"Width", L"BEN10_WIDTH");
    applyKey(L"Height", L"BEN10_HEIGHT");
    applyKey(L"VSync", L"BEN10_VSYNC");
    applyKey(L"PresentMode", L"BEN10_PRESENT");
    applyKey(L"UnlockFPS", L"BEN10_UNLOCK_FPS");
    applyKey(L"Widescreen", L"BEN10_WIDESCREEN");
    applyKey(L"Borderless", L"BEN10_BORDERLESS");
    applyKey(L"RenderScale", L"BEN10_RENDER_SCALE");
    applyKey(L"Audio", L"BEN10_AUDIO");
}
}

void Ben10FinishAudio();

int main(int argc, char** argv) {
    LoadSettingsIniDefaults();
    const bool directLaunch = argc == 1;
    const bool audioInit = argc == 2 && std::string_view(argv[1]) == "--audio-init";
    const bool discCheck = argc >= 2 && std::string_view(argv[1]) == "--disc-check";
    const bool gxTrace = argc >= 3 && std::string_view(argv[1]) == "--gx-trace";
    const bool visibleGx = directLaunch || (argc >= 4 && std::string_view(argv[1]) == "--run-gx");
    const bool soakGx = argc >= 4 && std::string_view(argv[1]) == "--gx-soak";
    const bool extendedGx = visibleGx || soakGx || (argc >= 4 && std::string_view(argv[1]) == "--extended-gx");
    const bool liveGx = extendedGx || (argc >= 4 && std::string_view(argv[1]) == "--live-gx");
    unsigned copyLimit = soakGx ? 300 : 0;
    int discOption = liveGx && !directLaunch ? 4 : gxTrace ? 3 : discCheck ? 2 : 1;
    if (soakGx && argc > 4 && std::string_view(argv[4]) != "--disc-dir") {
        const std::string_view count(argv[4]);
        const auto [end, error] = std::from_chars(count.data(), count.data() + count.size(), copyLimit);
        if (error != std::errc{} || end != count.data() + count.size() || copyLimit == 0) {
            std::fprintf(stderr, "GX soak copy count must be a positive integer.\n");
            return EXIT_FAILURE;
        }
        ++discOption;
    }
    const bool discOverride = argc == discOption + 2 && std::string_view(argv[discOption]) == "--disc-dir";
    if (argc != discOption && !audioInit && !discOverride) {
        std::fprintf(stderr, "Usage: ben10-boot.exe [--audio-init | [--disc-check | --gx-trace FILE | {--live-gx|--extended-gx|--run-gx|--gx-soak} DLL CACHE_DIR] [--disc-dir PATH]]\n");
        std::fprintf(stderr, "--gx-soak accepts an optional copy count after CACHE_DIR.\n");
        return EXIT_FAILURE;
    }
    constexpr uint32_t entry = 0x8000403c;
    CpuContext cpu{};
    AuroraSession aurora;
    try {
        Memory::Init(Memory::Config::WiiDefaults());
        InitializeDataSections();
        InitializeBootInfo();
        if (audioInit) {
            constexpr uint32_t audioInitAddress = 0x8036c4b8;
            constexpr uint32_t arenaHiGlobal = RuntimeConfig::SDA1_BASE - 23784;
            cpu.gpr[1] = 0x8057af90;
            cpu.gpr[2] = RuntimeConfig::SDA2_BASE;
            cpu.gpr[13] = RuntimeConfig::SDA1_BASE;
            Memory::Write32(arenaHiGlobal, 0x817f0000);
            constexpr uint32_t scratch = 0x81000000;
            Memory::Write32(scratch, 0x12345678);
            InvokeIndirectCpu(audioInitAddress, &cpu);
            if (Memory::Read32(scratch) != 0x12345678) {
                throw std::runtime_error("Audio initialization failed to restore the RAM scratch area.");
            }
            std::fprintf(stderr, "Translated __OSInitAudioSystem returned and restored RAM scratch.\n");
            return runtimeExitCode;
        }
        auto discRoot = discOverride ? std::filesystem::path(argv[discOption + 1]) :
            std::filesystem::path("work/ben10-disc");
        if (directLaunch || (!discOverride && !std::filesystem::exists(discRoot))) {
            discRoot = ExecutableFolder().parent_path() / "work/ben10-disc";
        }
        Ben10MountDisc(discRoot);
        if (gxTrace) Ben10SetGxTracePath(argv[2]);
        if (discCheck) {
            Ben10CheckDiscRead(discRoot);
            return EXIT_SUCCESS;
        }
        if (liveGx) {
            std::filesystem::path library;
            std::filesystem::path cache;
            if (directLaunch) {
                const auto output = ExecutableFolder();
                library = output / "aurora-probe/ben10-aurora.dll";
                cache = output.parent_path() / "work/ben10-aurora-cache";
            } else {
                library = argv[2];
                cache = argv[3];
            }
            if (visibleGx) Ben10LoadSaveImage(cache);
            aurora.Start(library, cache, visibleGx);
        }
        keyboardRemote = visibleGx;
        Ben10SetContinuousGx(visibleGx || soakGx, copyLimit);
        Ben10SetExtendedGx(extendedGx);
        std::fprintf(stderr, "Entering Ben 10's translated boot code at %08x\n", entry);
        InvokeIndirectCpu(entry, &cpu);
        std::fprintf(stderr, "Guest entry returned.\n");
        Ben10FinishAudio();
        return runtimeExitCode;
    } catch (const Ben10GxCheckComplete&) {
        Ben10FinishAudio();
        aurora.Stop();
        if (!extendedGx) std::fprintf(stderr, "Live GX diagnostic completed two host display copies.\n");
        // The pinned Windows graphics stack hangs during process detach even
        // after Aurora shutdown. End this standalone diagnostic after flushing.
        std::fflush(nullptr);
        TerminateProcess(GetCurrentProcess(), EXIT_SUCCESS);
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        Ben10ReportGxStartup();
        std::fprintf(stderr, "Boot stopped: %s\n", error.what());
        if (directLaunch) MessageBoxA(nullptr, error.what(), "Ben 10: Alien Force", MB_OK | MB_ICONERROR);
        SystemBridge::DumpCpuState(&cpu);
        if (liveGx) {
            Ben10FinishAudio();
            aurora.Stop();
            std::fflush(nullptr);
            TerminateProcess(GetCurrentProcess(), EXIT_FAILURE);
        }
        return EXIT_FAILURE;
    }
}
