#include <aurora/aurora.h>
#include <aurora/event.h>
#include <dolphin/gx/GXAurora.h>
#include <dolphin/gx/GXVert.h>
#include <dolphin/gx/GXTexture.h>
#include <dolphin/gx/GXFrameBuffer.h>
#include <dolphin/gx/GXGeometry.h>
#include <dolphin/vi.h>
#include <algorithm>
#include <bit>
#include <dolphin/gx/GXCommandList.h>
#include "gx/gx.hpp"
#include "gfx/render_worker.hpp"

#include <cstdint>
#include <cstdio>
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
    switch (key) {
    case SDL_SCANCODE_LEFT: return 0x0001;
    case SDL_SCANCODE_RIGHT: return 0x0002;
    case SDL_SCANCODE_DOWN: return 0x0004;
    case SDL_SCANCODE_UP: return 0x0008;
    case SDL_SCANCODE_SPACE: return 0x0010;
    case SDL_SCANCODE_Z: return 0x2000;
    case SDL_SCANCODE_C: return 0x4000;
    case SDL_SCANCODE_A: return 0x10000;
    case SDL_SCANCODE_D: return 0x20000;
    case SDL_SCANCODE_S: return 0x40000;
    case SDL_SCANCODE_W: return 0x80000;
    case SDL_SCANCODE_2: return 0x0100;
    case SDL_SCANCODE_1: return 0x0200;
    case SDL_SCANCODE_BACKSPACE: return 0x0400;
    case SDL_SCANCODE_RETURN: return 0x0800;
    default: return 0;
    }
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
        return GetEnvironmentVariableW(L"BEN10_VSYNC", buf, 8) == 0 || buf[0] != L'0';
    }();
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
    wchar_t widescreen[8]{};
    AuroraSetViewportPolicy(GetEnvironmentVariableW(L"BEN10_WIDESCREEN", widescreen, 8) > 0 && widescreen[0] == L'1'
                               ? AURORA_VIEWPORT_16_9 : AURORA_VIEWPORT_FIT);
    wchar_t borderless[8]{};
    aurora_set_display_mode(GetEnvironmentVariableW(L"BEN10_BORDERLESS", borderless, 8) > 0 && borderless[0] == L'1'
                                ? AURORA_DISPLAY_MODE_BORDERLESS : AURORA_DISPLAY_MODE_WINDOWED);
    wchar_t renderScale[16]{};
    if (GetEnvironmentVariableW(L"BEN10_RENDER_SCALE", renderScale, 16) > 0) {
        const float scale = static_cast<float>(_wtof(renderScale));
        if (scale >= 1.f && scale <= 2.f) VISetFrameBufferScale(scale);
    }
    std::fprintf(stderr, "Live Aurora graphics backend: %d.\n", int(info.backend));
    return true;
}

// 0 = failed, 1 = submitted, 2 = window closed.
extern "C" __declspec(dllexport) int Ben10AuroraSubmitV2(const uint8_t* data, size_t size, bool present) {
    if (!frameOpen) {
        for (auto event = aurora_update(); event && event->type != AURORA_NONE; ++event) {
            if (event->type == AURORA_EXIT) return 2;
            if (keyboardEnabled && event->type == AURORA_SDL_EVENT) HandleKeyboard(event->sdl);
        }
        if (!aurora_begin_frame()) return false;
        frameOpen = true;
    }
    for (size_t i = 0; i < size; ++i) GXCmd1u8(data[i]);
    if (size == 0) AuroraGXSync();
    if (present) {
        AuroraGXSync();
        static unsigned copies = 0;
        if (++copies <= 5 || copies % 300 == 0) {
            const auto& state = aurora::gx::g_gxState;
            const auto scissor = aurora::gx::mapped_render_scissor();
            std::fprintf(stderr, "GX copy %u source=%06x size=%06x scissor=%d,%d %dx%d ready=%d\n",
                         copies, state.bpRegCache[0x49], state.bpRegCache[0x4a],
                         scissor.x, scissor.y, scissor.width, scissor.height, int(state.displayCopyProduced));
        }
        const auto sample = (inspectCopies && (copies == 5 || copies == 300 || copies == 660)) ? aurora::gx::g_gxState.displayCopyTexture : nullptr;
        aurora_end_frame();
        InspectDisplayCopy(sample);
        frameOpen = false;
    }
    return true;
}

extern "C" __declspec(dllexport) void Ben10AuroraReadButtons(uint32_t* buttons) {
    buttons[0] = held;
    buttons[1] = pressed;
    buttons[2] = released;
    pressed = released = 0;
}

extern "C" __declspec(dllexport) unsigned Ben10AuroraPrepareTextureCopy(
    const void* destination, size_t available, const uint32_t* source, const uint32_t* target) {
    if (!frameOpen || !destination || !source[2] || !source[3] || !target[0] || !target[1] ||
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
extern "C" __declspec(dllexport) unsigned Ben10AuroraBindTexture(unsigned id, const void* data, size_t available) {
    if (!frameOpen || id >= 8) return 0;
    // The vertex-layout query drains GX state before the bridge binds this draw's textures.
    const auto& slot = aurora::gx::g_gxState.loadedTextures[id];
    const auto format = (slot.image0 >> 20) & 15;
    switch (format) {
    case GX_TF_I4: case GX_TF_I8: case GX_TF_IA4: case GX_TF_IA8:
    case GX_TF_RGB565: case GX_TF_RGB5A3: case GX_TF_RGBA8: case GX_TF_CMPR:
    case GX_TF_C4: case GX_TF_C8: case GX_TF_C14X2:
        break;
    default: return 0;
    }
    const auto lod = ((slot.mode1 >> 8) & 255) / 16;
    const auto size = GXGetTexBufferSize((slot.image0 & 1023) + 1, ((slot.image0 >> 10) & 1023) + 1,
                                        format, lod != 0, lod);
    if (!data || size == 0 || size > available) return 0;
    GXCmd1u8(GX_AURORA);
    GXCmd1u16(GX_AURORA_LOAD_TEX_POINTER);
    GXCmd1u8(id);
    GXCmd1u64(reinterpret_cast<uintptr_t>(data));
    return size;
}

extern "C" __declspec(dllexport) unsigned Ben10AuroraLoadTlut(unsigned idx, const void* data, unsigned format, unsigned entries) {
    if (!frameOpen || idx >= 20 || !data || entries == 0) return 0;
    GXCmd1u8(GX_AURORA);
    GXCmd1u16(GX_AURORA_LOAD_TLUT_POINTER);
    GXCmd1u8(idx);
    GXCmd1u64(reinterpret_cast<uintptr_t>(data));
    GXCmd1u32(format);
    GXCmd1u16(entries);
    return entries;
}

extern "C" __declspec(dllexport) unsigned Ben10AuroraVertexSize(unsigned format) {
    if (!frameOpen || format >= GX_MAX_VTXFMT) return 0;
    AuroraGXSync();
    using namespace aurora::gx;
    unsigned size = 0;
    for (int i = GX_VA_PNMTXIDX; i <= GX_VA_TEX7; ++i) {
        const auto descriptor = g_gxState.vtxDesc[i];
        if (descriptor == GX_NONE) continue;

        const auto& attr = g_gxState.vtxFmts[format].attrs[i];
        const auto kind = static_cast<GXAttr>(i);
        size += descriptor == GX_DIRECT ? comp_type_size(kind, attr.type) * comp_cnt_count(kind, attr.cnt) :
            (descriptor == GX_INDEX8 ? 1 : 2) * (kind == GX_VA_NRM && attr.cnt == GX_NRM_NBT3 ? 3 : 1);
    }
    return size;
}

extern "C" __declspec(dllexport) int Ben10AuroraBindDrawArrays(
    const uint8_t* draw, unsigned stride, const uint8_t* const* bases, const size_t* available) {
    using namespace aurora::gx;
    const unsigned count = (unsigned(draw[1]) << 8) | draw[2];
    const auto& format = g_gxState.vtxFmts[draw[0] & 7];
    unsigned offset = 0;
    int bindings = 0;
    for (int i = GX_VA_PNMTXIDX; i <= GX_VA_TEX7; ++i) {
        const auto descriptor = g_gxState.vtxDesc[i];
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
        const auto& bound = g_gxState.arrays[i];
        const auto arrayStride = bound.stride;
        const size_t bytes = size_t(maxIndex) * arrayStride + componentBytes * components;
        const size_t alignedBytes = (bytes + 3) & ~size_t{3};
        if (!bases[slot] || alignedBytes > available[slot]) return -1;
        if (bound.data != bases[slot] || bound.size < alignedBytes) {
            const size_t grown = std::bit_ceil(alignedBytes);
            GXSetArray(kind, bases[slot], static_cast<u32>(grown <= available[slot] ? grown : alignedBytes), arrayStride);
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
    aurora_shutdown();
}
