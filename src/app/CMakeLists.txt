# ============================================================================
# src/app — 最外层应用壳层
#
# 依赖方向：src/app → src/view（渲染项）→ src/db、src/io（内核）。
# 应用层独占：入口、ProjectSession、图层面板/工程树模型、QML 界面与资源。
# ============================================================================
find_package(Qt6 6.9 REQUIRED COMPONENTS Quick Qml QuickWidgets Widgets QuickControls2)

add_library(pcb_app_session STATIC
    dfm/controller.cpp
    dfm/controller.hpp
    session/layer_list_model.cpp
    session/layer_list_model.hpp
    session/project_tree_model.cpp
    session/project_tree_model.hpp
    session/project_session.cpp
    session/project_session.hpp
    session/project_workspace.cpp
    session/project_workspace.hpp
)
target_include_directories(pcb_app_session PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(pcb_app_session PUBLIC pcb_render easydrc_dfm)
set_target_properties(pcb_app_session PROPERTIES AUTOMOC ON)

add_library(pcb_shell STATIC dfm/files.cpp dfm/manage.cpp dfm/panel.cpp main_window.cpp main_window.hpp)
target_link_libraries(pcb_shell PUBLIC pcb_app_session Qt6::QuickWidgets Qt6::Widgets)
add_executable(easy_drc main.cpp)
target_link_libraries(easy_drc PRIVATE pcb_shell Qt6::Qml Qt6::QuickControls2)
set_target_properties(easy_drc PROPERTIES AUTOMOC ON WIN32_EXECUTABLE ON)

# 预编译 SDK 与 vcpkg 传递运行库统一放到 exe 同目录，F5/直接双击不再依赖 PATH。
easydrc_deploy_runtime(easy_drc)
# Qt DLL / 平台插件 / QML 模块同样部署到 exe 同目录。
easydrc_deploy_qt(easy_drc "${CMAKE_CURRENT_SOURCE_DIR}/qml")

set(_app_qml
        qml/Main.qml
        qml/Theme.qml
        qml/components/LogoMark.qml
        qml/components/AppCheckBox.qml
        qml/components/TextButton.qml
        qml/components/AppMenuItem.qml
        qml/components/AppMenuButton.qml
        qml/components/ToolbarButton.qml
        qml/components/TreeRow.qml
        qml/components/LayerRow.qml
        qml/components/PanelTabs.qml
        qml/panels/ProjectPanel.qml
        qml/panels/LayerPanel.qml
        qml/panels/LeftDock.qml
        qml/panels/CanvasView.qml
        qml/panels/LogPanel.qml
)

qt_add_resources(easy_drc app_qml PREFIX "/app" FILES ${_app_qml})
if(TARGET render_tests)
    find_package(Qt6 6.9 REQUIRED COMPONENTS Test)
    target_link_libraries(render_tests PRIVATE pcb_shell Qt6::QuickControls2 Qt6::Test)
    qt_add_resources(render_tests app_test_qml PREFIX "/app" FILES ${_app_qml})
    # Tests can run next to a copy of the Qt DLLs without a complete QML deployment.
    if(WIN32)
        get_target_property(_qtpaths Qt6::qtpaths IMPORTED_LOCATION)
        execute_process(COMMAND "${_qtpaths}" --query QT_INSTALL_QML
            OUTPUT_VARIABLE EASYDRC_TEST_QML_IMPORT_PATH OUTPUT_STRIP_TRAILING_WHITESPACE)
        set(EASYDRC_TEST_QML_IMPORT_PATH "${EASYDRC_TEST_QML_IMPORT_PATH}" PARENT_SCOPE)
    endif()
endif()
