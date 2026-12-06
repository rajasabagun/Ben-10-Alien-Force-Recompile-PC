#include <aurora/aurora.h>
#include <aurora/event.h>
#include <dolphin/gx/GXAurora.h>
#include <dolphin/gx/GXVert.h>
#include <dolphin/gx/GXTexture.h>
#include <dolphin/gx/GXFrameBuffer.h>
#include <dolphin/gx/GXGeometry.h>
#include <dolphin/vi.h>
#include <aurora/imgui.h>
#include <aurora/gfx.h>
#include <imgui.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <bit>
#include <dolphin/gx/GXCommandList.h>
#include "gx/gx.hpp"
#include "gx/fifo.hpp"
#include "gfx/render_worker.hpp"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <unordered_map>
#include <vector>
#if defined(_WIN32)
#include <windows.h>
#endif

namespace {
bool frameOpen = false;
bool inspectCopies = false;
bool keyboardEnabled = false;
uint32_t held = 0;
uint32_t pressed = 0;
uint32_t released = 0;
std::atomic_uint overlayViCount{0};
bool showOverlay = false;
bool showSettings = false;
bool overlayVsync = true;
AuroraImguiFrame* pendingUiFrame = nullptr;
unsigned overlayCopyCount = 0;

struct ProdAttrFmt {
    GXCompCnt cnt = GX_POS_XYZ;
    GXCompType type = GX_F32;
};
struct ProdVtxFmt {
    std::array<ProdAttrFmt, GX_VA_MAX_ATTR> attrs{};
};
std::array<GXAttrType, GX_VA_MAX_ATTR> s_prodVtxDesc{};
std::array<ProdVtxFmt, GX_MAX_VTXFMT> s_prodVtxFmts{};
std::array<uint8_t, GX_VA_MAX_ATTR> s_prodArrayStrides{};
std::array<const void*, GX_VA_MAX_ATTR> s_prodArrayData{};
std::array<size_t, GX_VA_MAX_ATTR> s_prodArraySizes{};
std::array<uint32_t, 8> s_prodTexImage0{};
std::array<uint32_t, 8> s_prodTexMode1{};
std::array<uint32_t, 256> s_prodBpRegs{};
uint32_t s_prodBpMask = 0x00ffffffu;

inline uint32_t RegGet(uint32_t val, unsigned bits, unsigned shift) noexcept {
    return (val >> shift) & ((1u << bits) - 1u);
}

void ResetProducerShadow() noexcept {
    s_prodVtxDesc.fill(GX_NONE);
    s_prodVtxFmts = {};
    s_prodArrayStrides.fill(0);
    s_prodArrayData.fill(nullptr);
    s_prodArraySizes.fill(0);
    s_prodTexImage0.fill(0);
    s_prodTexMode1.fill(0);
    s_prodBpRegs.fill(0);
    s_prodBpMask = 0x00ffffffu;
}

void UpdateProducerShadow(const uint8_t* data, size_t size) noexcept {
    size_t pos = 0;
    while (pos < size) {
        const uint8_t op = data[pos];
        if (op == 0x00 || op == 0x48) {
            ++pos;
            continue;
        }
        if (op == 0x08) {
            if (pos + 6 > size) break;
            const uint8_t addr = data[pos + 1];
            const uint32_t val = (uint32_t(data[pos + 2]) << 24) | (uint32_t(data[pos + 3]) << 16) |
                                 (uint32_t(data[pos + 4]) << 8) | data[pos + 5];
            if (addr == 0x50) {
                for (unsigned i = 0; i <= 8; ++i)
                    s_prodVtxDesc[GX_VA_PNMTXIDX + i] = static_cast<GXAttrType>(RegGet(val, 1, i));
                s_prodVtxDesc[GX_VA_POS]  = static_cast<GXAttrType>(RegGet(val, 2, 9));
                s_prodVtxDesc[GX_VA_NRM]  = static_cast<GXAttrType>(RegGet(val, 2, 11));
                s_prodVtxDesc[GX_VA_CLR0] = static_cast<GXAttrType>(RegGet(val, 2, 13));
                s_prodVtxDesc[GX_VA_CLR1] = static_cast<GXAttrType>(RegGet(val, 2, 15));
            } else if (addr == 0x60) {
                for (unsigned i = 0; i < 8; ++i)
                    s_prodVtxDesc[GX_VA_TEX0 + i] = static_cast<GXAttrType>(RegGet(val, 2, i * 2));
            } else if (addr >= 0x70 && addr <= 0x77) {
                auto& vf = s_prodVtxFmts[addr - 0x70];
                vf.attrs[GX_VA_POS].cnt  = static_cast<GXCompCnt>(RegGet(val, 1, 0));
                vf.attrs[GX_VA_POS].type = static_cast<GXCompType>(RegGet(val, 3, 1));
                const uint32_t nrmCnt  = RegGet(val, 1, 9);
                const uint32_t nrmNbt3 = RegGet(val, 1, 31);
                vf.attrs[GX_VA_NRM].cnt  = nrmNbt3 ? GX_NRM_NBT3 : nrmCnt ? GX_NRM_NBT : GX_NRM_XYZ;
                vf.attrs[GX_VA_NRM].type = static_cast<GXCompType>(RegGet(val, 3, 10));
                vf.attrs[GX_VA_CLR0].cnt  = static_cast<GXCompCnt>(RegGet(val, 1, 13));
                vf.attrs[GX_VA_CLR0].type = static_cast<GXCompType>(RegGet(val, 3, 14));
                vf.attrs[GX_VA_CLR1].cnt  = static_cast<GXCompCnt>(RegGet(val, 1, 17));
                vf.attrs[GX_VA_CLR1].type = static_cast<GXCompType>(RegGet(val, 3, 18));
                vf.attrs[GX_VA_TEX0].cnt  = static_cast<GXCompCnt>(RegGet(val, 1, 21));
                vf.attrs[GX_VA_TEX0].type = static_cast<GXCompType>(RegGet(val, 3, 22));
            } else if (addr >= 0x80 && addr <= 0x87) {
                auto& vf = s_prodVtxFmts[addr - 0x80];
                vf.attrs[GX_VA_TEX1].cnt  = static_cast<GXCompCnt>(RegGet(val, 1, 0));
                vf.attrs[GX_VA_TEX1].type = static_cast<GXCompType>(RegGet(val, 3, 1));
                vf.attrs[GX_VA_TEX2].cnt  = static_cast<GXCompCnt>(RegGet(val, 1, 9));
                vf.attrs[GX_VA_TEX2].type = static_cast<GXCompType>(RegGet(val, 3, 10));
                vf.attrs[GX_VA_TEX3].cnt  = static_cast<GXCompCnt>(RegGet(val, 1, 18));
                vf.attrs[GX_VA_TEX3].type = static_cast<GXCompType>(RegGet(val, 3, 19));
                vf.attrs[GX_VA_TEX4].cnt  = static_cast<GXCompCnt>(RegGet(val, 1, 27));
                vf.attrs[GX_VA_TEX4].type = static_cast<GXCompType>(RegGet(val, 3, 28));
            } else if (addr >= 0x90 && addr <= 0x97) {
                auto& vf = s_prodVtxFmts[addr - 0x90];
                vf.attrs[GX_VA_TEX5].cnt  = static_cast<GXCompCnt>(RegGet(val, 1, 5));
                vf.attrs[GX_VA_TEX5].type = static_cast<GXCompType>(RegGet(val, 3, 6));
                vf.attrs[GX_VA_TEX6].cnt  = static_cast<GXCompCnt>(RegGet(val, 1, 14));
                vf.attrs[GX_VA_TEX6].type = static_cast<GXCompType>(RegGet(val, 3, 15));
                vf.attrs[GX_VA_TEX7].cnt  = static_cast<GXCompCnt>(RegGet(val, 1, 23));
                vf.attrs[GX_VA_TEX7].type = static_cast<GXCompType>(RegGet(val, 3, 24));
            } else if (addr >= 0xb0 && addr <= 0xbf) {
                const unsigned attrIdx = addr - 0xb0 + GX_VA_POS;
                if (attrIdx < GX_VA_MAX_ATTR) s_prodArrayStrides[attrIdx] = static_cast<uint8_t>(val);
            }
            pos += 6;
            continue;
        }
        if (op == 0x61) {
            if (pos + 5 > size) break;
            const uint8_t reg = data[pos + 1];
            const uint32_t raw = (uint32_t(data[pos + 2]) << 16) | (uint32_t(data[pos + 3]) << 8) | data[pos + 4];
            if (reg == 0xfe) {
                s_prodBpMask = raw;
            } else {
                s_prodBpRegs[reg] = (s_prodBpRegs[reg] & ~s_prodBpMask) | (raw & s_prodBpMask);
                s_prodBpMask = 0x00ffffffu;
                const uint32_t val = s_prodBpRegs[reg];
                if ((reg >= 0x80 && reg <= 0x9f) || (reg >= 0xa0 && reg <= 0xbf)) {
                    const uint32_t idx = reg - 0x80;
                    const uint32_t kind = (idx & 0x1f) / 4;
                    const uint32_t texId = (idx & 3) + (idx >= 0x20 ? 4 : 0);
                    if (texId < 8) {
                        if (kind == 1) s_prodTexMode1[texId] = val;
                        else if (kind == 2) s_prodTexImage0[texId] = val;
                    }
                }
            }
            pos += 5;
            continue;
        }
        if (op == 0x10) {
            if (pos + 5 > size) break;
            const uint32_t count = (uint32_t(data[pos + 1]) << 8) | data[pos + 2];
            const size_t pktLen = 5 + 4 * size_t(count + 1);
            if (pos + pktLen > size) break;
            pos += pktLen;
            continue;
        }
        break;
    }
}

struct KeyMapConfig {
    int dpadLeft = SDL_SCANCODE_LEFT;
    int dpadRight = SDL_SCANCODE_RIGHT;
    int dpadDown = SDL_SCANCODE_DOWN;
    int dpadUp = SDL_SCANCODE_UP;
    int btnPlus = SDL_SCANCODE_SPACE;
    int btnMinus = SDL_SCANCODE_TAB;
    int btnZ = SDL_SCANCODE_Z;
    int btnC = SDL_SCANCODE_C;
    int stickLeft = SDL_SCANCODE_A;
    int stickRight = SDL_SCANCODE_D;
    int stickDown = SDL_SCANCODE_S;
    int stickUp = SDL_SCANCODE_W;
    int btn2 = SDL_SCANCODE_2;
    int btn1 = SDL_SCANCODE_1;
    int btnB = SDL_SCANCODE_BACKSPACE;
    int btnA = SDL_SCANCODE_RETURN;
} g_keyMap;

void LoadKeyMapFromIni() {
#if defined(_WIN32)
    wchar_t exePath[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) == 0) return;
    const auto iniPath = (std::filesystem::path(exePath).parent_path() / L"ben10-settings.ini").wstring();
    auto rd = [&](const wchar_t* key, int defVal) -> int {
        return static_cast<int>(GetPrivateProfileIntW(L"Keyboard", key, defVal, iniPath.c_str()));
    };
    g_keyMap.dpadLeft = rd(L"DpadLeft", g_keyMap.dpadLeft);
    g_keyMap.dpadRight = rd(L"DpadRight", g_keyMap.dpadRight);
    g_keyMap.dpadDown = rd(L"DpadDown", g_keyMap.dpadDown);
    g_keyMap.dpadUp = rd(L"DpadUp", g_keyMap.dpadUp);
    g_keyMap.btnPlus = rd(L"BtnPlus", g_keyMap.btnPlus);
    g_keyMap.btnMinus = rd(L"BtnMinus", g_keyMap.btnMinus);
    g_keyMap.btnZ = rd(L"BtnZ", g_keyMap.btnZ);
    g_keyMap.btnC = rd(L"BtnC", g_keyMap.btnC);
    g_keyMap.stickLeft = rd(L"StickLeft", g_keyMap.stickLeft);
    g_keyMap.stickRight = rd(L"StickRight", g_keyMap.stickRight);
    g_keyMap.stickDown = rd(L"StickDown", g_keyMap.stickDown);
    g_keyMap.stickUp = rd(L"StickUp", g_keyMap.stickUp);
    g_keyMap.btn2 = rd(L"Btn2", g_keyMap.btn2);
    g_keyMap.btn1 = rd(L"Btn1", g_keyMap.btn1);
    g_keyMap.btnB = rd(L"BtnB", g_keyMap.btnB);
    g_keyMap.btnA = rd(L"BtnA", g_keyMap.btnA);
#endif
}

void InspectDisplayCopy(const aurora::gfx::TextureHandle& copy) {
    if (!copy) return;
    using namespace aurora::webgpu;
    aurora::gfx::render_worker::synchronize();
    const auto width = copy->size.width;
    const auto height = copy->size.height;
    const uint32_t stride = (width * 4 + 255) & ~255u;
    const uint64_t bytes = uint64_t(stride) * height;
    const wgpu::BufferDescriptor desc{
        .usage = wgpu::BufferUsage::MapRead | wgpu::BufferUsage::CopyDst, .size = bytes,
    };
    const auto buffer = g_device.CreateBuffer(&desc);
    const wgpu::TexelCopyTextureInfo source{.texture = copy->texture};
    const wgpu::TexelCopyBufferInfo destination{
        .layout = {.bytesPerRow = stride, .rowsPerImage = height}, .buffer = buffer,
    };
    auto encoder = g_device.CreateCommandEncoder();
    encoder.CopyTextureToBuffer(&source, &destination, &copy->size);
    const auto commands = encoder.Finish();
    g_queue.Submit(1, &commands);
    const auto future = buffer.MapAsync(wgpu::MapMode::Read, 0, bytes, wgpu::CallbackMode::WaitAnyOnly,
        [buffer, width, height, stride, bytes](wgpu::MapAsyncStatus status, wgpu::StringView) {
            if (status != wgpu::MapAsyncStatus::Success) {
                std::fprintf(stderr, "GX display-copy readback mapping failed.\n");
                return;
            }
            const auto* pixels = static_cast<const uint8_t*>(buffer.GetConstMappedRange(0, bytes));
            size_t nonBlack = 0;
            if (pixels) {
                for (uint32_t y = 0; y < height; ++y) {
                    for (uint32_t x = 0; x < width; ++x) {
                        const auto* pixel = pixels + size_t(y) * stride + x * 4;
                        nonBlack += (pixel[0] | pixel[1] | pixel[2]) != 0;
                    }
                }
                std::fprintf(stderr, "GX display-copy readback: %zu non-black pixels of %ux%u.\n",
                             nonBlack, width, height);
            }
            buffer.Unmap();
        });
    if (g_instance.WaitAny(future, 1000000000) != wgpu::WaitStatus::Success) {
        std::fprintf(stderr, "GX display-copy readback timed out.\n");
    }
}
uint32_t RemoteButton(SDL_Scancode key) {
    const int k = static_cast<int>(key);
    uint32_t mask = 0;
    if (k == g_keyMap.dpadLeft) mask |= 0x0001;
    if (k == g_keyMap.dpadRight) mask |= 0x0002;
    if (k == g_keyMap.dpadDown) mask |= 0x0004;
    if (k == g_keyMap.dpadUp) mask |= 0x0008;
    if (k == g_keyMap.btnPlus) mask |= 0x0010;
    if (k == g_keyMap.btnMinus) mask |= 0x1000;
    if (k == g_keyMap.btnZ) mask |= 0x2000;
    if (k == g_keyMap.btnC) mask |= 0x4000;
    if (k == g_keyMap.stickLeft) mask |= 0x10000;
    if (k == g_keyMap.stickRight) mask |= 0x20000;
    if (k == g_keyMap.stickDown) mask |= 0x40000;
    if (k == g_keyMap.stickUp) mask |= 0x80000;
    if (k == g_keyMap.btn2) mask |= 0x0100;
    if (k == g_keyMap.btn1) mask |= 0x0200;
    if (k == g_keyMap.btnB) mask |= 0x0400;
    if (k == g_keyMap.btnA) mask |= 0x0800;
    return mask;
}

void HandleKeyboard(const SDL_Event& event) {
    if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
        released |= held;
        held = 0;
    } else if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) {
        const auto button = RemoteButton(event.key.scancode);
        pressed |= button & ~held;
        held |= button;
    } else if (event.type == SDL_EVENT_KEY_UP) {
        const auto button = RemoteButton(event.key.scancode);
        released |= held & button;
        held &= ~button;
    }
}
}

extern "C" __declspec(dllexport) bool Ben10AuroraInitV2(const char* cache, bool visible) {
    AuroraConfig config{};
    config.appName = "Ben 10: Alien Force";
    config.userPath = cache;
    config.cachePath = cache;
    // Respect explicit user backend choice or default to Vulkan/Auto fallback.
    config.desiredBackend = [] {
        wchar_t buf[16]{};
        if (GetEnvironmentVariableW(L"BEN10_BACKEND", buf, 16) > 0) {
            if (_wcsicmp(buf, L"D3D12") == 0) return BACKEND_D3D12;
            if (_wcsicmp(buf, L"VULKAN") == 0) return BACKEND_VULKAN;
            if (_wcsicmp(buf, L"D3D11") == 0) return BACKEND_D3D11;
        }
        return BACKEND_VULKAN;
    }();
    config.windowWidth = [] {
        wchar_t buf[16]{};
        if (GetEnvironmentVariableW(L"BEN10_WIDTH", buf, 16) > 0) {
            int w = _wtoi(buf);
            if (w >= 320 && w <= 7680) return static_cast<uint32_t>(w);
        }
        return 640u;
    }();
    config.windowHeight = [] {
        wchar_t buf[16]{};
        if (GetEnvironmentVariableW(L"BEN10_HEIGHT", buf, 16) > 0) {
            int h = _wtoi(buf);
            if (h >= 240 && h <= 4320) return static_cast<uint32_t>(h);
        }
        return 480u;
    }();
    config.msaa = 1;
    config.vsync = [] {
        wchar_t buf[8]{};
        if (GetEnvironmentVariableW(L"BEN10_VSYNC", buf, 8) > 0) return buf[0] != L'0';
        return false; // Default to Mailbox/Immediate to avoid 30 FPS half-rate lock
    }();
    overlayVsync = config.vsync;
    LoadKeyMapFromIni();
    SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    config.startFullscreen = [] {
        wchar_t buf[8]{};
        return GetEnvironmentVariableW(L"BEN10_BORDERLESS", buf, 8) > 0 && buf[0] == L'1';
    }();
    config.startHidden = !visible;
    keyboardEnabled = visible;
    inspectCopies = GetEnvironmentVariableW(L"BEN10_GX_READBACK", nullptr, 0) != 0;
    config.logLevel = LOG_WARNING;
    const auto info = aurora_initialize(0, nullptr, &config);
    if (info.initializationStatus != AURORA_INITIALIZATION_SUCCESS) {
        std::fprintf(stderr, "Aurora initialization failed: %s\n",
                     info.initializationError ? info.initializationError : "unknown error");
        return false;
    }
    ResetProducerShadow();
    wchar_t widescreen[8]{};
    AuroraSetViewportPolicy(GetEnvironmentVariableW(L"BEN10_WIDESCREEN", widescreen, 8) > 0 && widescreen[0] == L'1'
                               ? AURORA_VIEWPORT_STRETCH : AURORA_VIEWPORT_FIT);
    wchar_t borderless[8]{};
    aurora_set_display_mode(GetEnvironmentVariableW(L"BEN10_BORDERLESS", borderless, 8) > 0 && borderless[0] == L'1'
                                ? AURORA_DISPLAY_MODE_BORDERLESS : AURORA_DISPLAY_MODE_WINDOWED);
    wchar_t renderScale[16]{};
    if (GetEnvironmentVariableW(L"BEN10_RENDER_SCALE", renderScale, 16) > 0) {
        const float scale = static_cast<float>(_wtof(renderScale));
        if (scale >= 0.5f && scale <= 4.f) VISetFrameBufferScale(scale);
    } else {
        // Default internal EFB scale to 1.0x native Wii resolution so integrated GPUs stay locked at 60 FPS.
        VISetFrameBufferScale(1.0f);
    }
    std::fprintf(stderr, "Live Aurora graphics backend: %d.\n", int(info.backend));
    return true;
}

// 0 = failed, 1 = submitted, 2 = window closed.
int EnsureFrameOpen() {
    if (frameOpen) return 1;
    for (auto event = aurora_update(); event && event->type != AURORA_NONE; ++event) {
        if (event->type == AURORA_EXIT) return 2;
        if (event->type == AURORA_SDL_EVENT) {
            if (event->sdl.type == SDL_EVENT_KEY_DOWN && !event->sdl.key.repeat &&
                event->sdl.key.scancode == SDL_SCANCODE_F1) {
                showOverlay = !showOverlay;
            }
            if (keyboardEnabled) HandleKeyboard(event->sdl);
        }
    }
    if (!aurora_begin_frame_window()) return 0;
    if (showOverlay) {
        ImGui::SetNextWindowBgAlpha(0.92f);
        if (ImGui::Begin("Ben 10 PC Settings (F1)", &showOverlay, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("Graphics backend: %d", static_cast<int>(aurora_get_backend()));
            ImGui::Text("Display refresh: %.1f Hz", aurora_get_display_refresh_rate());
            AuroraPresentTiming timing{};
            aurora_get_present_timing(&timing);
            ImGui::Text("Presented: %.1f FPS", timing.framesPerSecond);
            ImGui::Text("Frame time: %.2f ms (p95 %.2f ms)", timing.averageFrameTimeMs, timing.p95FrameTimeMs);
            ImGui::Text("Jitter: %.2f ms", timing.jitterMs);
            ImGui::Text("VI retraces: %u | GX copies: %u", overlayViCount.load(), overlayCopyCount);
            ImGui::Checkbox("Settings", &showSettings);
            if (showSettings) {
                if (ImGui::Checkbox("VSync", &overlayVsync)) aurora_enable_vsync(overlayVsync);
                if (ImGui::Button("Toggle 16:9")) AuroraSetViewportPolicy(AURORA_VIEWPORT_STRETCH);
                ImGui::SameLine();
                if (ImGui::Button("4:3")) AuroraSetViewportPolicy(AURORA_VIEWPORT_FIT);
                ImGui::TextUnformatted("FPS target follows the guest VI clock; unlock is experimental.");
            }
        }
        ImGui::End();
    }
    pendingUiFrame = aurora_end_frame_window();
    if (!aurora_begin_frame_gx()) {
        aurora_release_imgui_frame(pendingUiFrame);
        pendingUiFrame = nullptr;
        return 0;
    }
    // Re-bind active vertex arrays cleanly at the start of each GX frame in case guest RAM contents changed.
    s_prodArrayData.fill(nullptr);
    s_prodArraySizes.fill(0);
    frameOpen = true;
    return 1;
}

extern "C" __declspec(dllexport) int Ben10AuroraSubmitV2(const uint8_t* data, size_t size, bool present) {
    if (!frameOpen) {
        const int st = EnsureFrameOpen();
        if (st != 1) return st;
    }
    if (size > 0) {
        const uint8_t op = data[0];
        const bool isDraw = op >= 0x80 && op < 0xc0 && (op & 0xf8) != 0x88;
        if (!isDraw) UpdateProducerShadow(data, size);
        aurora::gx::fifo::write_data(data, static_cast<uint32_t>(size));
        aurora::gx::fifo::publish();
    } else if (!present) {
        AuroraGXSync();
    }
    if (present) {
        AuroraGXSync();
        static unsigned copies = 0;
        overlayCopyCount = ++copies;
        if (copies <= 5 || copies % 300 == 0) {
            const auto& state = aurora::gx::g_gxState;
            const auto scissor = aurora::gx::mapped_render_scissor();
            std::fprintf(stderr, "GX copy %u source=%06x size=%06x scissor=%d,%d %dx%d ready=%d\n",
                         copies, state.bpRegCache[0x49], state.bpRegCache[0x4a],
                         scissor.x, scissor.y, scissor.width, scissor.height, int(state.displayCopyProduced));
        }
        const auto sample = (inspectCopies && (copies == 5 || copies == 300 || copies == 660)) ? aurora::gx::g_gxState.displayCopyTexture : nullptr;
        aurora_end_frame_gx(pendingUiFrame);
        pendingUiFrame = nullptr;
        InspectDisplayCopy(sample);
        frameOpen = false;
    }
    return true;
}

extern "C" __declspec(dllexport) void Ben10AuroraNotifyViRetrace() {
    overlayViCount.fetch_add(1, std::memory_order_relaxed);
}

extern "C" __declspec(dllexport) void Ben10AuroraReadButtons(uint32_t* buttons) {
    buttons[0] = held;
    buttons[1] = pressed;
    buttons[2] = released;
    pressed = released = 0;
}

extern "C" __declspec(dllexport) unsigned Ben10AuroraPrepareTextureCopy(
    const void* destination, size_t available, const uint32_t* source, const uint32_t* target) {
    if (EnsureFrameOpen() != 1 || !destination || !source[2] || !source[3] || !target[0] || !target[1] ||
        source[2] > 1024 || source[3] > 1024 || target[0] > 1024 || target[1] > 1024) return 0;
    switch (target[2]) {
    case GX_TF_Z8: case GX_TF_Z16: case GX_TF_Z24X8:
    case GX_TF_I4: case GX_TF_I8: case GX_TF_IA4: case GX_TF_IA8:
    case GX_TF_RGB565: case GX_TF_RGB5A3: case GX_TF_RGBA8:
        break;
    default: return 0;
    }
    const auto length = GXGetTexBufferSize(target[0], target[1], target[2], false, 0);
    if (!length || length > available) return 0;
    GXSetTexCopySrc(source[0], source[1], source[2], source[3]);
    GXSetTexCopyDst(target[0], target[1], static_cast<GXTexFmt>(target[2]), target[3] != 0);
    GXCmd1u8(GX_AURORA);
    GXCmd1u16(GX_AURORA_LOAD_COPY_DEST);
    GXCmd1u64(reinterpret_cast<uintptr_t>(destination));
    return length;
}

extern "C" __declspec(dllexport) bool Ben10AuroraReadGamepad(
    unsigned chan, uint32_t* outBtns, uint32_t* outStickX, uint32_t* outStickY) {
    if (chan > 1) return false;
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    if (!ids || static_cast<int>(chan) >= count) {
        if (ids) SDL_free(ids);
        return false;
    }
    SDL_Gamepad* pad = SDL_OpenGamepad(ids[chan]);
    SDL_free(ids);
    if (!pad) return false;
    uint32_t wpad = 0;
    if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_LEFT)) wpad |= 0x0001;
    if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) wpad |= 0x0002;
    if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_DOWN)) wpad |= 0x0004;
    if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_UP)) wpad |= 0x0008;
    if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_START)) wpad |= 0x0010;
    if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_BACK)) wpad |= 0x1000;
    if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_SOUTH)) wpad |= 0x0800; // A
    if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_EAST)) wpad |= 0x0400;  // B
    if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_WEST)) wpad |= 0x0200;  // 1
    if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_NORTH)) wpad |= 0x0100; // 2
    if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) ||
        SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 8000) wpad |= 0x2000;
    if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) ||
        SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 8000) wpad |= 0x4000;
    *outBtns = wpad;
    auto norm = [](Sint16 v) -> uint32_t {
        if (v > -7849 && v < 7849) return 0;
        float f = static_cast<float>(v) / 32767.0f;
        f = std::clamp(f, -1.0f, 1.0f);
        return std::bit_cast<uint32_t>(f);
    };
    *outStickX = norm(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX));
    *outStickY = norm(static_cast<Sint16>(-static_cast<int>(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY))));
    SDL_CloseGamepad(pad);
    return true;
}
extern "C" __declspec(dllexport) unsigned Ben10AuroraBindTexture(unsigned id, const void* data, size_t available) {
    if (EnsureFrameOpen() != 1 || id >= 8) return 0;
    const uint32_t image0 = s_prodTexImage0[id];
    const uint32_t mode1  = s_prodTexMode1[id];
    const auto format = (image0 >> 20) & 15;
    switch (format) {
    case GX_TF_I4: case GX_TF_I8: case GX_TF_IA4: case GX_TF_IA8:
    case GX_TF_RGB565: case GX_TF_RGB5A3: case GX_TF_RGBA8: case GX_TF_CMPR:
    case GX_TF_C4: case GX_TF_C8: case GX_TF_C14X2:
        break;
    default: return 0;
    }
    const auto lod = ((mode1 >> 8) & 255) / 16;
    const auto size = GXGetTexBufferSize((image0 & 1023) + 1, ((image0 >> 10) & 1023) + 1,
                                        format, lod != 0, lod);
    if (!data || size == 0 || size > available) return 0;
    GXCmd1u8(GX_AURORA);
    GXCmd1u16(GX_AURORA_LOAD_TEX_POINTER);
    GXCmd1u8(id);
    GXCmd1u64(reinterpret_cast<uintptr_t>(data));
    return size;
}

extern "C" __declspec(dllexport) unsigned Ben10AuroraLoadTlut(unsigned idx, const void* data, unsigned format, unsigned entries) {
    if (EnsureFrameOpen() != 1 || idx >= 20 || !data || entries == 0) return 0;
    GXCmd1u8(GX_AURORA);
    GXCmd1u16(GX_AURORA_LOAD_TLUT_POINTER);
    GXCmd1u8(idx);
    GXCmd1u64(reinterpret_cast<uintptr_t>(data));
    GXCmd1u32(format);
    GXCmd1u16(entries);
    return entries;
}

extern "C" __declspec(dllexport) unsigned Ben10AuroraVertexSize(unsigned format) {
    if (format >= GX_MAX_VTXFMT) return 0;
    using namespace aurora::gx;
    unsigned size = 0;
    const auto& vf = s_prodVtxFmts[format];
    for (int i = GX_VA_PNMTXIDX; i <= GX_VA_TEX7; ++i) {
        const auto descriptor = s_prodVtxDesc[i];
        if (descriptor == GX_NONE) continue;
        const auto& attr = vf.attrs[i];
        const auto kind = static_cast<GXAttr>(i);
        size += descriptor == GX_DIRECT ? comp_type_size(kind, attr.type) * comp_cnt_count(kind, attr.cnt) :
            (descriptor == GX_INDEX8 ? 1 : 2) * (kind == GX_VA_NRM && attr.cnt == GX_NRM_NBT3 ? 3 : 1);
    }
    return size;
}

extern "C" __declspec(dllexport) int Ben10AuroraBindDrawArrays(
    const uint8_t* draw, unsigned stride, const uint8_t* const* bases, const size_t* available) {
    if (EnsureFrameOpen() != 1) return 0;
    using namespace aurora::gx;
    const unsigned count = (unsigned(draw[1]) << 8) | draw[2];
    const auto& format = s_prodVtxFmts[draw[0] & 7];
    unsigned offset = 0;
    int bindings = 0;
    for (int i = GX_VA_PNMTXIDX; i <= GX_VA_TEX7; ++i) {
        const auto descriptor = s_prodVtxDesc[i];
        if (descriptor == GX_NONE) continue;
        const auto kind = static_cast<GXAttr>(i);
        const auto& attr = format.attrs[i];
        const unsigned componentBytes = comp_type_size(kind, attr.type);
        const unsigned components = comp_cnt_count(kind, attr.cnt);
        if (descriptor == GX_DIRECT) {
            offset += componentBytes * components;
            continue;
        }
        if (i < GX_VA_POS) return -1;
        const unsigned slot = i - GX_VA_POS;
        const unsigned indexBytes = descriptor == GX_INDEX8 ? 1 : 2;
        const unsigned indices = kind == GX_VA_NRM && attr.cnt == GX_NRM_NBT3 ? 3 : 1;
        if (offset + indices * indexBytes > stride) return -1;
        unsigned maxIndex = 0;
        for (unsigned vertex = 0; vertex < count; ++vertex) {
            auto* p = draw + 3 + size_t(vertex) * stride + offset;
            for (unsigned n = 0; n < indices; ++n, p += indexBytes) {
                const unsigned index = indexBytes == 1 ? p[0] : (unsigned(p[0]) << 8) | p[1];
                maxIndex = std::max(maxIndex, index);
            }
        }
        const auto arrayStride = s_prodArrayStrides[i];
        const size_t bytes = size_t(maxIndex) * arrayStride + componentBytes * components;
        const size_t alignedBytes = (bytes + 3) & ~size_t{3};
        if (!bases[slot] || alignedBytes > available[slot]) return -1;
        if (s_prodArrayData[i] != bases[slot] || s_prodArraySizes[i] < alignedBytes) {
            const size_t grown = std::bit_ceil(alignedBytes);
            const size_t finalSize = grown <= available[slot] ? grown : alignedBytes;
            GXSetArray(kind, bases[slot], static_cast<u32>(finalSize), arrayStride);
            s_prodArrayData[i] = bases[slot];
            s_prodArraySizes[i] = finalSize;
        }
        ++bindings;
        offset += indexBytes * indices;
    }
    return bindings;
}
extern "C" __declspec(dllexport) void Ben10AuroraShutdown() {
    if (frameOpen) {
        AuroraGXSync();
        aurora_end_frame();
        frameOpen = false;
    }
    ResetProducerShadow();
    aurora_shutdown();
}
