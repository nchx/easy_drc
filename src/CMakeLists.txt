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
# OdbDesign 的 IProtoBuffable.h 以相对名包含 Utils 头（EasyDRC SDK 布局）。
if(OdbDesign_ROOT AND EXISTS "${OdbDesign_ROOT}/include/Utils")
    target_include_directories(easydrc_db PRIVATE
        "${OdbDesign_ROOT}/include/Utils"
        "${OdbDesign_ROOT}/include/protoc"
    )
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
