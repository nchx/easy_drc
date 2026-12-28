# ============================================================================
# src/app — 纯 QML 应用层
#
# 依赖方向：src/app → src/view（渲染项）→ src/db、src/io（内核）。
# 应用层独占：入口、ProjectSession、QML 展示模型、ApplicationWindow 与资源。
# 本目标不链接 Qt Widgets / QuickWidgets。
# ============================================================================
find_package(Qt6 6.9 REQUIRED COMPONENTS
    Quick Qml Quick3D QuickControls2 QuickLayouts QuickDialogs2 Concurrent Network)

add_library(pcb_app_session STATIC
    session/fabrication.cpp
    board3d/board_model_controller.cpp
    board3d/board_model_controller.hpp
    board3d/board_model_manifest.cpp
    board3d/board_model_manifest.hpp
    board3d/board_model_presentation.cpp
    board3d/board_model_presentation.hpp
    dfm/controller.cpp
    dfm/controller.hpp
    dfm/files.hpp
    dfm/results_model.cpp
    dfm/results_model.hpp
    dfm/rule_editor.cpp
    dfm/rule_editor.hpp
    qml_types.cpp
    qml_types.hpp
    session/layer_list_model.cpp
    session/layer_list_model.hpp
    session/project_tree_model.cpp
    session/project_tree_model.hpp
    session/object_selection.cpp
    cam/cam_commands.cpp
    cam/cam_fields.cpp
    cam/cam_geometry.hpp
    cam/cam_snap.cpp
    cam/cam_transform.cpp
    session/project_session.cpp
    session/project_session.hpp
    session/project_workspace.cpp
    session/project_workspace.hpp
    session/workspace_tree_model.cpp
    session/workspace_tree_model.hpp
)
target_include_directories(pcb_app_session PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(pcb_app_session
    PUBLIC
        pcb_render
        easydrc_board3d
        easydrc_dfm
        easydrc_formats
    PRIVATE
        Qt6::Concurrent
        LibArchive::LibArchive
)
set_target_properties(pcb_app_session PROPERTIES AUTOMOC ON)

add_executable(easy_drc main.cpp ipc_server.cpp)
add_dependencies(easy_drc easy_drc_cli)
target_link_libraries(easy_drc PRIVATE
    easydrc_ipc
    Qt6::Network
    Qt6::Concurrent
    pcb_app_session
    Qt6::Quick
    Qt6::Qml
    Qt6::Quick3D
    Qt6::QuickControls2
    Qt6::QuickLayouts
    Qt6::QuickDialogs2
)
set_target_properties(easy_drc PROPERTIES AUTOMOC ON WIN32_EXECUTABLE ON)

# 预编译 SDK 与 vcpkg 传递运行库统一放到 exe 同目录，F5/直接双击不再依赖 PATH。
easydrc_deploy_runtime(easy_drc)
# Qt DLL / 平台插件 / QML 模块同样部署到 exe 同目录。
easydrc_deploy_qt(easy_drc "${CMAKE_CURRENT_SOURCE_DIR}/qml")

file(GLOB_RECURSE _app_qml CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" qml/*.qml)

qt_add_resources(easy_drc app_qml PREFIX "/app" FILES ${_app_qml})
if(TARGET render_tests)
    find_package(Qt6 6.9 REQUIRED COMPONENTS Test)
    target_link_libraries(render_tests PRIVATE
        pcb_app_session
        Qt6::QuickControls2
        Qt6::QuickLayouts
        Qt6::QuickDialogs2
        Qt6::Test
        TKDESTEP
    )
    qt_add_resources(render_tests app_test_qml PREFIX "/app" FILES ${_app_qml})
    # Tests can run next to a copy of the Qt DLLs without a complete QML deployment.
    if(WIN32)
        get_target_property(_qtpaths Qt6::qtpaths IMPORTED_LOCATION)
        execute_process(COMMAND "${_qtpaths}" --query QT_INSTALL_QML
            OUTPUT_VARIABLE EASYDRC_TEST_QML_IMPORT_PATH OUTPUT_STRIP_TRAILING_WHITESPACE)
        set(EASYDRC_TEST_QML_IMPORT_PATH "${EASYDRC_TEST_QML_IMPORT_PATH}" PARENT_SCOPE)
    endif()
endif()
