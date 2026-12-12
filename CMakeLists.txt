cmake_minimum_required(VERSION 3.21)
project(QuirewiseCore VERSION 0.17.0 LANGUAGES C)

option(QUIREWISE_BUILD_SHARED "Build Quirewise libraries as shared libraries" OFF)
option(QUIREWISE_CORE_SANITIZE "Build with address/undefined sanitizers" OFF)

if(QUIREWISE_BUILD_SHARED)
    set(QW_LIBRARY_TYPE SHARED)
else()
    set(QW_LIBRARY_TYPE STATIC)
endif()

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(CTest)

if(NOT TARGET Quirewise::Types)
    if(QUIREWISE_TYPES_SOURCE_DIR)
        add_subdirectory("${QUIREWISE_TYPES_SOURCE_DIR}"
                         "${CMAKE_CURRENT_BINARY_DIR}/quirewise-types")
    else()
        find_package(QuirewiseTypes CONFIG REQUIRED)
    endif()
endif()

add_library(quirewise_core ${QW_LIBRARY_TYPE}
    src/arena.c
    src/base64.c
    src/flate.c
    src/zip.c
    src/zip_write.c
    src/xml.c
    src/io.c
    src/ir.c
    src/layout.c
    src/json_write.c
    src/json_read.c
    src/provider_names.c
    src/registry.c
    src/report.c
    src/sha256.c
    src/api.c
    src/util.c)
add_library(Quirewise::Core ALIAS quirewise_core)

set_target_properties(quirewise_core PROPERTIES
    EXPORT_NAME Core
    POSITION_INDEPENDENT_CODE ON
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)
string(REPLACE "." ";" QW_CORE_VERSION_PARTS "${PROJECT_VERSION}")
list(GET QW_CORE_VERSION_PARTS 0 QW_CORE_VERSION_MAJOR)
list(GET QW_CORE_VERSION_PARTS 1 QW_CORE_VERSION_MINOR)
list(GET QW_CORE_VERSION_PARTS 2 QW_CORE_VERSION_PATCH)
target_compile_definitions(quirewise_core PUBLIC
    QW_CORE_VERSION_MAJOR=${QW_CORE_VERSION_MAJOR}
    QW_CORE_VERSION_MINOR=${QW_CORE_VERSION_MINOR}
    QW_CORE_VERSION_PATCH=${QW_CORE_VERSION_PATCH}
    QW_CORE_VERSION_STRING="${PROJECT_VERSION}")

target_compile_features(quirewise_core PUBLIC c_std_11)
target_link_libraries(quirewise_core PUBLIC Quirewise::Types)
target_include_directories(quirewise_core
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")

if(MSVC)
    target_compile_options(quirewise_core PRIVATE /W4)
else()
    target_compile_options(quirewise_core PRIVATE -Wall -Wextra -Wpedantic -Wshadow
        -Wstrict-prototypes -Wmissing-prototypes)
endif()

if(QUIREWISE_CORE_SANITIZE AND NOT MSVC)
    target_compile_options(quirewise_core PUBLIC -fsanitize=address,undefined
        -fno-omit-frame-pointer)
    target_link_options(quirewise_core PUBLIC -fsanitize=address,undefined)
endif()

install(TARGETS quirewise_core EXPORT QuirewiseCoreTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(DIRECTORY include/ DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(EXPORT QuirewiseCoreTargets
    FILE QuirewiseCoreTargets.cmake
    NAMESPACE Quirewise::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/QuirewiseCore")

configure_package_config_file(
    cmake/QuirewiseCoreConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseCoreConfig.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/QuirewiseCore")
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseCoreConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}"
    COMPATIBILITY SameMajorVersion)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseCoreConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/QuirewiseCoreConfigVersion.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/QuirewiseCore")

if(BUILD_TESTING)
    add_executable(quirewise_core_test tests/core_test.c)
    target_compile_features(quirewise_core_test PRIVATE c_std_11)
    target_link_libraries(quirewise_core_test PRIVATE Quirewise::Core)
    add_test(NAME quirewise_core COMMAND quirewise_core_test)

    add_executable(quirewise_core_json_test tests/json_test.c)
    target_compile_features(quirewise_core_json_test PRIVATE c_std_11)
    target_link_libraries(quirewise_core_json_test PRIVATE Quirewise::Core)
    add_test(NAME quirewise_core_json COMMAND quirewise_core_json_test)

    add_executable(quirewise_core_determinism_test tests/determinism_test.c)
    target_compile_features(quirewise_core_determinism_test PRIVATE c_std_11)
    target_link_libraries(quirewise_core_determinism_test PRIVATE Quirewise::Core)
    add_test(NAME quirewise_core_determinism COMMAND quirewise_core_determinism_test)

    add_executable(quirewise_layout_test tests/layout_test.c)
    target_compile_features(quirewise_layout_test PRIVATE c_std_11)
    target_link_libraries(quirewise_layout_test PRIVATE Quirewise::Core)
    add_test(NAME quirewise_layout COMMAND quirewise_layout_test)

    add_executable(quirewise_zip_test tests/zip_test.c)
    target_compile_features(quirewise_zip_test PRIVATE c_std_11)
    target_link_libraries(quirewise_zip_test PRIVATE Quirewise::Core)
    add_test(NAME quirewise_zip COMMAND quirewise_zip_test)

    add_executable(quirewise_xml_test tests/xml_test.c)
    target_compile_features(quirewise_xml_test PRIVATE c_std_11)
    target_link_libraries(quirewise_xml_test PRIVATE Quirewise::Core)
    add_test(NAME quirewise_xml COMMAND quirewise_xml_test)

    add_executable(quirewise_flate_test tests/flate_test.c)
    target_compile_features(quirewise_flate_test PRIVATE c_std_11)
    target_link_libraries(quirewise_flate_test PRIVATE Quirewise::Core)
    add_test(NAME quirewise_flate COMMAND quirewise_flate_test)
endif()

if(QUIREWISE_BUILD_SHARED AND WIN32)
    set_target_properties(quirewise_core PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
endif()
