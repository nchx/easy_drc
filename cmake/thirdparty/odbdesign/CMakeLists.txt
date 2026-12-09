# ============================================================================
# OdbDesign Core SDK overlay — 独立 CMake 工程
#
# 依据 docs/技术方案/build.md §6：
#   - 不直接 add_subdirectory(3rdParty/OdbDesign)（会拉取 Crow/gRPC/App/Server）。
#   - 显式列 FileModel、ProductModel、必要 Utils 源文件。
#   - 保留 protobuf 生成（proto import 闭包），保留 libarchive/zlib。
#   - 设置 OdbDesign_EXPORTS / Utils_EXPORTS 控制 Windows DLL 导出。
#
# 裁剪说明（见 docs/status/决议记录.md ADR-014）：
#   核心解析/模型依赖链（FileArchive → StepDirectory → EdaDataFile → DesignCache）
#   不含 Crow；Crow 仅存在于 App 服务端文件（IOdbServerApp/RouteController/
#   RequestAuthentication*/crow_win.h/CrowReturnable）。Core 目标不编译这些文件，
#   故无需 Crow/gRPC 依赖。
# ============================================================================

cmake_minimum_required(VERSION 3.25)
project(OdbDesignCore LANGUAGES CXX)

if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
add_compile_options("$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")
add_compile_options("$<$<CXX_COMPILER_ID:MSVC>:/Zc:__cplusplus>")
add_compile_options("$<$<CXX_COMPILER_ID:MSVC>:/wd4251>")  # dll-interface warning

# 上游源码根
set(ODBDESIGN_SRC_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../3rdParty/OdbDesign")

# ── 依赖 ──────────────────────────────────────────────────────────────
find_package(protobuf CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
find_package(ZLIB REQUIRED)

# ── protobuf 生成 ─────────────────────────────────────────────────────
set(PROTO_DIR "${ODBDESIGN_SRC_ROOT}/OdbDesignLib/protoc")
file(GLOB PROTO_FILES "${PROTO_DIR}/*.proto")

set(PROTO_BINARY_DIR "${CMAKE_CURRENT_BINARY_DIR}/protoc")
file(MAKE_DIRECTORY "${PROTO_BINARY_DIR}")

# 依赖 protobuf::libprotobuf 以使用 protobuf_generate
find_package(Protobuf CONFIG REQUIRED)

# 用上游同名函数生成 .pb.h/.pb.cc（EXPORT_MACRO 为空：Core 内生成文件本身不使用导出宏）
protobuf_generate(
    LANGUAGE cpp
    OUT_VAR PROTO_SRCS
    PROTOS ${PROTO_FILES}
    IMPORT_DIRS ${PROTO_DIR}
    PROTOC_OUT_DIR "${PROTO_BINARY_DIR}"
)

# ── Utils（Crow-free 子集） ───────────────────────────────────────────
set(UTILS_SRC_ROOT "${ODBDESIGN_SRC_ROOT}/Utils")

set(UTILS_SOURCES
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

add_library(Utils SHARED ${UTILS_SOURCES})
target_compile_definitions(Utils PRIVATE Utils_EXPORTS)
target_include_directories(Utils
    PUBLIC
        $<BUILD_INTERFACE:${UTILS_SRC_ROOT}>
    INTERFACE
        $<INSTALL_INTERFACE:include>
)
target_link_libraries(Utils PRIVATE LibArchive::LibArchive)
set_target_properties(Utils PROPERTIES OUTPUT_NAME "odbdesign_utils")

# ── OdbDesign Core ────────────────────────────────────────────────────
set(ODB_SRC_ROOT "${ODBDESIGN_SRC_ROOT}/OdbDesignLib")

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
    # App（仅无 Crow 部分：DesignCache / OdbDesignArgs）
    # IOdbApp / OdbAppBase 依赖 IOdbServerApp -> crow_win.h，属服务端，Core 不编译。
    "${ODB_SRC_ROOT}/App/DesignCache.cpp"
    "${ODB_SRC_ROOT}/App/OdbDesignArgs.cpp"
    # Text
    "${ODB_SRC_ROOT}/Text/Utf8Sanitizer.cpp"
    ${PROTO_SRCS}
)

add_library(OdbDesign SHARED ${ODB_CORE_SOURCES})
target_compile_definitions(OdbDesign PRIVATE OdbDesign_EXPORTS)
target_compile_options(OdbDesign PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/wd4250>)
target_include_directories(OdbDesign
    PUBLIC
        $<BUILD_INTERFACE:${ODB_SRC_ROOT}>
        $<BUILD_INTERFACE:${PROTO_BINARY_DIR}>
    INTERFACE
        $<INSTALL_INTERFACE:include>
)
target_link_libraries(OdbDesign PUBLIC Utils protobuf::libprotobuf)
target_link_libraries(OdbDesign PRIVATE ZLIB::ZLIB)
set_target_properties(OdbDesign PROPERTIES OUTPUT_NAME "odbdesign_core")

# ── 安装 ──────────────────────────────────────────────────────────────
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

install(TARGETS OdbDesign Utils
    EXPORT OdbDesignTargets
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
)

# 安装头文件（保持上游相对结构 FileModel/、ProductModel/、App/、Text/）
install(DIRECTORY "${ODB_SRC_ROOT}/FileModel" DESTINATION include FILES_MATCHING PATTERN "*.h")
install(DIRECTORY "${ODB_SRC_ROOT}/ProductModel" DESTINATION include FILES_MATCHING PATTERN "*.h")
install(DIRECTORY "${ODB_SRC_ROOT}/Text" DESTINATION include FILES_MATCHING PATTERN "*.h")
# 裁剪版伞头（不含 Crow 依赖），替代上游 OdbDesign.h
install(FILES "${CMAKE_CURRENT_LIST_DIR}/include/OdbDesign.h" DESTINATION include)
install(FILES "${ODB_SRC_ROOT}/IProtoBuffable.h" "${ODB_SRC_ROOT}/Constants.h" "${ODB_SRC_ROOT}/enums.h" "${ODB_SRC_ROOT}/odbdesign_export.h" DESTINATION include)
# App 仅装无 Crow 依赖的头
install(FILES "${ODB_SRC_ROOT}/App/DesignCache.h" "${ODB_SRC_ROOT}/App/OdbDesignArgs.h" DESTINATION include/App)
# Utils 头
install(DIRECTORY "${UTILS_SRC_ROOT}/" DESTINATION include/Utils FILES_MATCHING PATTERN "*.h")
# protobuf 生成头
install(DIRECTORY "${PROTO_BINARY_DIR}/" DESTINATION include/protoc FILES_MATCHING PATTERN "*.h")

# Config 导出
install(EXPORT OdbDesignTargets
    NAMESPACE OdbDesign::
    FILE OdbDesignTargets.cmake
    DESTINATION lib/cmake/OdbDesign
)

configure_package_config_file(
    "${CMAKE_CURRENT_LIST_DIR}/OdbDesignConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/OdbDesignConfig.cmake"
    INSTALL_DESTINATION lib/cmake/OdbDesign
)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/OdbDesignConfigVersion.cmake"
    VERSION 0.1.0
    COMPATIBILITY AnyNewerVersion
)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/OdbDesignConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/OdbDesignConfigVersion.cmake"
    DESTINATION lib/cmake/OdbDesign
)
