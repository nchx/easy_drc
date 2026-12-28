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

# KLayout SDK 根目录：优先显式 -DKLayout_ROOT，其次仓库内 build/sdk（脚本产物）。
foreach(_sdk KLayout)
    if(NOT ${_sdk}_ROOT)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/build/sdk/${_sdk}/Release/lib/cmake/${_sdk}")
            set(${_sdk}_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/build/sdk/${_sdk}/Release" CACHE PATH "${_sdk} SDK root")
        elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/build/sdk/${_sdk}/Debug/lib/cmake/${_sdk}")
            set(${_sdk}_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/build/sdk/${_sdk}/Debug" CACHE PATH "${_sdk} SDK root")
        endif()
    endif()
endforeach()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/EasyDRCDependencies.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/EasyDRCRuntime.cmake")

add_subdirectory(3rdParty/odb_core)
add_subdirectory(src)
add_subdirectory(src/automation)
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
