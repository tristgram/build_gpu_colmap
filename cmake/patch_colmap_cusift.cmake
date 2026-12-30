# Add cusift, a SIFT finder and matcher for NVIDIA cards under the MIT license,
# to COLMAP 4.1.1. Where it comes from and what was changed: docs/CUSIFT.md.
#
# Must run before the other COLMAP patches. Running it again does nothing.
#
# Usage: cmake -DCOLMAP_SOURCE_DIR=<path> -P patch_colmap_cusift.cmake

if(NOT DEFINED COLMAP_SOURCE_DIR)
    message(FATAL_ERROR "COLMAP_SOURCE_DIR must be defined")
endif()

if(EXISTS "${COLMAP_SOURCE_DIR}/src/thirdparty/cusift/CMakeLists.txt")
    message(STATUS "cusift is already in COLMAP")
    return()
endif()

find_package(Git REQUIRED)
# git apply changes all files or none.
execute_process(
    COMMAND "${GIT_EXECUTABLE}" apply --whitespace=nowarn
        "${CMAKE_CURRENT_LIST_DIR}/../patches/colmap-4.1.1-cusift.patch"
    WORKING_DIRECTORY "${COLMAP_SOURCE_DIR}"
    RESULT_VARIABLE RESULT
    ERROR_VARIABLE ERRORS)
if(NOT RESULT EQUAL 0)
    message(FATAL_ERROR "The cusift patch does not fit this COLMAP:\n${ERRORS}")
endif()
# git apply can skip files without an error when run in the wrong place.
file(STRINGS "${COLMAP_SOURCE_DIR}/CMakeLists.txt" FOUND REGEX "option\\(CUSIFT_ENABLED")
if(NOT FOUND OR NOT EXISTS "${COLMAP_SOURCE_DIR}/src/colmap/feature/cusift_matcher.cc")
    message(FATAL_ERROR "The cusift patch was not applied")
endif()
message(STATUS "Added cusift to COLMAP")
