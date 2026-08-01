cmake_minimum_required(VERSION 3.20)
project(spsc_ring_buffer CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Threads REQUIRED)

add_library(spsc INTERFACE)
target_include_directories(spsc INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(spsc INTERFACE Threads::Threads)

add_executable(tests tests/test_ringbuffer.cpp)
target_link_libraries(tests PRIVATE spsc)
target_compile_options(tests PRIVATE -O2 -Wall -Wextra)

add_executable(bench bench/benchmark.cpp)
target_link_libraries(bench PRIVATE spsc)
target_compile_options(bench PRIVATE -O3 -Wall -Wextra)

# -march=native is rejected by Apple clang on arm64; probe before using it.
include(CheckCXXCompilerFlag)
check_cxx_compiler_flag("-march=native" HAVE_MARCH_NATIVE)
if(HAVE_MARCH_NATIVE)
    target_compile_options(bench PRIVATE -march=native)
else()
    check_cxx_compiler_flag("-mcpu=native" HAVE_MCPU_NATIVE)
    if(HAVE_MCPU_NATIVE)
        target_compile_options(bench PRIVATE -mcpu=native)
    endif()
endif()

# ThreadSanitizer build of the test suite: -DSPSC_TSAN=ON
#
# Apple's Command Line Tools sanitizer runtime segfaults on macOS 26 (even on
# an empty main), so use Homebrew LLVM. Homebrew clang in turn looks for an
# SDK this machine does not have, so -isysroot has to be pointed at the newest
# one the Command Line Tools do provide:
#
#   cmake -B build-tsan -DSPSC_TSAN=ON \
#     -DCMAKE_CXX_COMPILER=/opt/homebrew/opt/llvm/bin/clang++ \
#     -DCMAKE_OSX_SYSROOT=$(xcrun --show-sdk-path)
#   cmake --build build-tsan
#   ./build-tsan/tests 200000     # TSan is ~10x slower; shrink the stress run
option(SPSC_TSAN "Build the test suite under ThreadSanitizer" OFF)
if(SPSC_TSAN)
    target_compile_options(tests PRIVATE -fsanitize=thread -g -fno-omit-frame-pointer)
    target_link_options(tests PRIVATE -fsanitize=thread)
endif()
