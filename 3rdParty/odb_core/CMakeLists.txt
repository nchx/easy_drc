# ============================================================================
# EasyDRC ODB++ 解析核心（源自 OdbDesign，裁剪版）
#
# 只编译 FileModel/ProductModel/Text、无 Crow 的 Utils 子集和
# App/DesignCache、OdbDesignArgs。不包含 OdbDesign Server/App/测试。
# 上游来源与本地修改见同目录 UPSTREAM.md。
# ============================================================================

set(ODB_CORE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")

# ── 依赖 ──────────────────────────────────────────────────────────────
find_package(protobuf CONFIG REQUIRED)
find_package(ZLIB REQUIRED)
if(NOT TARGET LibArchive::LibArchive)
    include("${PROJECT_SOURCE_DIR}/cmake/EasyDRCLibArchive.cmake")
endif()

# ── protobuf 生成 ─────────────────────────────────────────────────────
set(PROTO_DIR "${ODB_CORE_ROOT}/OdbDesignLib/protoc")
file(GLOB PROTO_FILES "${PROTO_DIR}/*.proto")

set(PROTO_BINARY_DIR "${CMAKE_CURRENT_BINARY_DIR}/protoc")
file(MAKE_DIRECTORY "${PROTO_BINARY_DIR}")

# 与既有 SDK 一致：生成代码不使用导出宏，只由 Core 内部使用。
protobuf_generate(
    LANGUAGE cpp
    OUT_VAR PROTO_SRCS
    PROTOS ${PROTO_FILES}
    IMPORT_DIRS ${PROTO_DIR}
    PROTOC_OUT_DIR "${PROTO_BINARY_DIR}"
)

# ── Utils（Crow-free 子集） ───────────────────────────────────────────
set(UTILS_SRC_ROOT "${ODB_CORE_ROOT}/Utils")

set(UTILS_SOURCES
    "${UTILS_SRC_ROOT}/utils_export.h"
    "${UTILS_SRC_ROOT}/ExitCode.h"
    "${UTILS_SRC_ROOT}/ThreadSafeQueue.h"
    "${UTILS_SRC_ROOT}/WorkQueueLoopThread.h"
    "${UTILS_SRC_ROOT}/Logger.h" "${UTILS_SRC_ROOT}/Logger.cpp"
    "${UTILS_SRC_ROOT}/CommandLineArgs.h" "${UTILS_SRC_ROOT}/CommandLineArgs.cpp"
    "${UTILS_SRC_ROOT}/bin2ascii.h"
    "${UTILS_SRC_ROOT}/ArchiveExtractor.cpp" "${UTILS_SRC_ROOT}/ArchiveExtractor.h"
    "${UTILS_SRC_ROOT}/libarchive_extract.cpp" "${UTILS_SRC_ROOT}/libarchive_extract.h"
    "${UTILS_SRC_ROOT}/str_utils.cpp" "${UTILS_SRC_ROOT}/str_utils.h"
    "${UTILS_SRC_ROOT}/IJsonable.h" "${UTILS_SRC_ROOT}/IJsonable.cpp"
    "${UTILS_SRC_ROOT}/timestamp.h" "${UTILS_SRC_ROOT}/timestamp.cpp"
    "${UTILS_SRC_ROOT}/StopWatch.h" "${UTILS_SRC_ROOT}/StopWatch.cpp"
    "${UTILS_SRC_ROOT}/UrlEncoding.h" "${UTILS_SRC_ROOT}/UrlEncoding.cpp"
    "${UTILS_SRC_ROOT}/StringVector.h"
    "${UTILS_SRC_ROOT}/equals_within.h" "${UTILS_SRC_ROOT}/equals_within.cpp"
    "${UTILS_SRC_ROOT}/fastmove.h" "${UTILS_SRC_ROOT}/fastmove.cpp"
    "${UTILS_SRC_ROOT}/FileReader.h" "${UTILS_SRC_ROOT}/FileReader.cpp"
    "${UTILS_SRC_ROOT}/EnumMap.h" "${UTILS_SRC_ROOT}/EnumMap.cpp"
    "${UTILS_SRC_ROOT}/CrossPlatform.h" "${UTILS_SRC_ROOT}/CrossPlatform.cpp"
    "${UTILS_SRC_ROOT}/macros.h"
    "${UTILS_SRC_ROOT}/win.h"
)

add_library(easydrc_odb_utils SHARED ${UTILS_SOURCES})
add_library(EasyDRC::OdbUtils ALIAS easydrc_odb_utils)
target_compile_definitions(easydrc_odb_utils PRIVATE Utils_EXPORTS)
target_compile_options(easydrc_odb_utils PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/utf-8 /Zc:__cplusplus /wd4251>)
target_include_directories(easydrc_odb_utils
    PUBLIC
        $<BUILD_INTERFACE:${UTILS_SRC_ROOT}>
)
target_link_libraries(easydrc_odb_utils PRIVATE LibArchive::LibArchive)
set_target_properties(easydrc_odb_utils PROPERTIES
    OUTPUT_NAME "easydrc_odb_utils"
    WINDOWS_EXPORT_ALL_SYMBOLS OFF
)

# ── ODB++ Core ────────────────────────────────────────────────────────
set(ODB_SRC_ROOT "${ODB_CORE_ROOT}/OdbDesignLib")

set(ODB_CORE_SOURCES
    # FileModel / Design
    "${ODB_SRC_ROOT}/FileModel/Design/ComponentsFile.cpp"
    "${ODB_SRC_ROOT}/FileModel/Design/EdaDataFile.cpp"
    "${ODB_SRC_ROOT}/FileModel/Design/LayerDirectory.cpp"
    "${ODB_SRC_ROOT}/FileModel/Design/NetlistFile.cpp"
    "${ODB_SRC_ROOT}/FileModel/Design/FileArchive.cpp"
    "${ODB_SRC_ROOT}/FileModel/Design/StepDirectory.cpp"
    "${ODB_SRC_ROOT}/FileModel/Design/MatrixFile.cpp"
    "${ODB_SRC_ROOT}/FileModel/Design/MiscInfoFile.cpp"
    "${ODB_SRC_ROOT}/FileModel/Design/AttrListFile.cpp"
    "${ODB_SRC_ROOT}/FileModel/Design/RgbColor.cpp"
    "${ODB_SRC_ROOT}/FileModel/Design/StandardFontsFile.cpp"
    "${ODB_SRC_ROOT}/FileModel/Design/PropertyRecord.cpp"
    "${ODB_SRC_ROOT}/FileModel/Design/FeaturesFile.cpp"
    "${ODB_SRC_ROOT}/FileModel/Design/ContourPolygon.cpp"
    "${ODB_SRC_ROOT}/FileModel/Design/SymbolName.cpp"
    "${ODB_SRC_ROOT}/FileModel/Design/SymbolsDirectory.cpp"
    "${ODB_SRC_ROOT}/FileModel/Design/StepHdrFile.cpp"
    "${ODB_SRC_ROOT}/FileModel/Design/AttributeLookupTable.cpp"
    "${ODB_SRC_ROOT}/FileModel/Design/ComponentHeightTracer.cpp"
    "${ODB_SRC_ROOT}/FileModel/Design/ToolsFile.cpp"
    "${ODB_SRC_ROOT}/FileModel/OdbFile.cpp"
    "${ODB_SRC_ROOT}/FileModel/parse_info.cpp"
    "${ODB_SRC_ROOT}/FileModel/parse_error.cpp"
    "${ODB_SRC_ROOT}/FileModel/invalid_odb_error.cpp"
    # ProductModel
    "${ODB_SRC_ROOT}/ProductModel/Net.cpp"
    "${ODB_SRC_ROOT}/ProductModel/Component.cpp"
    "${ODB_SRC_ROOT}/ProductModel/Pin.cpp"
    "${ODB_SRC_ROOT}/ProductModel/PinConnection.cpp"
    "${ODB_SRC_ROOT}/ProductModel/Package.cpp"
    "${ODB_SRC_ROOT}/ProductModel/Part.cpp"
    "${ODB_SRC_ROOT}/ProductModel/Via.cpp"
    "${ODB_SRC_ROOT}/ProductModel/Design.cpp"
    # App（仅无 Crow 部分）
    "${ODB_SRC_ROOT}/App/DesignCache.cpp"
    "${ODB_SRC_ROOT}/App/OdbDesignArgs.cpp"
    # Text
    "${ODB_SRC_ROOT}/Text/Utf8Sanitizer.cpp"
    ${PROTO_SRCS}
)

add_library(easydrc_odb_core SHARED ${ODB_CORE_SOURCES})
add_library(EasyDRC::OdbCore ALIAS easydrc_odb_core)
target_compile_definitions(easydrc_odb_core PRIVATE OdbDesign_EXPORTS)
target_compile_options(easydrc_odb_core PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/utf-8 /Zc:__cplusplus /wd4251 /wd4250>)
target_include_directories(easydrc_odb_core
    PUBLIC
        $<BUILD_INTERFACE:${ODB_SRC_ROOT}>
        $<BUILD_INTERFACE:${PROTO_BINARY_DIR}>
        $<BUILD_INTERFACE:${ODB_CORE_ROOT}/include>
)
target_link_libraries(easydrc_odb_core
    PUBLIC
        easydrc_odb_utils
        protobuf::libprotobuf
    PRIVATE
        ZLIB::ZLIB
)
set_target_properties(easydrc_odb_core PROPERTIES
    OUTPUT_NAME "easydrc_odb_core"
    WINDOWS_EXPORT_ALL_SYMBOLS OFF
)
