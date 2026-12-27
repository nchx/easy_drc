find_package(Qt6 6.9 REQUIRED COMPONENTS Quick Quick3D GuiPrivate ShaderTools)
add_library(pcb_render STATIC
    board_geometry.cpp
    board_geometry.hpp
    board_surface.cpp
    board_surface.hpp
    canvas.cpp
    canvas.hpp
    component_drawing.cpp
    component_drawing.hpp
    layer_cache.cpp
    surface_compiler.cpp
    mesh_blocks.cpp
    render_node.cpp
)
set_target_properties(pcb_render PROPERTIES AUTOMOC ON)
target_include_directories(pcb_render PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(pcb_render
    PUBLIC
        easydrc_db
        easydrc_board3d
        Qt6::Quick
        Qt6::Quick3D
    PRIVATE
        Qt6::GuiPrivate
)
target_compile_definitions(pcb_render PUBLIC QT_NO_KEYWORDS)
qt_add_resources(pcb_render pcb_qml PREFIX "/pcb" FILES Canvas.qml FilmLayer.qml)
qt_add_shaders(pcb_render pcb_shaders PREFIX "/pcb" GLSL "300es,330"
    FILES shaders/primitive.vert shaders/primitive.frag shaders/film.frag
          shaders/curve.vert shaders/curve.frag)
if(EASYDRC_BUILD_TESTS)
    add_executable(render_tests
        ${PROJECT_SOURCE_DIR}/tests/test_render.cpp
        ${PROJECT_SOURCE_DIR}/tests/test_board_surface.cpp
    )
    target_link_libraries(render_tests PRIVATE pcb_render Qt6::GuiPrivate GTest::gtest)
    easydrc_deploy_runtime(render_tests)
endif()
