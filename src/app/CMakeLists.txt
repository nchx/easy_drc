# ============================================================================
# src/app — 最外层应用壳层
#
# 依赖方向：src/app → src/view（渲染项）→ src/db、src/io（内核）。
# 应用层独占：入口、ProjectSession、图层面板/工程树模型、QML 界面与资源。
# ============================================================================
find_package(Qt6 6.9 REQUIRED COMPONENTS Quick Qml QuickControls2)

add_executable(pcb_viewer
    main.cpp
    session/layer_list_model.cpp
    session/layer_list_model.hpp
    session/project_tree_model.cpp
    session/project_tree_model.hpp
    session/project_session.cpp
    session/project_session.hpp
    session/window_helper.cpp
    session/window_helper.hpp
)

target_include_directories(pcb_viewer PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(pcb_viewer PRIVATE pcb_render Qt6::Qml Qt6::QuickControls2)
set_target_properties(pcb_viewer PROPERTIES AUTOMOC ON WIN32_EXECUTABLE ON)

# 预编译 SDK（KLayout / OdbDesign）不在 vcpkg 的 applocal 部署范围内，且
# OdbDesign 的 protobuf/abseil 传递依赖也不会被自动复制。把运行库放到
# 可执行文件旁后，VS Code 的启动按钮、F5 和直接双击都不再依赖 PATH 里的
# SDK/vcpkg 目录（Qt 运行库仍由启动配置的 PATH 提供）。
if(WIN32)
    set(_vcpkg_runtime "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
    add_custom_command(TARGET pcb_viewer POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:KLayout::db>"
            "$<TARGET_FILE:KLayout::tl>"
            "$<TARGET_FILE:KLayout::gsi>"
            "$<TARGET_FILE:OdbDesign::OdbDesign>"
            "$<TARGET_FILE:OdbDesign::Utils>"
            "$<IF:$<CONFIG:Debug>,${KLayout_ROOT}/bin/pthreadVC3d.dll,${KLayout_ROOT}/bin/pthreadVC3.dll>"
            "$<IF:$<CONFIG:Debug>,${_vcpkg_runtime}/debug/bin/libprotobufd.dll,${_vcpkg_runtime}/bin/libprotobuf.dll>"
            "$<IF:$<CONFIG:Debug>,${_vcpkg_runtime}/debug/bin/abseil_dll.dll,${_vcpkg_runtime}/bin/abseil_dll.dll>"
            "$<TARGET_FILE_DIR:pcb_viewer>"
        VERBATIM)
endif()

qt_add_resources(pcb_viewer app_qml
    PREFIX "/app"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}"
    FILES
        qml/Main.qml
        qml/Theme.qml
        qml/components/LogoMark.qml
        qml/components/AppCheckBox.qml
        qml/components/TextButton.qml
        qml/components/AppMenuItem.qml
        qml/components/AppMenuButton.qml
        qml/components/ToolbarButton.qml
        qml/components/WindowControlButton.qml
        qml/components/WindowResizeHandles.qml
        qml/components/TreeRow.qml
        qml/components/LayerRow.qml
        qml/components/PanelTabs.qml
        qml/panels/ProjectPanel.qml
        qml/panels/LayerPanel.qml
        qml/panels/LeftDock.qml
        qml/panels/CanvasView.qml
        qml/bars/TitleBar.qml
        qml/bars/StatusBar.qml
)
