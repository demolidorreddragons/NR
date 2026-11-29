# Host Test Build for PS4 Neural Engine
# Compiles with regular clang/gcc on Linux/Windows/macOS

cmake_minimum_required(VERSION 3.20)
project(pne_host_test LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_EXTENSIONS OFF)

# Host test configuration
add_compile_definitions(
    PNE_TARGET_HOST=1
    NDEBUG
)

# Include directories
include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# Host test executable
add_executable(pne_host_test
    test_manifest_load.c
    src/neural_inference.cpp
    src/compute_backend.cpp
)

# Link libraries
target_link_libraries(pne_host_test
    PRIVATE
    m
    pthread
    ${CMAKE_DL_LIBS}
)

# Install not needed for host test