cmake_minimum_required(VERSION 3.10)
project(hicar7_target_probe CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 与 build-zig.sh / container-build.sh 用同一份源码，证明"真实项目"的 CMake 路径可用
add_executable(hicar7-probe-cmake target_probe.cpp)
find_package(Threads REQUIRED)
target_link_libraries(hicar7-probe-cmake PRIVATE Threads::Threads)

# GCC < 9：std::filesystem / std::experimental::filesystem 在单独的库里
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9.0)
    target_link_libraries(hicar7-probe-cmake PRIVATE stdc++fs)
endif()

if(CMAKE_BUILD_TYPE STREQUAL "Release")
    target_compile_options(hicar7-probe-cmake PRIVATE -O2)
endif()
