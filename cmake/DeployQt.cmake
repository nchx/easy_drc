# 由 easydrc_deploy_qt() 在 POST_BUILD 阶段调用。
#
# windeployqt 会把 Qt DLL、平台插件和 QML 模块放到 exe 同目录，使 agent、
# F5、ctest 和直接双击都不再依赖 Qt bin 的 PATH。

if(NOT DEFINED EXE OR NOT EXISTS "${EXE}")
    message(FATAL_ERROR "DeployQt.cmake: EXE does not exist: ${EXE}")
endif()
if(NOT DEFINED WINDEPLOYQT OR NOT EXISTS "${WINDEPLOYQT}")
    message(FATAL_ERROR "DeployQt.cmake: windeployqt does not exist: ${WINDEPLOYQT}")
endif()
if(QML_DIR AND NOT IS_DIRECTORY "${QML_DIR}")
    message(FATAL_ERROR "DeployQt.cmake: QML_DIR does not exist: ${QML_DIR}")
endif()
if(QML_DIR)
    set(_qml_args --qmldir "${QML_DIR}")
endif()

if(CONFIG STREQUAL "Debug")
    set(_config_arg "--debug")
elseif(CONFIG STREQUAL "Release")
    set(_config_arg "--release")
else()
    message(FATAL_ERROR "DeployQt.cmake: unsupported configuration: ${CONFIG}")
endif()

execute_process(
    COMMAND "${WINDEPLOYQT}"
        "${_config_arg}"
        --no-translations
        --no-system-d3d-compiler
        --no-opengl-sw
        ${_qml_args}
        "${EXE}"
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _stdout
    ERROR_VARIABLE _stderr)

if(DEFINED LOG AND NOT LOG STREQUAL "")
    file(WRITE "${LOG}" "${_stdout}\n${_stderr}")
endif()

if(NOT _result EQUAL 0)
    message(FATAL_ERROR
        "windeployqt failed with exit code ${_result}\n${_stdout}\n${_stderr}")
endif()

message(STATUS "Qt runtime deployed: ${EXE}")
