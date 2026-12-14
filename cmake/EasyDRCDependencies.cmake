# ============================================================================
# 第三方依赖发现（与 EasyDRC 构建方案一致）
#
# OdbDesign Core 与 KLayout db 通过 Config 包暴露：
#   - OdbDesign_ROOT  -> OdbDesignConfig.cmake
#   - KLayout_ROOT    -> KLayoutConfig.cmake
# 由 scripts/build_odbdesign_sdk.ps1 / build_klayout_sdk.ps1 生成。
# ============================================================================

if(EASYDRC_BUILD_TESTS)
    find_package(GTest CONFIG REQUIRED)
endif()

# OdbDesign Core 的传递依赖
find_package(protobuf CONFIG REQUIRED)
find_package(ZLIB REQUIRED)
include("${CMAKE_CURRENT_LIST_DIR}/EasyDRCLibArchive.cmake")

find_package(OdbDesign CONFIG REQUIRED)
find_package(KLayout CONFIG REQUIRED)

if(TARGET KLayout::db)
    # Windows/MSVC 下 KLayout 使用 32 位坐标（HAVE_64BIT_COORD=0）。
    if(KLayout_COORD_BITS AND NOT KLayout_COORD_BITS EQUAL 32)
        message(FATAL_ERROR "KLayout SDK is built with ${KLayout_COORD_BITS}-bit coords; db requires 32-bit Coord (MSVC).")
    endif()
endif()
