function(ben10_add_aurora_probe)
    add_executable(ben10-aurora-probe "${BEN10_PROBE_SOURCE}")
    target_compile_features(ben10-aurora-probe PRIVATE cxx_std_20)
    target_link_libraries(ben10-aurora-probe PRIVATE aurora::gx aurora::vi)
    if(WIN32)
        get_filename_component(source_dir "${BEN10_PROBE_SOURCE}" DIRECTORY)
        add_library(ben10-aurora SHARED "${source_dir}/ben10-aurora.cpp")
        target_compile_features(ben10-aurora PRIVATE cxx_std_20)
        target_include_directories(ben10-aurora PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/lib")
        target_link_libraries(ben10-aurora PRIVATE aurora::gx aurora::vi absl::flat_hash_map)
        add_custom_command(TARGET ben10-aurora-probe POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_RUNTIME_DLLS:ben10-aurora-probe>
                $<TARGET_FILE_DIR:ben10-aurora-probe>
            COMMAND_EXPAND_LISTS)
        if(EXISTS "${dawn_prebuilt_SOURCE_DIR}/bin/dxil.dll")
            add_custom_command(TARGET ben10-aurora-probe POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${dawn_prebuilt_SOURCE_DIR}/bin/dxil.dll"
                    "${dawn_prebuilt_SOURCE_DIR}/bin/dxcompiler.dll"
                    $<TARGET_FILE_DIR:ben10-aurora-probe>
                VERBATIM)
        endif()
    endif()
endfunction()
cmake_language(DEFER CALL ben10_add_aurora_probe)
