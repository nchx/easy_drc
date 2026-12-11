# ============================================================================
# EasyDRC 第一阶段 · db / ODB++ 内核
#
# 构建方案与 EasyDRC 保持一致：
#   - CMake >= 3.25，C++17，MSVC v143 x64，/MD(D)
#   - 第三方 SDK 通过 Config 包发现：OdbDesign Core + KLayout db
#   - 3rdParty/klayout、3rdParty/OdbDesign 以 git submodule 引入
#   - 可用 scripts/build_klayout_sdk.ps1、build_odbdesign_sdk.ps1 构建 SDK
# ============================================================================
cmake_minimum_required(VERSION 3.25)

if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()

project(easy_drc_db VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

if(MSVC)
    add_compile_options(/utf-8 /Zc:__cplusplus /EHsc /W3 /permissive-)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

option(EASYDRC_BUILD_TESTS "Build unit/integration tests" ON)
option(EASYDRC_BUILD_TOOLS "Build diagnostic tools" ON)
option(EASYDRC_BUILD_VIEWER "Build the Qt Quick PCB layer viewer" OFF)

# SDK 根目录：优先显式 -D<Package>_ROOT，其次仓库内 build/sdk（脚本产物）。
foreach(_sdk OdbDesign KLayout)
    if(NOT ${_sdk}_ROOT)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/build/sdk/${_sdk}/Release/lib/cmake/${_sdk}")
            set(${_sdk}_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/build/sdk/${_sdk}/Release" CACHE PATH "${_sdk} SDK root")
        elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/build/sdk/${_sdk}/Debug/lib/cmake/${_sdk}")
            set(${_sdk}_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/build/sdk/${_sdk}/Debug" CACHE PATH "${_sdk} SDK root")
        endif()
    endif()
endforeach()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/EasyDRCDependencies.cmake")

add_subdirectory(src)
if(EASYDRC_BUILD_VIEWER)
    add_subdirectory(src/view)
    add_subdirectory(src/app)
endif()

if(EASYDRC_BUILD_TOOLS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/CMakeLists.txt")
    add_subdirectory(tools)
endif()

if(EASYDRC_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
