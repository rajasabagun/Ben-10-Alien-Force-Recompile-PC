cmake_minimum_required(VERSION 3.25)
project(Ben10TranslatedCode LANGUAGES CXX)

set(WIICOMPILED_ROOT "${CMAKE_CURRENT_LIST_DIR}/../work/wiicompiled" CACHE PATH "WiiCompiled source checkout")
set(BEN10_GENERATED "${CMAKE_CURRENT_LIST_DIR}/../work/ben10-recomp" CACHE PATH "Ben 10 translation directory")
include("${BEN10_GENERATED}/build_shards/shards.cmake")

add_library(ben10-translated STATIC ${MKW_BASE_COMMON_SHARDS})
target_compile_features(ben10-translated PRIVATE cxx_std_20)
target_include_directories(ben10-translated PRIVATE
    "${WIICOMPILED_ROOT}/runtime/include"
    "${BEN10_GENERATED}"
)
target_compile_definitions(ben10-translated PRIVATE
    NOMINMAX
    MKW_TRANSLATED_GUEST_REGION=${MKW_TRANSLATED_GUEST_REGION}
)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(ben10-translated PRIVATE -march=x86-64-v3 -fno-fast-math -ffp-contract=off)
endif()


if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    enable_language(ASM)
    # General flat loads must use the checked path for device-backed registers.
    set(runtime_headers "${WIICOMPILED_ROOT}/runtime/include")
    set(boot_headers "${CMAKE_CURRENT_BINARY_DIR}/boot-include")
    file(GLOB_RECURSE headers CONFIGURE_DEPENDS RELATIVE "${runtime_headers}" "${runtime_headers}/*")
    list(REMOVE_ITEM headers "guest_abi/memory_access.h")
    foreach(header IN LISTS headers)
        configure_file("${runtime_headers}/${header}" "${boot_headers}/${header}" COPYONLY)
    endforeach()
    set(memory_header "${runtime_headers}/guest_abi/memory_access.h")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${memory_header}")
    file(READ "${memory_header}" memory_access)
    string(REPLACE "if (GuestFlat::RequiresCheckedAccess()) return Memory::Read"
        "if (GuestFlat::RequiresCheckedAccess() || IsMmioAddress(address)) return Memory::Read"
        memory_access "${memory_access}")
    string(REPLACE "const uint64_t bits = GuestFlat::RequiresCheckedAccess()"
        "const uint64_t bits = GuestFlat::RequiresCheckedAccess() || IsMmioAddress(address)"
        memory_access "${memory_access}")
    file(CONFIGURE OUTPUT "${boot_headers}/guest_abi/memory_access.h"
        CONTENT "${memory_access}" @ONLY)
    target_include_directories(ben10-translated BEFORE PRIVATE "${boot_headers}")
    set(runtime "${WIICOMPILED_ROOT}/runtime")
    # Insert the Ben 10 device hook before WiiCompiled's strict MMIO fallback.
    set(memory_source "${runtime}/src/memory.cpp")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${memory_source}")
    file(READ "${memory_source}" memory)
    foreach(anchor IN ITEMS
        "HollywoodGpio_Read32(addr, value)"
        "HollywoodGpio_Write32(addr, val)"
        "ThrowMmioReadBlocked(addr, sizeof(uint16_t));"
        "GX_HLE_FIFO_Write16(val);\n        return;\n    }\n    if (IsMmioAddress(addr)) {")
        string(FIND "${memory}" "${anchor}" anchor_position)
        if(anchor_position EQUAL -1)
            message(FATAL_ERROR "WiiCompiled memory hook site changed: ${anchor}")
        endif()
    endforeach()
    string(REPLACE "HollywoodGpio_Read32(addr, value)"
        "Ben10MmioRead32(addr, value) || HollywoodGpio_Read32(addr, value)" memory "${memory}")
    string(REPLACE "HollywoodGpio_Write32(addr, val)"
        "Ben10MmioWrite32(addr, val) || HollywoodGpio_Write32(addr, val)" memory "${memory}")
    string(REPLACE "ThrowMmioReadBlocked(addr, sizeof(uint16_t));"
        "if (uint16_t value = 0; Ben10MmioRead16(addr, value)) return value;\n        ThrowMmioReadBlocked(addr, sizeof(uint16_t));"
        memory "${memory}")
    string(REPLACE "GX_HLE_FIFO_Write16(val);\n        return;\n    }\n    if (IsMmioAddress(addr)) {"
        "GX_HLE_FIFO_Write16(val);\n        return;\n    }\n    if (IsMmioAddress(addr)) {\n        if (Ben10MmioWrite16(addr, val)) return;"
        memory "${memory}")
    set(boot_memory "${CMAKE_CURRENT_BINARY_DIR}/ben10-memory.cpp")
    file(CONFIGURE OUTPUT "${boot_memory}" CONTENT
        "#include <cstdint>\nbool Ben10MmioRead32(uint32_t, uint32_t&);\nbool Ben10MmioWrite32(uint32_t, uint32_t);\nbool Ben10MmioRead16(uint32_t, uint16_t&);\nbool Ben10MmioWrite16(uint32_t, uint16_t);\n${memory}"
        @ONLY)
    # Insert diagnostic hooks in copies of the affected translated shards.
    set(ipc_anchor "extern \"C\" void func_803B3884(CpuContext* MKW_RESTRICT ctx)\n{")
    set(ipc_code "if (Ben10HandleIosRequest(ctx)) return;")
    set(sc_anchor "extern \"C\" void func_803B7BDC(CpuContext* MKW_RESTRICT ctx)\n{")
    set(sc_code "Ben10PumpIosReplies(ctx);")
    set(dvd_anchor "MKW_STATIC_TRANSLATED_CALL(0x8037E000u, func_8037E000, ctx);")
    set(dvd_code "Ben10DrainIosReplies(ctx);")
    set(ave_anchor "extern \"C\" void func_80384D28(CpuContext* MKW_RESTRICT ctx)\n{")
    set(ave_code "if (Ben10WriteVideoEncoder(ctx)) return;")
    set(draw_done_anchor "loc_803922AC:\n{")
    set(draw_done_code "Ben10CompleteIdleGx(ctx, r1);")
    set(flip_anchor "extern \"C\" void func_8010E9C8(CpuContext* MKW_RESTRICT ctx)\n{")
    set(flip_code "Ben10ServiceBeforeFlip(ctx);")
    set(map_update_anchor "loc_801954C8:\n{")
    set(map_update_code [=[Ben10ServiceCheckpointAudio(ctx, r1, "map update complete");]=])
    set(map_draw_anchor "ctx->lr = 0x801954E0u;")
    set(map_draw_code [=[Ben10ServiceCheckpointAudio(ctx, r1, "map draw entry");]=])
    set(loader_frame_anchor "loc_8015FC80:\n{")
    set(loader_frame_code [=[Ben10ServiceCheckpointAudio(ctx, r1, "loader frame end");]=])
    set(loader_draw_anchor "ctx->lr = 0x8015FC44u;")
    set(loader_draw_code [=[Ben10ServiceCheckpointAudio(ctx, r1, "loader draw entry");]=])
    set(fullscreen_draw_anchor "ctx->lr = 0x8015F754u;")
    set(fullscreen_draw_code [=[Ben10ServiceCheckpointAudio(ctx, r1, "fullscreen loader draw entry");]=])
    set(fullscreen_end_anchor "ctx->lr = 0x8015F794u;")
    set(fullscreen_end_code [=[Ben10ServiceCheckpointAudio(ctx, r1, "fullscreen loader draw complete");]=])
    set(loader_phase_hooks)
    foreach(phase IN ITEMS
        "8015FDFC|loader game thread"
        "8015FDEC|loader loading screen"
        "8015FE48|loader map"
        "8015FE94|loader regions"
        "8015FFD8|loader streamed cinematic"
        "80160030|loader objects")
        string(REPLACE "|" ";" fields "${phase}")
        list(GET fields 0 address)
        list(GET fields 1 label)
        set(hook "loader_${address}")
        set(${hook}_anchor "extern \"C\" void func_${address}(CpuContext* MKW_RESTRICT ctx)\n{")
        set(${hook}_code "Ben10ServiceCheckpointAudio(ctx, ctx->gpr[1], \"${label}\");")
        list(APPEND loader_phase_hooks "${hook}")
    endforeach()
    set(safety_frame_anchor "loc_80369F14:\n{")
    set(safety_frame_code [=[Ben10ServiceCheckpointAudio(ctx, r1, "safety screen frame start");]=])
    set(safety_draw_anchor "MKW_STATIC_TRANSLATED_CALL(0x80369854u, func_80369854, ctx);")
    set(safety_draw_code [=[Ben10ServiceCheckpointAudio(ctx, ctx->gpr[1], "safety warning draw complete");]=])
    set(lc_store_anchor "extern \"C\" void func_8036CA18(CpuContext* MKW_RESTRICT ctx)\n{")
    set(lc_store_code "Ben10StoreLockedCache(ctx); return;")
    set(movie_decode_anchor "ctx->lr = 0x80104A70u;")
    set(movie_decode_code [=[Ben10ServiceCheckpointAudio(ctx, r1, "movie decode entry");]=])
    set(movie_draw_anchor "ctx->lr = 0x80104AF4u;")
    set(movie_draw_code [=[Ben10ServiceCheckpointAudio(ctx, r1, "movie draw entry");]=])
    set(movie_end_anchor "ctx->lr = 0x80104BC4u;")
    set(movie_end_code [=[Ben10ServiceCheckpointAudio(ctx, r1, "movie draw complete");]=])
    set(retrace_anchor "loc_803831CC:\n{")
    # The host waits for the field and runs the interrupt handler here. Skip
    # OSSleepThread since the guest retrace counter has already advanced.
    set(retrace_code "Ben10DeliverViRetrace(ctx, r1); goto loc_803831E0;")
    set(sleep_anchor "extern \"C\" void func_803751DC(CpuContext* MKW_RESTRICT ctx)\n{")
    set(sleep_code "if (Ben10CheckBootSleep(ctx)) return;")
    set(dvd_status_anchor "extern \"C\" void func_8037E0D8(CpuContext* MKW_RESTRICT ctx)\n{")
    set(dvd_status_code "Ben10DrainIosReplies(ctx);")
    # The host sample clock has no analog SRC settling period to calibrate.
    set(ai_src_anchor "extern \"C\" void func_80386DAC(CpuContext* MKW_RESTRICT ctx)\n{")
    set(ai_src_code "return;")
    set(dsp_begin_anchor "extern \"C\" void func_8038F174(CpuContext* MKW_RESTRICT ctx)\n{")
    set(dsp_begin_code "Ben10BeginDspTask();")
    set(dsp_ready_anchor "loc_803889C8:\n{")
    set(dsp_ready_code "if (MemoryInline::FlatRead32(r13 - 22824) == 0) Ben10CompleteDspTask(ctx, r1);")
    # Keep the translated WPAD channel initialization with no paired remotes.
    set(wud_anchor "extern \"C\" void func_803CB4C4(CpuContext* MKW_RESTRICT ctx)\n{")
    set(wud_code "Ben10InitDisconnectedWud(ctx); return;")
    set(kpad_anchor "extern \"C\" void func_803FDF30(CpuContext* MKW_RESTRICT ctx)\n{")
    set(kpad_code "if (Ben10ReadKeyboardRemote(ctx)) return;")
    set(probe_anchor "extern \"C\" void func_803BECB4(CpuContext* MKW_RESTRICT ctx)\n{")
    set(probe_code "if (Ben10ProbeKeyboardRemote(ctx)) return;")
    set(wpad_info_anchor "extern \"C\" void func_803BEF74(CpuContext* MKW_RESTRICT ctx)\n{")
    set(wpad_info_code "if (Ben10GetKeyboardRemoteInfo(ctx)) return;")
    set(loader_anchor "extern \"C\" void func_8001B1A8(CpuContext* MKW_RESTRICT ctx)\n{")
    set(loader_code "if (Ben10RunStartupLoader(ctx)) return;")
    set(copy_src_anchor "extern \"C\" void func_80392BE0(CpuContext* MKW_RESTRICT ctx)\n{")
    set(copy_src_code "Ben10TrackTexCopySource(ctx);")
    set(copy_dst_anchor "extern \"C\" void func_80392C44(CpuContext* MKW_RESTRICT ctx)\n{")
    set(copy_dst_code "Ben10TrackTexCopyDestination(ctx);")
    set(loader_wait_anchor "extern \"C\" void func_80160BC0(CpuContext* MKW_RESTRICT ctx)\n{")
    set(loader_wait_code "Ben10BeginLoaderWait(ctx);")
    set(loader_poll_anchor "loc_80160BE0:\n{")
    set(loader_poll_code "Ben10CheckLoaderWaitContext(r1, r13, r31);")
    set(loader_return_anchor "loc_80160BFC:\n{")
    set(loader_return_code "Ben10CheckLoaderWaitReturn(r1, r13, r31);")
    set(loader_yield_anchor "extern \"C\" void func_8001B1F0(CpuContext* MKW_RESTRICT ctx)\n{")
    set(loader_yield_code "if (Ben10YieldLoaderWait(ctx)) return;")
    set(hooks ipc sc dvd ave draw_done flip map_update map_draw loader_frame loader_draw fullscreen_draw fullscreen_end ${loader_phase_hooks} safety_frame safety_draw lc_store movie_decode movie_draw movie_end retrace sleep dvd_status ai_src dsp_begin dsp_ready wud kpad probe wpad_info loader copy_src copy_dst loader_wait loader_poll loader_return loader_yield)
    foreach(hook IN LISTS hooks)
        set(count_${hook} 0)
    endforeach()
    set(boot_hook_sources)
    foreach(shard IN LISTS MKW_BASE_COMMON_SHARDS)
        file(READ "${shard}" source)
        set(changed FALSE)
        foreach(hook IN LISTS hooks)
            set(anchor "${${hook}_anchor}")
            string(FIND "${source}" "${anchor}" position)
            if(position GREATER_EQUAL 0)
                math(EXPR count_${hook} "${count_${hook}} + 1")
                string(REPLACE "${anchor}" "${anchor}\n    ${${hook}_code}" source "${source}")
                set(changed TRUE)
            endif()
        endforeach()
        if(changed)
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${shard}")
            get_filename_component(shard_dir "${shard}" DIRECTORY)
            get_filename_component(shard_name "${shard}" NAME)
            set(boot_source "${CMAKE_CURRENT_BINARY_DIR}/ben10-boot-${shard_name}")
            file(CONFIGURE OUTPUT "${boot_source}"
                CONTENT "#include \"guest_abi/guest_abi.h\"\nbool Ben10HandleIosRequest(CpuContext*);\nvoid Ben10PumpIosReplies(CpuContext*);\nvoid Ben10DrainIosReplies(CpuContext*);\nbool Ben10WriteVideoEncoder(CpuContext*);\nvoid Ben10CompleteIdleGx(CpuContext*, uint32_t);\nvoid Ben10DeliverViRetrace(CpuContext*, uint32_t);\nvoid Ben10ServiceBeforeFlip(CpuContext*);\nvoid Ben10StoreLockedCache(CpuContext*);\nvoid Ben10ServiceCheckpointAudio(CpuContext*, uint32_t, const char*);\nbool Ben10CheckBootSleep(CpuContext*);\nvoid Ben10BeginDspTask();\nvoid Ben10CompleteDspTask(CpuContext*, uint32_t);\nvoid Ben10InitDisconnectedWud(CpuContext*);\nbool Ben10ReadKeyboardRemote(CpuContext*);\nbool Ben10ProbeKeyboardRemote(CpuContext*);\nbool Ben10GetKeyboardRemoteInfo(CpuContext*);\nbool Ben10RunStartupLoader(CpuContext*);\nvoid Ben10TrackTexCopySource(CpuContext*);\nvoid Ben10TrackTexCopyDestination(CpuContext*);\nvoid Ben10BeginLoaderWait(CpuContext*);\nbool Ben10YieldLoaderWait(CpuContext*);\nvoid Ben10CheckLoaderWaitContext(uint32_t, uint32_t, uint32_t);\nvoid Ben10CheckLoaderWaitReturn(uint32_t, uint32_t, uint32_t);\n${source}"
                @ONLY)
            set_property(SOURCE "${boot_source}" APPEND PROPERTY INCLUDE_DIRECTORIES "${shard_dir}")
            list(APPEND boot_hook_sources "${boot_source}")
        endif()
    endforeach()
    foreach(hook IN LISTS hooks)
        if(NOT count_${hook} EQUAL 1)
            message(FATAL_ERROR "Expected one Ben 10 ${hook} hook site")
        endif()
    endforeach()
    # Reuse the WiiCompiled mixer while the translated game owns DSP interrupts.
    set(ax_dir "${runtime}/src/hle/audio")
    set(ax_source "${ax_dir}/ax_mix.cpp")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ax_source}")
    file(READ "${ax_source}" ax_mix)
    string(REPLACE [=[#include "audio_backend.h"]=] "" ax_mix "${ax_mix}")
    set(ax_anchor "    bool MixBusy() {")
    string(FIND "${ax_mix}" "${ax_anchor}" ax_anchor_pos)
    if(ax_anchor_pos EQUAL -1)
        message(FATAL_ERROR "WiiCompiled AX mixer hook site changed")
    endif()
    string(REPLACE "${ax_anchor}" [=[
    bool MixGuestCommandList(uint32_t address, uint32_t words, uint32_t microcodeHash, uint32_t& pcmAddress) {
        const PBLayout layout = PBLayoutForUCode(microcodeHash);
        if (layout == PBLayout::Unknown || words == 0 || words > m_cmdList.size()) return false;

        RefreshMixMemoryMap();
        LoadResamplingCoefficients();
        m_ucodeCrc = microcodeHash;
        m_pbLayout = layout;
        m_commandLayout = CommandLayoutForUCode(microcodeHash);
        m_cmdListSize = words;
        CopyCmdList(address, words);
        if (!ScanCommandList(m_commandLayout, nullptr)) return false;
        m_guestPcmAddress = UINT32_MAX;
        ExecuteCommandList(m_commandLayout, words);
        pcmAddress = m_guestPcmAddress;
        return true;
    }

    bool MixBusy() {]=] ax_mix "${ax_mix}")
    set(ax_output_anchor "    void OutputSamples(uint32_t lrAddr, uint32_t surroundAddr, uint16_t volume, bool uploadAuxC) {")
    string(FIND "${ax_mix}" "${ax_output_anchor}" ax_output_pos)
    if(ax_output_pos EQUAL -1)
        message(FATAL_ERROR "WiiCompiled AX output hook site changed")
    endif()
    string(REPLACE "${ax_output_anchor}"
        "    uint32_t m_guestPcmAddress = UINT32_MAX;

${ax_output_anchor}
        m_guestPcmAddress = lrAddr & 0x1fffffffu;"
        ax_mix "${ax_mix}")
    string(APPEND ax_mix [=[

bool Ben10MixAxCommands(uint32_t address, uint32_t words, uint32_t microcodeHash, uint32_t& pcmAddress) {
    return AxDspHle::Instance().MixGuestCommandList(address, words, microcodeHash, pcmAddress);
}
]=])
    set(boot_ax_mix "${CMAKE_CURRENT_BINARY_DIR}/ben10-ax-mix.cpp")
    file(CONFIGURE OUTPUT "${boot_ax_mix}" CONTENT "${ax_mix}" @ONLY)
    configure_file("${runtime}/assets/dsp/dsp_coef.bin" "${CMAKE_CURRENT_BINARY_DIR}/dsp_coef.bin" COPYONLY)
    add_executable(ben10-boot
        ben10-boot.cpp
        ben10-dsp-boot.cpp
        ben10-exi.cpp
        ben10-si.cpp
        ben10-ios.cpp
        ben10-disc.cpp
        ben10-gx.cpp
        ${boot_hook_sources}
        "${runtime}/src/abi_bridge.cpp"
        "${boot_memory}"
        "${boot_ax_mix}"
        "${ax_dir}/ax_memory.cpp"
        "${runtime}/src/perf_stats.cpp"
        "${runtime}/src/guest_flat_memory.cpp"
        "${runtime}/src/guest_region.cpp"
        "${runtime}/src/ppc_helpers.cpp"
        "${runtime}/src/fpu_helpers.cpp"
        "${runtime}/src/ppc_quantized.cpp"
        "${runtime}/src/hle/hollywood_gpio.cpp"
        "${runtime}/game/guest_region.cpp"
        "${BEN10_GENERATED}/data_sections_init.cpp"
        "${BEN10_GENERATED}/data_sections_init_blobs.S"
        ${MKW_BASE_REGISTRATION_SOURCES}
    )
    target_include_directories(ben10-boot PRIVATE "${boot_headers}" "${BEN10_GENERATED}")
    target_include_directories(ben10-boot PRIVATE "${ax_dir}")
    target_include_directories(ben10-boot SYSTEM PRIVATE "${runtime}/third_party/toml11")
    target_compile_features(ben10-boot PRIVATE cxx_std_20)
    target_compile_definitions(ben10-boot PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN
        MKW_TRANSLATED_GUEST_REGION=${MKW_TRANSLATED_GUEST_REGION})
    target_compile_options(ben10-boot PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:-march=x86-64-v3;-fno-fast-math;-ffp-contract=off>)
    target_link_libraries(ben10-boot PRIVATE ben10-translated dbghelp winmm)
endif()
