# reNut native renderer: plume (D3D12 + Vulkan), host shaders, and the Xenos
# shader cache produced by XenosRecomp (RENUT_RECOMP only).
#
# Included by cmake/desanvk.cmake, which sets DESANVK_ROOT and the options.

set(RENUT_GPU_DIR "${CMAKE_CURRENT_LIST_DIR}")
set(RENUT_XENOS_RECOMP_DIR "${DESANVK_ROOT}/thirdparty/XenosRecomp")
set(RENUT_SHADER_COMMON_DIR "${RENUT_XENOS_RECOMP_DIR}/XenosRecomp")
set(RENUT_GPU_GEN_DIR "${CMAKE_BINARY_DIR}/renut_gpu")

# plume is vendored with this repository's changes already applied.
if(NOT TARGET plume)
    add_subdirectory("${DESANVK_ROOT}/thirdparty/plume" "${CMAKE_BINARY_DIR}/plume")
endif()

# The shader cache is zstd-compressed and its SPIR-V is smol-v encoded. Only the
# decoders are needed, built from the copies vendored with XenosRecomp.
enable_language(C)
set(RENUT_ZSTD_LIB_DIR "${RENUT_XENOS_RECOMP_DIR}/thirdparty/zstd/lib")
file(GLOB renut_zstd_sources
    "${RENUT_ZSTD_LIB_DIR}/common/*.c"
    "${RENUT_ZSTD_LIB_DIR}/decompress/*.c")
add_library(renut_zstd STATIC ${renut_zstd_sources})
target_include_directories(renut_zstd PUBLIC "${RENUT_ZSTD_LIB_DIR}")
target_compile_definitions(renut_zstd PRIVATE ZSTD_DISABLE_ASM)
set_target_properties(renut_zstd PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Shader containers are keyed by XXH3_64, hashed with the same xxHash
# XenosRecomp uses.
set(RENUT_XXHASH_DIR "${RENUT_XENOS_RECOMP_DIR}/thirdparty/xxHash")
add_library(renut_xxhash STATIC "${RENUT_XXHASH_DIR}/xxhash.c")
target_include_directories(renut_xxhash PUBLIC "${RENUT_XXHASH_DIR}")
set_target_properties(renut_xxhash PROPERTIES POSITION_INDEPENDENT_CODE ON)

set(RENUT_SMOLV_DIR "${RENUT_XENOS_RECOMP_DIR}/thirdparty/smol-v/source")
add_library(renut_smolv STATIC "${RENUT_SMOLV_DIR}/smolv.cpp")
target_include_directories(renut_smolv PUBLIC "${RENUT_SMOLV_DIR}")
set_target_properties(renut_smolv PROPERTIES POSITION_INDEPENDENT_CODE ON)

# ---------------------------------------------------------------------------
# DXC: from the Vulkan SDK (cmake/desanvk.cmake finds it).
# ---------------------------------------------------------------------------
set(RENUT_DXC "${DESANVK_DXC}")

# renut_host_shader(<target> <stem> <profile>) compiles gpu/shaders/host/<stem>.hlsl
# to SPIR-V (always) and DXIL (Windows), as headers exposing
# g_<stem>_spirv / g_<stem>_dxil.
function(renut_host_shader TARGET STEM PROFILE)
    set(src "${RENUT_GPU_DIR}/shaders/host/${STEM}.hlsl")
    file(GLOB host_includes "${RENUT_GPU_DIR}/shaders/host/*.hlsli")

    set(formats spirv)
    if(WIN32)
        list(APPEND formats dxil)
    endif()

    foreach(fmt IN LISTS formats)
        set(format_args "")
        if(fmt STREQUAL "spirv")
            # Same cbuffer layout as D3D, and D3D clip space in vertex shaders.
            set(format_args -spirv -fvk-use-dx-layout)
            if(PROFILE MATCHES "^vs")
                list(APPEND format_args -fvk-invert-y)
            endif()
        endif()
        set(out "${RENUT_GPU_GEN_DIR}/host_shaders/${STEM}.${fmt}.h")
        add_custom_command(
            OUTPUT "${out}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${RENUT_GPU_GEN_DIR}/host_shaders"
            COMMAND ${RENUT_DXC} -T ${PROFILE} -E main -HV 2021 -all-resources-bound
                    -Wno-ignored-attributes ${format_args}
                    -Fh "${out}" -Vn g_${STEM}_${fmt} "${src}"
            DEPENDS "${src}" ${host_includes}
            COMMENT "Compiling host shader ${STEM}.hlsl (${PROFILE}, ${fmt})"
            VERBATIM)
        target_sources(${TARGET} PRIVATE "${out}")
    endforeach()
endfunction()

# ---------------------------------------------------------------------------
# The game's shaders, translated by XenosRecomp (docs/BUILDING.md): game data, never in the repository.
# ---------------------------------------------------------------------------
function(renut_xenos_shader_cache TARGET)
    target_sources(${TARGET} PRIVATE "${DESANVK_SHADER_CACHE}")
    # The generated file is large and only holds byte arrays.
    set_source_files_properties("${DESANVK_SHADER_CACHE}" PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
endfunction()

# ---------------------------------------------------------------------------
function(renut_gpu_setup TARGET)
    target_sources(${TARGET} PRIVATE
        # The host device, the frame and the render thread.
        ${RENUT_GPU_DIR}/backend/backend.cpp
        ${RENUT_GPU_DIR}/backend/gpu_profile.cpp
        ${RENUT_GPU_DIR}/backend/memory_report.cpp
        ${RENUT_GPU_DIR}/backend/native_window.cpp
        ${RENUT_GPU_DIR}/backend/present.cpp
        ${RENUT_GPU_DIR}/backend/queued.cpp
        ${RENUT_GPU_DIR}/backend/render_thread.cpp
        ${RENUT_GPU_DIR}/backend/video.cpp
        # The guest D3D runtime, native, and its hooks.
        ${RENUT_GPU_DIR}/d3d/d3d_native_state.cpp
        ${RENUT_GPU_DIR}/d3d/hooks/device.cpp
        ${RENUT_GPU_DIR}/d3d/hooks/draw.cpp
        ${RENUT_GPU_DIR}/d3d/hooks/resource.cpp
        ${RENUT_GPU_DIR}/d3d/hooks/shader.cpp
        # sa2-nx (2026-10-20): not d3d/hooks/state.cpp (N&B's state setters natively, at N&B's addresses: SA2's own
        # setters write the device the draws read).
        # Guest-side records, command buffers and callbacks.
        ${RENUT_GPU_DIR}/guest/callbacks.cpp
        ${RENUT_GPU_DIR}/guest/command_buffers.cpp
        ${RENUT_GPU_DIR}/guest/guest_records.cpp
        # sa2-nx: not guest/photo_capture.cpp and guest/widescreen.cpp (N&B's game code); SA2's screen size instead.
        ${RENUT_GPU_DIR}/guest/sa2_screen.cpp
        # reNut's overlay and the SDK's menus.
        # NBA: without Renut's overlay or the SDK's menus (src/integration/integration.cpp replaces them).
        # Draws, targets, textures, shaders and formats.
        ${RENUT_GPU_DIR}/render/draw.cpp
        ${RENUT_GPU_DIR}/render/format.cpp
        ${RENUT_GPU_DIR}/render/graphics_options.cpp
        ${RENUT_GPU_DIR}/render/pipeline.cpp
        ${RENUT_GPU_DIR}/render/shader_library.cpp
        ${RENUT_GPU_DIR}/render/compact_sets.cpp
        ${RENUT_GPU_DIR}/render/surfaces.cpp
        ${RENUT_GPU_DIR}/render/upscale.cpp
        ${RENUT_GPU_DIR}/render/upscale_fsr.cpp
        ${RENUT_GPU_DIR}/render/upscale_provider.cpp
        ${RENUT_GPU_DIR}/render/upscale_xess.cpp
        ${RENUT_GPU_DIR}/render/upscale_dlss.cpp
        ${RENUT_GPU_DIR}/render/frame_gen.cpp
        ${RENUT_GPU_DIR}/backend/paced_present.cpp  # NBA: the pacing of frame generation
        ${RENUT_GPU_DIR}/overlay/ui_layer.cpp  # NBA: the SDK's ImGui layer over the frame
        ${RENUT_GPU_DIR}/render/texture_layout.cpp
        ${RENUT_GPU_DIR}/render/textures.cpp
        ${RENUT_GPU_DIR}/render/upload_ring.cpp
        ${RENUT_GPU_DIR}/render/vertex_format.cpp)

    renut_host_shader(${TARGET} overlay_vs vs_6_0)
    renut_host_shader(${TARGET} overlay_ps ps_6_0)
    renut_host_shader(${TARGET} present_vs vs_6_0)
    renut_host_shader(${TARGET} present_ps ps_6_0)
    renut_host_shader(${TARGET} depth_resolve_ps ps_6_0)
    renut_host_shader(${TARGET} depth_resolve_ms_ps ps_6_0)
    renut_host_shader(${TARGET} texture_mip_ps ps_6_0)
    renut_host_shader(${TARGET} resolve_copy_ps ps_6_0)  # banjo-nx (2026-10-18)
    renut_host_shader(${TARGET} scaled_resolve_ps ps_6_0)  # NBA: upscale.h
    renut_host_shader(${TARGET} motion_vectors_ps ps_6_0)  # NBA: upscale.h
    renut_host_shader(${TARGET} present_reduce_ps ps_6_0)  # NBA: present.cpp
    renut_host_shader(${TARGET} motion_reduce_ps ps_6_0)  # NBA: frame_gen.h
    renut_host_shader(${TARGET} upscaled_compose_ps ps_6_0)  # NBA: upscale.h
    renut_host_shader(${TARGET} fxaa_ps ps_6_0)  # NBA: upscale.h (renut_antialiasing=fxaa)
    renut_host_shader(${TARGET} upscaled_compose_fxaa_ps ps_6_0)  # NBA: upscale.h (renut_upscale_aa=fxaa)
    # NBA (upscale.h): SMAA 1x in compute (thirdparty/SMAA-ACE), compiled from the file as it came: its edge and weight
    # passes and Renut's final blend (smaa_resolve_ps, with the scene's alpha). SPIR-V with its Vulkan bindings
    # (SMAA_VULKAN=1) and subgroup operations (Vulkan 1.1); DXIL with the registers. Without the folder, SMAA is left
    # out and the menu does not offer it.
    set(nba_smaa_dir "${DESANVK_ROOT}/thirdparty/SMAA-ACE")
    if(EXISTS "${nba_smaa_dir}/SMAA.hlsl" AND EXISTS "${nba_smaa_dir}/AreaTex.rg8" AND EXISTS "${nba_smaa_dir}/SearchTex.r8")
        set(nba_smaa_formats spirv)
        if(WIN32)
            list(APPEND nba_smaa_formats dxil)
        endif()
        foreach(entry IN ITEMS "smaa_edges_cs;cs_6_0;SMAAEdgeDetectionCS;${nba_smaa_dir}/SMAA.hlsl"
                               "smaa_weights_cs;cs_6_0;SMAABlendWeightsCS;${nba_smaa_dir}/SMAA.hlsl"
                               "smaa_resolve_ps;ps_6_0;main;${RENUT_GPU_DIR}/shaders/host/smaa_resolve_ps.hlsl")
            list(GET entry 0 stem)
            list(GET entry 1 profile)
            list(GET entry 2 entry_point)
            list(GET entry 3 src)
            foreach(fmt IN LISTS nba_smaa_formats)
                if(fmt STREQUAL "spirv")
                    # plume creates every shader by the entry point "main": the SPIR-V one is renamed (it does not
                    # matter for DXIL).
                    set(fmt_args -spirv -fspv-target-env=vulkan1.1 -fspv-entrypoint-name=main -DSMAA_VULKAN=1)
                else()
                    set(fmt_args -DSMAA_VULKAN=0)
                endif()
                set(out "${RENUT_GPU_GEN_DIR}/host_shaders/${stem}.${fmt}.h")
                add_custom_command(
                    OUTPUT "${out}"
                    COMMAND ${CMAKE_COMMAND} -E make_directory "${RENUT_GPU_GEN_DIR}/host_shaders"
                    # HLSL 2018: SMAA.hlsl uses the ternary with a vector condition (SMAAMovc), which 2021 refuses.
                    COMMAND ${RENUT_DXC} -T ${profile} -E ${entry_point} -HV 2018 -Wno-ignored-attributes
                            -DSMAA_USE_SM6=1 ${fmt_args} -I "${nba_smaa_dir}"
                            -Fh "${out}" -Vn g_${stem}_${fmt} "${src}"
                    DEPENDS "${src}" "${nba_smaa_dir}/SMAA.hlsl"
                    COMMENT "Compiling SMAA shader ${stem} (${profile}, ${fmt})"
                    VERBATIM)
                target_sources(${TARGET} PRIVATE "${out}")
            endforeach()
        endforeach()
        # The area and search tables embedded in the executable.
        set(nba_smaa_luts "${RENUT_GPU_GEN_DIR}/host_shaders/smaa_luts.h")
        add_custom_command(
            OUTPUT "${nba_smaa_luts}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${RENUT_GPU_GEN_DIR}/host_shaders"
            COMMAND ${CMAKE_COMMAND} -DAREA=${nba_smaa_dir}/AreaTex.rg8 -DSEARCH=${nba_smaa_dir}/SearchTex.r8
                    -DOUT=${nba_smaa_luts} -P "${DESANVK_ROOT}/cmake/smaa_luts.cmake"
            DEPENDS "${nba_smaa_dir}/AreaTex.rg8" "${nba_smaa_dir}/SearchTex.r8"
                    "${DESANVK_ROOT}/cmake/smaa_luts.cmake"
            COMMENT "SMAA: area and search tables"
            VERBATIM)
        target_sources(${TARGET} PRIVATE "${nba_smaa_luts}")
        renut_host_shader(${TARGET} smaa_vs vs_6_0)
        target_compile_definitions(${TARGET} PRIVATE NBA_SMAA_ACE=1)
    else()
        message(STATUS "SMAA: thirdparty/SMAA-ACE missing, SMAA is left out")
    endif()
    renut_host_shader(${TARGET} object_motion_vs vs_6_0)  # NBA: upscale.h (per-object vectors)
    renut_host_shader(${TARGET} object_motion_ps ps_6_0)
    renut_host_shader(${TARGET} motion_show_ps ps_6_0)  # NBA: DESANVK_MV_SHOW=2
    # NBA: the cloth's motion vectors (upscale.h). A variant of the translated dynamiccloth_vso
    # (tools/cloth_motion_variant.py: the game's body twice, with this frame's constants and the previous one's). The
    # translated HLSL is game data (never in the repository): without it, the cloth only gets the camera's vector.
    set(nba_cloth_hlsl "${DESANVK_CLOTH_HLSL}")
    if(nba_cloth_hlsl AND EXISTS "${nba_cloth_hlsl}")
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        set(nba_cloth_variant "${RENUT_GPU_GEN_DIR}/host_shaders/cloth_motion_vs.hlsl")
        set(nba_cloth_out "${RENUT_GPU_GEN_DIR}/host_shaders/cloth_motion_vs.spirv.h")
        set(nba_cloth_map "${RENUT_GPU_GEN_DIR}/host_shaders/cloth_motion_map.h")
        add_custom_command(
            OUTPUT "${nba_cloth_out}" "${nba_cloth_map}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${RENUT_GPU_GEN_DIR}/host_shaders"
            COMMAND "${Python3_EXECUTABLE}" "${DESANVK_ROOT}/tools/cloth_motion_variant.py"
                    "${nba_cloth_hlsl}" "${nba_cloth_variant}" "${nba_cloth_map}"
            COMMAND ${RENUT_DXC} -T vs_6_0 -E main -HV 2021 -all-resources-bound -spirv -fvk-use-dx-layout
                    -fvk-invert-y -Qstrip_debug -DRENUT_RECOMP
                    -Fh "${nba_cloth_out}" -Vn g_cloth_motion_vs_spirv "${nba_cloth_variant}"
            DEPENDS "${nba_cloth_hlsl}" "${DESANVK_ROOT}/tools/cloth_motion_variant.py"
            COMMENT "Cloth motion variant (dynamiccloth_vso)"
            VERBATIM)
        target_sources(${TARGET} PRIVATE "${nba_cloth_out}" "${nba_cloth_map}")
        target_compile_definitions(${TARGET} PRIVATE NBA_CLOTH_MOTION=1)
    endif()
    renut_host_shader(${TARGET} rectangle_list_gs gs_6_0)
    renut_host_shader(${TARGET} point_sprite_gs gs_6_0)
    renut_host_shader(${TARGET} stream_convert_cs cs_6_0)
    renut_host_shader(${TARGET} target_readback_cs cs_6_0)

    renut_xenos_shader_cache(${TARGET})

    target_include_directories(${TARGET} PRIVATE
        "${DESANVK_ROOT}/src"
        "${RENUT_GPU_DIR}/shaders"
        "${RENUT_GPU_GEN_DIR}"
        "${RENUT_SHADER_COMMON_DIR}")
    # Ahead of the SDK's include directory, which ships a different xxhash.h.
    target_include_directories(${TARGET} BEFORE PRIVATE "${RENUT_XXHASH_DIR}")

    # Only the headers of Dear ImGui (the version the SDK exports): the drawing data comes from the SDK's copy.
    set(RENUT_IMGUI_DIR "${DESANVK_ROOT}/thirdparty/imgui")
    target_include_directories(${TARGET} BEFORE PRIVATE "${RENUT_IMGUI_DIR}")
    target_compile_definitions(${TARGET} PRIVATE RENUT_RECOMP)
    target_link_libraries(${TARGET} PRIVATE plume renut_zstd renut_smolv renut_xxhash rex::o1heap)

    # NBA (render/upscale_fsr.cpp): AMD FidelityFX API (FSR 3.1), loaded at run time; its DLLs go beside the
    # executable when the SDK is in thirdparty/vendor/ffx (not in the repository): CMakeLists.txt copies them.
    set(RENUT_FFX_DIR "${DESANVK_VENDOR_DIR}/ffx")
    if(WIN32 AND EXISTS "${RENUT_FFX_DIR}/include/ffx_api.h")
        target_include_directories(${TARGET} PRIVATE "${RENUT_FFX_DIR}/include")
        target_compile_definitions(${TARGET} PRIVATE RENUT_HAS_FFX=1)
    endif()
    # NBA (render/upscale_xess.cpp): Intel XeSS, libxess.dll loaded at run time (headers only here).
    set(RENUT_XESS_DIR "${DESANVK_VENDOR_DIR}/xess")
    if(WIN32 AND EXISTS "${RENUT_XESS_DIR}/include/xess_vk.h")
        target_include_directories(${TARGET} PRIVATE "${RENUT_XESS_DIR}/include")
        target_compile_definitions(${TARGET} PRIVATE RENUT_HAS_XESS=1)
    endif()
    # NBA (render/upscale_dlss.cpp): NVIDIA NGX (DLSS), a static library that loads nvngx_dlss.dll beside the
    # executable through the driver.
    set(RENUT_DLSS_DIR "${DESANVK_VENDOR_DIR}/dlss")
    if(WIN32 AND EXISTS "${RENUT_DLSS_DIR}/include/nvsdk_ngx_vk.h" AND EXISTS "${RENUT_DLSS_DIR}/lib/nvsdk_ngx_d.lib")
        target_include_directories(${TARGET} PRIVATE "${RENUT_DLSS_DIR}/include")
        target_compile_definitions(${TARGET} PRIVATE RENUT_HAS_DLSS=1)
        target_link_libraries(${TARGET} PRIVATE "${RENUT_DLSS_DIR}/lib/nvsdk_ngx_d.lib" advapi32 version)
    endif()

    if(WIN32)
        target_link_libraries(${TARGET} PRIVATE d3d12 dxgi)
    elseif(ANDROID)
        target_link_libraries(${TARGET} PRIVATE SDL3::SDL3-shared android log)
    elseif(NOT APPLE AND NOT REXGLUE_PLATFORM_SWITCH)
        # plume's Linux Vulkan surface is Xlib; volk loads libvulkan itself.
        find_package(X11 REQUIRED)
        target_link_libraries(${TARGET} PRIVATE X11::X11)
    endif()
endfunction()
