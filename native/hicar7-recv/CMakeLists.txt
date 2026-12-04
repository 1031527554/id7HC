# SPDX-License-Identifier: GPL-3.0-only
# hicar7-recv — BMW MGU (iDrive 7) HiCar 车机端原生服务
#
# M1 阶段的构建骨架：只含可离车测试的协议核心（common 层）。
# 车机目标为 x86-64 Linux ELF / glibc 2.27 / 单文件 ≤16 MiB，见 docs/target-build.md。
cmake_minimum_required(VERSION 3.16)
project(hicar7_recv CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

add_compile_options(-Wall -Wextra -Wpedantic)

# 协议核心（纯逻辑、无平台依赖、可离车测试）
file(GLOB HICAR7_CORE_SOURCES CONFIGURE_DEPENDS
  src/common/*.cpp
  src/nearby/*.cpp
  src/hisight/*.cpp
)
add_library(hicar7_common STATIC ${HICAR7_CORE_SOURCES})
target_include_directories(hicar7_common PUBLIC src)

# 单元测试（镜像 OpenHC 的 Kotlin 测试期望值）
enable_testing()
file(GLOB HICAR7_TEST_SOURCES CONFIGURE_DEPENDS tests/test_*.cpp)
add_executable(hicar7_tests ${HICAR7_TEST_SOURCES})
target_link_libraries(hicar7_tests PRIVATE hicar7_common)

add_test(NAME unit COMMAND hicar7_tests)
set_tests_properties(unit PROPERTIES
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
  ENVIRONMENT "HICAR7_VECTORS=${CMAKE_CURRENT_SOURCE_DIR}/tests/vectors/common.tsv"
)
