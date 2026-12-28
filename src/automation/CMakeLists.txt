find_package(Qt6 6.9 QUIET COMPONENTS Core)
if(NOT TARGET Qt6::Core)
    return()
endif()

# GUI and automation use the same rule migration and report writer.
add_library(easydrc_formats STATIC ../app/dfm/files.cpp)
target_include_directories(easydrc_formats PRIVATE ../app)
target_link_libraries(easydrc_formats PUBLIC easydrc_dfm Qt6::Core)

protobuf_generate(LANGUAGE cpp OUT_VAR ipc_sources PROTOS easydrc_ipc.proto)
add_library(easydrc_ipc STATIC service.cpp geometry.cpp jobs.cpp ${ipc_sources})
target_include_directories(easydrc_ipc PUBLIC "${CMAKE_CURRENT_BINARY_DIR}" PRIVATE ../app)
target_link_libraries(easydrc_ipc PUBLIC easydrc_formats protobuf::libprotobuf)
add_executable(easy_drc_cli main.cpp)
# Refresh the Python command layer even when only .py files have changed.
set(cli_python "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/python/src/easydrc")
file(GLOB cli_modules CONFIGURE_DEPENDS "${cli_python}/*.py")
set(cli_package "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/python/easydrc")
add_custom_target(easydrc_cli_python
    COMMAND ${CMAKE_COMMAND} -E make_directory "${cli_package}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${cli_modules} "${cli_package}"
    VERBATIM)
add_dependencies(easy_drc_cli easydrc_cli_python)
target_link_libraries(easy_drc_cli PRIVATE easydrc_ipc)
easydrc_deploy_runtime(easy_drc_cli)
easydrc_deploy_qt(easy_drc_cli "")
