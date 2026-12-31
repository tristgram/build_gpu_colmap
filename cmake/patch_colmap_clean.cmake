# Make COLMAP free of code that may not be handed on with a paid program, while
# the graphics card keeps solving the cameras (CUDA + cuDSS through Ceres).
#
#   SiftGPU       (non-commercial)  tied to CUDA in COLMAP; now only with OpenGL
#   CHOLMOD       (GPL modules)     sparse_cholesky.{h,cc} replaced, link removed
#   CGAL, LSD     (GPL, AGPL)       switched off by options in the main CMakeLists
#
# In place of SiftGPU, picture features are found and matched on the graphics
# card with cusift, see patch_colmap_cusift.cmake.
#
# Every step stops the build when the text it expects is not there.
#
# Usage: cmake -DCOLMAP_SOURCE_DIR=<path> -P patch_colmap_clean.cmake

if(NOT DEFINED COLMAP_SOURCE_DIR)
    message(FATAL_ERROR "COLMAP_SOURCE_DIR must be defined")
endif()

# Replace OLD_TEXT, which must be there exactly once, by NEW_TEXT. A file that
# already has NEW_TEXT and no OLD_TEXT is left alone.
function(replace_once FILE_NAME OLD_TEXT NEW_TEXT)
    set(FILE_PATH "${COLMAP_SOURCE_DIR}/${FILE_NAME}")
    if(NOT EXISTS "${FILE_PATH}")
        message(FATAL_ERROR "${FILE_PATH} not found")
    endif()
    file(READ "${FILE_PATH}" CONTENT)
    string(FIND "${CONTENT}" "${OLD_TEXT}" FIRST)
    string(FIND "${CONTENT}" "${OLD_TEXT}" LAST REVERSE)
    if(FIRST EQUAL -1)
        string(FIND "${CONTENT}" "${NEW_TEXT}" DONE)
        if(DONE EQUAL -1)
            message(FATAL_ERROR "${FILE_NAME}: '${OLD_TEXT}' not found")
        endif()
        message(STATUS "${FILE_NAME} already patched")
        return()
    endif()
    if(NOT FIRST EQUAL LAST)
        message(FATAL_ERROR "${FILE_NAME}: '${OLD_TEXT}' found more than once")
    endif()
    string(REPLACE "${OLD_TEXT}" "${NEW_TEXT}" CONTENT "${CONTENT}")
    file(WRITE "${FILE_PATH}" "${CONTENT}")
    message(STATUS "Patched ${FILE_NAME}")
endfunction()

# Put our version of a file in place of the one we know. A different original
# means that COLMAP was updated and our version must be looked at again.
function(replace_file FILE_NAME NEW_FILE EXPECTED_SHA256)
    set(FILE_PATH "${COLMAP_SOURCE_DIR}/${FILE_NAME}")
    file(READ "${FILE_PATH}" CONTENT)
    file(READ "${NEW_FILE}" NEW_CONTENT)
    # Line endings depend on the git settings of the computer.
    string(REPLACE "\r" "" CONTENT "${CONTENT}")
    string(REPLACE "\r" "" NEW_CONTENT "${NEW_CONTENT}")
    if(CONTENT STREQUAL NEW_CONTENT)
        message(STATUS "${FILE_NAME} already replaced")
        return()
    endif()
    string(SHA256 ACTUAL_SHA256 "${CONTENT}")
    if(NOT ACTUAL_SHA256 STREQUAL EXPECTED_SHA256)
        message(FATAL_ERROR "${FILE_NAME} is not the version our replacement was written for")
    endif()
    file(WRITE "${FILE_PATH}" "${NEW_CONTENT}")
    message(STATUS "Replaced ${FILE_NAME}")
endfunction()

replace_once("cmake/FindDependencies.cmake"
    "if(OPENGL_ENABLED OR CUDA_ENABLED)"
    "if(OPENGL_ENABLED) # Take Zero: CUDA alone does not bring in SiftGPU")

# Finding features already asks for CUDA or OpenGL here, matching only for what
# came with SiftGPU, and would turn the graphics card down.
replace_once("src/colmap/feature/matcher.cc"
    "#ifndef COLMAP_GPU_ENABLED"
    "#if !defined(COLMAP_GPU_ENABLED) && !defined(COLMAP_CUDA_ENABLED)")

replace_once("cmake/FindDependencies.cmake"
    "find_package(CHOLMOD REQUIRED)"
    "# Take Zero: no CHOLMOD, see src/colmap/optim/sparse_cholesky.h")

replace_once("src/colmap/optim/CMakeLists.txt"
    "        CHOLMOD::CHOLMOD"
    "        # Take Zero: no CHOLMOD")

replace_file("src/colmap/optim/sparse_cholesky.h"
    "${CMAKE_CURRENT_LIST_DIR}/clean/sparse_cholesky.h"
    "e1a453f01cf97941f64f41f7cccee29b66ef3f42b15327b463650d63c489210a")

replace_file("src/colmap/optim/sparse_cholesky.cc"
    "${CMAKE_CURRENT_LIST_DIR}/clean/sparse_cholesky.cc"
    "ec586b2da2faa16e3f6d63f5b4f98a69b4bee9e38287093755e792973673c434")
