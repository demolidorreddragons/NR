# PS4 Neural Engine - GoldHEN PRX Build
# Requires OpenOrbis SDK v0.5.4 + GoldHEN Plugins SDK bcea3c7

cmake_minimum_required(VERSION 3.20)
project(pne_prx LANGUAGES C CXX ASM)

# ============================================================================
# Toolchain (set via -DCMAKE_TOOLCHAIN_FILE=...)
# ============================================================================

if(NOT CMAKE_TOOLCHAIN_FILE)
    message(FATAL_ERROR "OpenOrbis toolchain required: -DCMAKE_TOOLCHAIN_FILE=/opt/openorbis/toolchain.cmake")
endif()

# ============================================================================
# Configuration
# ============================================================================

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_EXTENSIONS OFF)

# PS4 Pro target
set(CMAKE_SYSTEM_NAME "PS4")
set(CMAKE_SYSTEM_PROCESSOR "x86_64")

# Optimization for size (PRX must be small)
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Os -ffunction-sections -fdata-sections")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Os -ffunction-sections -fdata-sections -fno-exceptions -fno-rtti")
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,--gc-sections")

# GoldHEN PRX requirements
add_compile_options(
    -fPIC
    -funwind-tables
    -fno-exceptions
    -fno-rtti
    -mno-sse
    -mno-avx
)

# ============================================================================
# Include Directories
# ============================================================================

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../../include
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../../src
    $ENV{GOLDHEN_PLUGIN_SDK}/include
    $ENV{OPENORBIS}/include
)

# ============================================================================
# Source Files
# ============================================================================

set(PRX_SOURCES
    main_integrated.c
    plugin_common.c
    telemetry_bridge.cpp
    github_client.cpp
    ../../../../src/framebuffer_capture.cpp
    ../../../../src/framebuffer_adapters.cpp
    ../../../../src/compute_backend.cpp
    ../../../../src/neural_inference.cpp
    ../../../../src/neural_kernels.cpp
    ../../../../src/telemetry.cpp
    ../../../../src/telemetry_bridge.cpp
)

# ============================================================================
# Compile Definitions
# ============================================================================

add_compile_definitions(
    _SCE
    __ORBIS__
    __GNUC__
    NDEBUG
    PNE_TARGET_PS4
    PNE_MAX_FRAMES_IN_FLIGHT=3
)

# ============================================================================
# Create PRX Target
# ============================================================================

add_executable(ps4_neural_engine_prx ${PRX_SOURCES})

# Link libraries (GoldHEN + PS4 system)
target_link_libraries(ps4_neural_engine_prx
    PRIVATE
    SceLibcInternal
    SceGnmDriver
    ScePad
    GoldHEN_Hook
    kernel
    SceHttp
    SceSsl
    SceNet
    SceSysmodule
    c++
)

# PRX-specific linker flags
set_target_properties(ps4_neural_engine_prx PROPERTIES
    LINK_FLAGS "-Wl,--no-undefined -Wl,--gc-sections -nostdlib"
    SUFFIX ".prx"
)

# ============================================================================
# Post-build: Sign with create-fself
# ============================================================================

find_program(CREATE_FSELF create-fself
    PATHS $ENV{OPENORBIS}/bin /opt/openorbis/bin
    DOC "create-fself for PRX signing"
)

if(CREATE_FSELF)
    add_custom_command(TARGET ps4_neural_engine_prx POST_BUILD
        COMMAND ${CREATE_FSELF}
            --title-id=0x3800000000000011
            --auth-info=0x0000000000000000
            --version=01.00
            --type=prx
            $<TARGET_FILE:ps4_neural_engine_prx>
            $<TARGET_FILE_DIR:ps4_neural_engine_prx>/ps4_neural_engine.prx
        COMMENT "Signing PRX with create-fself"
        VERBATIM
    )
else()
    message(WARNING "create-fself not found - PRX will not be signed")
endif()

# ============================================================================
# Shader Compilation (Custom Target)
# ============================================================================

# GLSL -> SPIR-V -> .sb (PSBC)
find_program(GLSLANG_VALIDATOR glslangValidator
    PATHS $ENV{VULKAN_SDK}/Bin /usr/bin
    DOC "glslangValidator for GLSL -> SPIR-V"
)

find_program(PSBC psbc
    PATHS $ENV{OPENORBIS}/bin /opt/openorbis/bin
    DOC "PSBC for SPIR-V -> .sb (PS4 shader binary)"
)

if(GLSLANG_VALIDATOR AND PSBC)
    # List of compute shaders
    set(SHADER_SOURCES
        ../../../../shaders/gemm_tiled_fp16.comp
        ../../../../shaders/conv2d_im2col.comp
        ../../../../shaders/pointwise_fused.comp
        ../../../../shaders/layernorm.comp
        ../../../../shaders/attention_qkv.comp
        ../../../../shaders/attention_scores.comp
        ../../../../shaders/attention_output.comp
        ../../../../shaders/upsample_pixel_shuffle.comp
        ../../../../shaders/fp8_quantize_dequantize.comp
        ../../../../shaders/texture_to_buffer.comp
        ../../../../shaders/buffer_to_texture.comp
    )

    foreach(shader_src ${SHADER_SOURCES})
        get_filename_component(shader_name ${shader_src} NAME_WE)

        # SPIR-V intermediate
        set(spirv_path ${CMAKE_CURRENT_BINARY_DIR}/shaders/${shader_name}.spv)
        set(sb_path ${CMAKE_CURRENT_BINARY_DIR}/shaders/${shader_name}.sb)

        # GLSL -> SPIR-V
        add_custom_command(
            OUTPUT ${spirv_path}
            COMMAND ${GLSLANG_VALIDATOR}
                -V
                --target-env vulkan1.1
                -o ${spirv_path}
                ${shader_src}
            DEPENDS ${shader_src}
            COMMENT "Compiling ${shader_name}.comp to SPIR-V"
        )

        # SPIR-V -> .sb (PS4 binary)
        add_custom_command(
            OUTPUT ${sb_path}
            COMMAND ${PSBC}
                -i ${spirv_path}
                -o ${sb_path}
                --target=gfx804  # PS4 Pro GCN 4.0
                --optimize=3
            DEPENDS ${spirv_path}
            COMMENT "Compiling ${shader_name}.spv to .sb (GCN8)"
        )

        # Add to shader list for install
        list(APPEND SHADER_BINARIES ${sb_path})
    endforeach()

    # Custom target to build all shaders
    add_custom_target(shaders ALL DEPENDS ${SHADER_BINARIES})

    # Install shaders to PRX data directory
    install(FILES ${SHADER_BINARIES} DESTINATION shaders)
else()
    message(WARNING "glslangValidator or PSBC not found - shaders will not be compiled")
endif()

# ============================================================================
# Install PRX
# ============================================================================

install(TARGETS ps4_neural_engine_prx
    RUNTIME DESTINATION .
    RENAME ps4_neural_engine.prx
)

# ============================================================================
# Package Target (for PKG creation)
# ============================================================================

add_custom_target(package
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/pkg_root/data/GoldHEN/plugins
    COMMAND ${CMAKE_COMMAND} -E copy
        ${CMAKE_CURRENT_BINARY_DIR}/ps4_neural_engine.prx
        ${CMAKE_CURRENT_BINARY_DIR}/pkg_root/data/GoldHEN/plugins/
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/pkg_root/data/PS4NeuralEngine/shaders
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_BINARY_DIR}/shaders
        ${CMAKE_CURRENT_BINARY_DIR}/pkg_root/data/PS4NeuralEngine/shaders/
    COMMENT "Creating package root for PKG builder"
    DEPENDS ps4_neural_engine_prx shaders
)