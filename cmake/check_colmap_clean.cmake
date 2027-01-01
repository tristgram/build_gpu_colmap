# Read the link lines CMake wrote for COLMAP and stop if a library or source we
# may not hand on is in them. Runs before COLMAP is compiled.
#
# Usage: cmake -DCOLMAP_BINARY_DIR=<path> -P check_colmap_clean.cmake

set(NINJA_FILE "${COLMAP_BINARY_DIR}/build.ninja")
if(NOT EXISTS "${NINJA_FILE}")
    message(FATAL_ERROR "${NINJA_FILE} not found")
endif()

set(FOUND "")
foreach(PATTERN
        "SiftGPU"
        "[/\\]LSD[/\\]"
        "glew32|libGLEW"
        "(cholmod|spqr|umfpack|klu|camd|ccolamd|suitesparseconfig)[a-z0-9_-]*[.](lib|a|so)"
        "(gmp|gmpxx|mpfr)[a-z0-9_-]*[.]lib|lib(gmp|gmpxx|mpfr)[.](a|so)"
        "COLMAP_(GPU|LSD|CGAL)_ENABLED"
        "Qt[56](Core|Gui|Widgets|OpenGL)")
    file(STRINGS "${NINJA_FILE}" LINES LIMIT_COUNT 1 REGEX "${PATTERN}")
    if(LINES)
        list(APPEND FOUND "${PATTERN}")
    endif()
endforeach()
if(FOUND)
    message(FATAL_ERROR "COLMAP would be built with parts we may not hand on: ${FOUND}")
endif()

# Free to hand on, but this build is meant to be without it.
file(STRINGS "${NINJA_FILE}" LINES LIMIT_COUNT 1 REGEX "COLMAP_ONNX_ENABLED|onnxruntime[.](lib|so|dll)")
if(LINES)
    message(FATAL_ERROR "COLMAP would be built with ONNX Runtime")
endif()

# And the parts that must be in it.
foreach(PATTERN "COLMAP_CUDA_ENABLED" "COLMAP_CUSIFT_ENABLED" "cublas[.](lib|so)" "metis[.](lib|a)" "cudss[.](lib|so)")
    file(STRINGS "${NINJA_FILE}" LINES LIMIT_COUNT 1 REGEX "${PATTERN}")
    if(NOT LINES)
        message(FATAL_ERROR "COLMAP would be built without ${PATTERN}")
    endif()
endforeach()
message(STATUS "COLMAP link lines are clean")
