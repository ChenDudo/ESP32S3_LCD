cmake_minimum_required(VERSION 3.16)
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/VERSION" PROJECT_VER LIMIT_COUNT 1)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/VERSION")
# PlatformIO/SCons consumes CMake's generated ASM sources without running Ninja
# custom commands. Generate embedded files during configuration as well, so a
# clean build does not depend on assembly left over from an earlier IDF build.
function(carplay_embed_binary target input)
    get_filename_component(input "${input}" ABSOLUTE)
    get_filename_component(name "${input}" NAME)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input}")
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DDATA_FILE=${input}"
        "-DSOURCE_FILE=${CMAKE_BINARY_DIR}/${name}.S" -DFILE_TYPE=BINARY
        -P "$ENV{IDF_PATH}/tools/cmake/scripts/data_file_embed_asm.cmake"
        COMMAND_ERROR_IS_FATAL ANY)
    # Do not register a Ninja custom command: pioarduino otherwise invokes Ninja
    # for these files and rebuilds their dependency libraries before SCons does.
    target_sources(${target} PRIVATE "${CMAKE_BINARY_DIR}/${name}.S")
endfunction()
list(APPEND EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/external/esp-h264-component/esp_h264")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(carplay_s3)
