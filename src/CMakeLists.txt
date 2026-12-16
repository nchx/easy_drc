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
add_library(easydrc_dfm STATIC dfm/ops/material.cpp dfm/ops/distance.cpp dfm/ops/gap_merge.cpp dfm/ops/width.cpp
    dfm/plan/plan.cpp dfm/runtime/run.cpp)
target_compile_features(easydrc_dfm PUBLIC cxx_std_17)
target_link_libraries(easydrc_dfm PUBLIC easydrc_db)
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
