# db 内核 + ODB++ 适配器（项目内 OdbDesign FileModel 解析核心）
add_library(easydrc_db STATIC
    db/identity.cpp
    db/indexes.cpp
    db/transaction.cpp
    db/document.cpp
    io/odb_source.cpp
    io/odb_importer.cpp
)
target_include_directories(easydrc_db PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
# Keep Taskflow's C++20 requirement private to the scheduler.
add_library(easydrc_scheduler STATIC dfm/runtime/scheduler.cpp)
target_compile_features(easydrc_scheduler PRIVATE cxx_std_20)
target_link_libraries(easydrc_scheduler PRIVATE Taskflow::Taskflow)
add_library(easydrc_dfm STATIC
    io/gerber.cpp
    io/excellon.cpp
    dfm/ops/measurement.cpp
    dfm/ops/material.cpp
    dfm/ops/distance.cpp
    dfm/ops/drill.cpp
    dfm/ops/manufacturing.cpp
    dfm/ops/gap_merge.cpp
    dfm/ops/width.cpp
    dfm/ops/width_surface.cpp
    dfm/plan/plan.cpp
    dfm/runtime/run.cpp
)
target_compile_features(easydrc_dfm PUBLIC cxx_std_17)
target_link_libraries(easydrc_dfm PUBLIC easydrc_db PRIVATE easydrc_scheduler)
# KLayout 提供 db::Point/Box/Edge/Polygon/Region 等几何类型；
# EasyDRC::OdbCore 提供 ODB++ FileModel 解析。
target_link_libraries(easydrc_db
    PUBLIC
        KLayout::db
        EasyDRC::OdbCore
    PRIVATE
        LibArchive::LibArchive
        ZLIB::ZLIB
)

if(MSVC)
    target_compile_options(easydrc_db PRIVATE /bigobj /wd4251 /wd4250)
endif()

# 无界面 3D 板体几何内核。2D 预处理使用 KLayout db，最终实体、有效性、
# 体积和显示三角网格均由 OpenCASCADE 提供；本目标不链接 Qt 或渲染模块。
add_library(easydrc_board3d STATIC
    board3d/board.cpp
)
target_compile_features(easydrc_board3d PUBLIC cxx_std_17)
target_include_directories(easydrc_board3d PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(easydrc_board3d
    PUBLIC easydrc_db
    PRIVATE
        TKernel TKMath TKG2d TKG3d TKGeomBase TKBRep TKGeomAlgo
        TKTopAlgo TKPrim TKBO TKBool TKShHealing TKMesh
        TKXSBase TKDESTEP
)
target_compile_definitions(easydrc_board3d PRIVATE NOMINMAX)
if(MSVC)
    target_compile_options(easydrc_board3d PRIVATE /bigobj /wd4251 /wd4250)
endif()
