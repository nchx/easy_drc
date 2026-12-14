# ============================================================================
# FindLibArchive 只记录一个 LibArchive_LIBRARY；Visual Studio 多配置生成器
# 会把它固定到 debug/lib/archive.lib。vcpkg 布局下改为按配置取用，避免
# Release 目标链接 Debug 导入库。
# ============================================================================

find_package(LibArchive REQUIRED)

if(WIN32 AND VCPKG_INSTALLED_DIR AND VCPKG_TARGET_TRIPLET AND TARGET LibArchive::LibArchive)
    set(_easydrc_vcpkg_root "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
    find_library(_easydrc_archive_release NAMES archive libarchive
        PATHS "${_easydrc_vcpkg_root}/lib" NO_DEFAULT_PATH NO_CACHE)
    find_library(_easydrc_archive_debug NAMES archive libarchive
        PATHS "${_easydrc_vcpkg_root}/debug/lib" NO_DEFAULT_PATH NO_CACHE)
    if(_easydrc_archive_release AND _easydrc_archive_debug)
        set_target_properties(LibArchive::LibArchive PROPERTIES
            IMPORTED_CONFIGURATIONS "RELEASE;DEBUG"
            IMPORTED_LOCATION_RELEASE "${_easydrc_archive_release}"
            IMPORTED_LOCATION_DEBUG "${_easydrc_archive_debug}")
    else()
        message(WARNING "vcpkg libarchive not found under ${_easydrc_vcpkg_root}; using single-config import.")
    endif()
    unset(_easydrc_vcpkg_root)
    unset(_easydrc_archive_release)
    unset(_easydrc_archive_debug)
endif()
