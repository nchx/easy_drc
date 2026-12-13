find_package(GTest CONFIG REQUIRED)
find_package(LibArchive REQUIRED)

add_executable(db_tests
    test_pool.cpp
    test_transaction.cpp
    test_geometry.cpp
    test_importer.cpp
    test_builder.cpp
)
target_link_libraries(db_tests PRIVATE
    easydrc_db
    GTest::gtest
    GTest::gtest_main
    LibArchive::LibArchive
)
target_include_directories(db_tests PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}"
    ${LIBARCHIVE_INCLUDE_DIRS}
)
if(MSVC)
    target_compile_options(db_tests PRIVATE /bigobj)
endif()

add_test(NAME db_tests COMMAND db_tests)
if(TARGET render_tests)
    add_test(NAME render_tests COMMAND render_tests)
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
