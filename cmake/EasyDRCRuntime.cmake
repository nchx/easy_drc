# ============================================================================
# Windows 运行库部署
#
# KLayout / OdbDesign 是外部 SDK，vcpkg applocal 不会自动复制它们以及
# protobuf/abseil/libarchive 的传递运行库。所有可执行目标统一调用本函数，
# 把当前配置的运行库放到 exe 同目录，避免依赖启动器的 PATH。
# ============================================================================

function(easydrc_deploy_runtime target)
    if(NOT WIN32 OR NOT TARGET ${target})
        return()
    endif()
    if(NOT TARGET KLayout::db OR NOT TARGET OdbDesign::OdbDesign)
        return()
    endif()

    set(_vcpkg_bin "")
    if(VCPKG_INSTALLED_DIR AND VCPKG_TARGET_TRIPLET)
        set(_vcpkg_bin
            "$<IF:$<CONFIG:Debug>,${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/debug/bin,${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin>")
    endif()

    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            "-DDEST=$<TARGET_FILE_DIR:${target}>"
            "-DKLAYOUT_BIN=$<TARGET_FILE_DIR:KLayout::db>"
            "-DODBDESIGN_BIN=$<TARGET_FILE_DIR:OdbDesign::OdbDesign>"
            "-DVCPKG_BIN=${_vcpkg_bin}"
            -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/DeployRuntime.cmake"
        VERBATIM)
endfunction()

function(easydrc_deploy_qt target qml_dir)
    if(NOT WIN32 OR NOT TARGET ${target})
        return()
    endif()
    if(NOT TARGET Qt6::qtpaths)
        message(FATAL_ERROR "Qt6::qtpaths is required to deploy Qt runtime for ${target}")
    endif()

    get_target_property(_qtpaths Qt6::qtpaths IMPORTED_LOCATION)
    if(NOT _qtpaths)
        message(FATAL_ERROR "Qt6::qtpaths has no IMPORTED_LOCATION")
    endif()
    get_filename_component(_qt_bin "${_qtpaths}" DIRECTORY)
    set(_windeployqt "${_qt_bin}/windeployqt.exe")
    if(NOT EXISTS "${_windeployqt}")
        message(FATAL_ERROR "windeployqt.exe not found next to qtpaths: ${_windeployqt}")
    endif()

    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            "-DEXE=$<TARGET_FILE:${target}>"
            "-DWINDEPLOYQT=${_windeployqt}"
            "-DQML_DIR=${qml_dir}"
            "-DCONFIG=$<CONFIG>"
            "-DLOG=${CMAKE_CURRENT_BINARY_DIR}/windeployqt-$<CONFIG>.log"
            -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/DeployQt.cmake"
        COMMENT "Deploying Qt runtime for ${target} ($<CONFIG>)"
        VERBATIM)
endfunction()
