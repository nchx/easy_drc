add_executable(db_tests
    test_gerber.cpp
    test_pool.cpp
    test_transaction.cpp
    test_geometry.cpp
    test_importer.cpp
    test_builder.cpp
    test_board3d.cpp
)
target_link_libraries(db_tests PRIVATE
    easydrc_db
    easydrc_board3d
    GTest::gtest
    GTest::gtest_main
    LibArchive::LibArchive
    TKDESTEP
)
target_include_directories(db_tests PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
if(MSVC)
    target_compile_options(db_tests PRIVATE /bigobj)
endif()

add_test(NAME db_tests COMMAND db_tests)
set(_easydrc_test_temp "${CMAKE_BINARY_DIR}/temp")
file(MAKE_DIRECTORY "${_easydrc_test_temp}")
set_tests_properties(db_tests PROPERTIES
    ENVIRONMENT "TEMP=${_easydrc_test_temp};TMP=${_easydrc_test_temp};TMPDIR=${_easydrc_test_temp}")
if(TARGET render_tests)
    add_test(NAME render_tests COMMAND render_tests)
    set_tests_properties(render_tests PROPERTIES
        ENVIRONMENT "TEMP=${_easydrc_test_temp};TMP=${_easydrc_test_temp};TMPDIR=${_easydrc_test_temp}")
    set(_render_test_environment)
    if(EASYDRC_TEST_QML_IMPORT_PATH)
        list(APPEND _render_test_environment
            "QML_IMPORT_PATH=path_list_prepend:${EASYDRC_TEST_QML_IMPORT_PATH}")
    endif()
    if(WIN32)
        get_target_property(_qtpaths Qt6::qtpaths IMPORTED_LOCATION)
        if(_qtpaths)
            get_filename_component(_qt_bin "${_qtpaths}" DIRECTORY)
            list(APPEND _render_test_environment "PATH=path_list_prepend:${_qt_bin}")
        endif()
    endif()
    if(_render_test_environment)
        set_tests_properties(render_tests PROPERTIES ENVIRONMENT_MODIFICATION
            "${_render_test_environment}")
    endif()
endif()
target_sources(db_tests PRIVATE test_dfm.cpp)
target_link_libraries(db_tests PRIVATE easydrc_dfm)
easydrc_deploy_runtime(db_tests)

find_package(Qt6 6.9 QUIET COMPONENTS Core)
if(TARGET Qt6::Core)
    add_executable(app_unit_tests
        test_app_units.cpp
        "${CMAKE_SOURCE_DIR}/src/app/dfm/files.cpp"
    )
    target_include_directories(app_unit_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/src"
        "${CMAKE_SOURCE_DIR}/src/app"
        "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    target_link_libraries(app_unit_tests PRIVATE
        easydrc_dfm
        Qt6::Core
        GTest::gtest
        GTest::gtest_main
    )
    add_test(NAME app_unit_tests COMMAND app_unit_tests)
    set_tests_properties(app_unit_tests PROPERTIES
        ENVIRONMENT "TEMP=${_easydrc_test_temp};TMP=${_easydrc_test_temp};TMPDIR=${_easydrc_test_temp}")
    easydrc_deploy_runtime(app_unit_tests)
    easydrc_deploy_qt(app_unit_tests "${CMAKE_SOURCE_DIR}/src/app/qml")
endif()
