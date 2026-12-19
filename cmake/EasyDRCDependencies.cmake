# ============================================================================
# 第三方依赖发现（与 EasyDRC 构建方案一致）
#
# KLayout db 通过 Config 包暴露：
#   - KLayout_ROOT    -> KLayoutConfig.cmake
# 由 scripts/build_klayout_sdk.ps1 生成。
# ODB++ 解析核心由项目内 3rdParty/odb_core 直接编译。
# ============================================================================

if(EASYDRC_BUILD_TESTS)
    find_package(GTest CONFIG REQUIRED)
endif()

# ODB++ 解析核心的依赖
find_package(protobuf CONFIG REQUIRED)
find_package(ZLIB REQUIRED)
include("${CMAKE_CURRENT_LIST_DIR}/EasyDRCLibArchive.cmake")

find_package(Taskflow CONFIG REQUIRED)
find_package(KLayout CONFIG REQUIRED)
find_package(OpenCASCADE CONFIG REQUIRED)

foreach(_occt_target
        TKernel TKMath TKG2d TKG3d TKGeomBase TKBRep TKGeomAlgo
        TKTopAlgo TKPrim TKBO TKBool TKShHealing TKMesh
        TKXSBase TKDESTEP)
    if(NOT TARGET ${_occt_target})
        message(FATAL_ERROR "OpenCASCADE package did not provide target ${_occt_target}")
    endif()
endforeach()

if(TARGET KLayout::db)
    # Windows/MSVC 下 KLayout 使用 32 位坐标（HAVE_64BIT_COORD=0）。
    if(KLayout_COORD_BITS AND NOT KLayout_COORD_BITS EQUAL 32)
        message(FATAL_ERROR "KLayout SDK is built with ${KLayout_COORD_BITS}-bit coords; db requires 32-bit Coord (MSVC).")
    endif()
endif()
