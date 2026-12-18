# 由 easydrc_deploy_runtime() 在 POST_BUILD 阶段调用。

if(NOT DEFINED DEST OR DEST STREQUAL "")
    message(FATAL_ERROR "DeployRuntime.cmake: DEST is required")
endif()

file(MAKE_DIRECTORY "${DEST}")

set(_patterns
    "klayout_.*\\.dll$"
    "TK[A-Za-z0-9_]+\\.dll$"
    "easydrc_odb_.*\\.dll$"
    "pthreadVC3.*\\.dll$"
    "z\\.dll$"
    "zd\\.dll$"
    "zstd\\.dll$"
    "abseil_dll\\.dll$"
    "archive\\.dll$"
    "bz2d?\\.dll$"
    "liblzma\\.dll$"
    "lz4d?\\.dll$"
    "libprotobufd?\\.dll$"
    "libcrypto-3-x64\\.dll$"
    "libssl-3-x64\\.dll$"
    "freetype\\.dll$"
    "libpng16\\.dll$"
)

function(_copy_runtime_dlls dir)
    if(NOT IS_DIRECTORY "${dir}")
        return()
    endif()
    file(GLOB _dlls "${dir}/*.dll")
    foreach(_dll IN LISTS _dlls)
        get_filename_component(_name "${_dll}" NAME)
        set(_keep FALSE)
        foreach(_pattern IN LISTS _patterns)
            if(_name MATCHES "${_pattern}")
                set(_keep TRUE)
                break()
            endif()
        endforeach()
        if(_keep)
            execute_process(
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_dll}" "${DEST}"
                RESULT_VARIABLE _result)
            if(NOT _result EQUAL 0)
                message(FATAL_ERROR "Failed to deploy ${_name} to ${DEST}")
            endif()
        endif()
    endforeach()
endfunction()

_copy_runtime_dlls("${KLAYOUT_BIN}")
_copy_runtime_dlls("${ODBCORE_BIN}")
_copy_runtime_dlls("${ODBUTILS_BIN}")
_copy_runtime_dlls("${TKERNEL_BIN}")
if(DEFINED VCPKG_BIN AND NOT VCPKG_BIN STREQUAL "")
    _copy_runtime_dlls("${VCPKG_BIN}")
endif()
