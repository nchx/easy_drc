# db 内核 + ODB++ 适配器（OdbDesign FileModel）
add_library(easydrc_db STATIC
    db/identity.cpp
    db/indexes.cpp
    db/transaction.cpp
    db/document.cpp
    io/odb_source.cpp
    io/odb_importer.cpp
)
target_include_directories(easydrc_db PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
add_library(easydrc_dfm STATIC dfm/ops/material.cpp dfm/ops/distance.cpp dfm/plan/plan.cpp dfm/runtime/run.cpp)
target_compile_features(easydrc_dfm PUBLIC cxx_std_17)
target_link_libraries(easydrc_dfm PUBLIC easydrc_db)
# The Windows SDK does not export parse_error::getParseInfo().
if(WIN32)
    target_sources(easydrc_db PRIVATE
        "${PROJECT_SOURCE_DIR}/3rdParty/OdbDesign/OdbDesignLib/FileModel/parse_error.cpp"
        "${PROJECT_SOURCE_DIR}/3rdParty/OdbDesign/OdbDesignLib/FileModel/parse_info.cpp")
endif()
# OdbDesign 的 IProtoBuffable.h 以相对名包含 Utils 头（EasyDRC SDK 布局）。
# 注意：CMake Tools / 已有缓存可能只设置 OdbDesign_DIR 而没有 OdbDesign_ROOT，
# 此时从 Config 包目录（<root>/lib/cmake/OdbDesign）反推 SDK 根目录。
set(_odbdesign_sdk_root "")
if(OdbDesign_ROOT)
    set(_odbdesign_sdk_root "${OdbDesign_ROOT}")
elseif(OdbDesign_DIR)
    get_filename_component(_odbdesign_sdk_root "${OdbDesign_DIR}/../../.." ABSOLUTE)
endif()
if(_odbdesign_sdk_root AND EXISTS "${_odbdesign_sdk_root}/include/Utils")
    message(STATUS "OdbDesign SDK root: ${_odbdesign_sdk_root}")
    target_include_directories(easydrc_db PRIVATE
        "${_odbdesign_sdk_root}/include/Utils"
        "${_odbdesign_sdk_root}/include/protoc"
    )
else()
    message(WARNING "OdbDesign Utils headers not found; set OdbDesign_ROOT (current: '${OdbDesign_ROOT}', DIR: '${OdbDesign_DIR}')")
endif()

# KLayout 提供 db::Point/Box/Edge/Polygon/Region 等几何类型；
# OdbDesign 提供 ODB++ FileModel 解析。
target_link_libraries(easydrc_db
    PUBLIC
        KLayout::db
        OdbDesign::OdbDesign
    PRIVATE
        LibArchive::LibArchive
        ZLIB::ZLIB
)

if(MSVC)
    target_compile_options(easydrc_db PRIVATE /bigobj /wd4251 /wd4250)
endif()
