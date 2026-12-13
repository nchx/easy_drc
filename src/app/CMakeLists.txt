# ============================================================================
# src/app — 最外层应用壳层
#
# 依赖方向：src/app → src/view（渲染项）→ src/db、src/io（内核）。
# 应用层独占：入口、ProjectSession、图层面板/工程树模型、QML 界面与资源。
# ============================================================================
find_package(Qt6 6.9 REQUIRED COMPONENTS Quick Qml QuickWidgets Widgets QuickControls2)

add_library(pcb_app_session STATIC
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
target_link_libraries(pcb_app_session PUBLIC pcb_render)
set_target_properties(pcb_app_session PROPERTIES AUTOMOC ON)

add_library(pcb_shell STATIC main_window.cpp main_window.hpp)
target_link_libraries(pcb_shell PUBLIC pcb_app_session Qt6::QuickWidgets Qt6::Widgets)
add_executable(easy_drc main.cpp)
target_link_libraries(easy_drc PRIVATE pcb_shell Qt6::Qml Qt6::QuickControls2)
set_target_properties(easy_drc PROPERTIES AUTOMOC ON WIN32_EXECUTABLE ON)

# 预编译 SDK（KLayout / OdbDesign）不在 vcpkg 的 applocal 部署范围内，且
# OdbDesign 的 protobuf/abseil 传递依赖也不会被自动复制。把运行库放到
# 可执行文件旁后，VS Code 的启动按钮、F5 和直接双击都不再依赖 PATH 里的
# SDK/vcpkg 目录（Qt 运行库仍由启动配置的 PATH 提供）。
if(WIN32)
    set(_vcpkg_runtime "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
    add_custom_command(TARGET easy_drc POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:KLayout::db>"
            "$<TARGET_FILE:KLayout::tl>"
            "$<TARGET_FILE:KLayout::gsi>"
            "$<TARGET_FILE:OdbDesign::OdbDesign>"
            "$<TARGET_FILE:OdbDesign::Utils>"
            "$<IF:$<CONFIG:Debug>,$<TARGET_FILE_DIR:KLayout::db>/pthreadVC3d.dll,$<TARGET_FILE_DIR:KLayout::db>/pthreadVC3.dll>"
            "$<IF:$<CONFIG:Debug>,${_vcpkg_runtime}/debug/bin/libprotobufd.dll,${_vcpkg_runtime}/bin/libprotobuf.dll>"
            "$<IF:$<CONFIG:Debug>,${_vcpkg_runtime}/debug/bin/abseil_dll.dll,${_vcpkg_runtime}/bin/abseil_dll.dll>"
            "$<TARGET_FILE_DIR:easy_drc>"
        VERBATIM)

endif()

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
