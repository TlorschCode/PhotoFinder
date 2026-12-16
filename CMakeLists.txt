cmake_minimum_required(VERSION 3.27)



project(PhotoFinderBackend
    VERSION 0.1.0
    DESCRIPTION "PhotoFinder native backend"
    LANGUAGES C CXX
)

include(FetchContent)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---------------------------------------------------------------------------
# Dependency paths
# ---------------------------------------------------------------------------
foreach(_var BUILD_SHARED_LIBS BUILD_STATIC_LIBS BUILD_TEST_APP EFSW_INSTALL)
    if(DEFINED ${_var})
        set(_saved_${_var} "${${_var}}")
    endif()
endforeach()

set(BUILD_SHARED_LIBS OFF)
set(BUILD_STATIC_LIBS ON)
set(BUILD_TEST_APP OFF)
set(EFSW_INSTALL OFF)

FetchContent_Declare(
    efsw
    GIT_REPOSITORY https://github.com/SpartanJ/efsw
    GIT_TAG        1.7.5
    GIT_SHALLOW    TRUE
)

FetchContent_MakeAvailable(efsw)

# Restore previous normal variables, or unset so cache/defaults apply again
foreach(_var BUILD_SHARED_LIBS BUILD_STATIC_LIBS BUILD_TEST_APP EFSW_INSTALL)
    if(DEFINED _saved_${_var})
        set(${_var} "${_saved_${_var}}")
        unset(_saved_${_var})
    else()
        unset(${_var})
    endif()
endforeach()

set(PHOTOFINDER_LIBTORCH_ROOT
    "${CMAKE_CURRENT_SOURCE_DIR}/include/libtorch"
)

set(PHOTOFINDER_RAPIDOCRLITE_ROOT
    "${CMAKE_CURRENT_SOURCE_DIR}/include/rapidocrlite"
)

set(PHOTOFINDER_OPENCV_ROOT
    "${CMAKE_CURRENT_SOURCE_DIR}/include/opencv"
)

set(PHOTOFINDER_XXHASH_ROOT
    "${CMAKE_CURRENT_SOURCE_DIR}/include/xxHash"
)

set(PHOTOFINDER_SQLITE3_ROOT
    "${CMAKE_CURRENT_SOURCE_DIR}/include/sqlite3"
)

# ---------------------------------------------------------------------------
# LibTorch
# ---------------------------------------------------------------------------

file(GLOB TORCH_RUNTIME_LIBRARIES
    "${PHOTOFINDER_LIBTORCH_ROOT}/lib/*.dll"
)

if(NOT TORCH_RUNTIME_LIBRARIES)
    message(FATAL_ERROR "LibTorch DLLs not found. Check your LibTorch installation.")
endif()

find_package(Torch REQUIRED CONFIG
    PATHS "${PHOTOFINDER_LIBTORCH_ROOT}/share/cmake/Torch"
    NO_DEFAULT_PATH
)

set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${TORCH_CXX_FLAGS}")

# ---------------------------------------------------------------------------
# RapidOCRLite
# ---------------------------------------------------------------------------

find_package(RapidOCRLite REQUIRED CONFIG
    PATHS "${PHOTOFINDER_RAPIDOCRLITE_ROOT}/lib/cmake/RapidOCRLite"
    NO_DEFAULT_PATH
)

# ---------------------------------------------------------------------------
# OpenCV
# ---------------------------------------------------------------------------

find_package(OpenCV REQUIRED COMPONENTS core CONFIG
    PATHS "${PHOTOFINDER_OPENCV_ROOT}"
    PATH_SUFFIXES
        build
        build/x64/vc17/lib
        build/x64/vc16/lib
        x64/vc17/lib
        x64/vc16/lib
        lib/cmake/opencv4
    NO_DEFAULT_PATH
)

if(TARGET OpenCV::opencv_core)
    set(OPENCV_TARGET OpenCV::opencv_core)
elseif(TARGET opencv_core)
    set(OPENCV_TARGET opencv_core)
else()
    message(FATAL_ERROR "OpenCV core target not found.")
endif()

# ---------------------------------------------------------------------------
# xxHash
# ---------------------------------------------------------------------------

if(NOT EXISTS "${PHOTOFINDER_XXHASH_ROOT}/xxhash.c")
    message(FATAL_ERROR "xxhash.c not found.")
endif()

add_library(photofinder_xxhash STATIC
    "${PHOTOFINDER_XXHASH_ROOT}/xxhash.c"
)

target_include_directories(photofinder_xxhash PUBLIC
    "${PHOTOFINDER_XXHASH_ROOT}"
)

add_library(xxHash::xxhash ALIAS photofinder_xxhash)

# ---------------------------------------------------------------------------
# SQLite3
# ---------------------------------------------------------------------------

if(NOT EXISTS "${PHOTOFINDER_SQLITE3_ROOT}/sqlite3.c")
    message(FATAL_ERROR "sqlite3.c not found.")
endif()

add_library(photofinder_sqlite3 STATIC
    "${PHOTOFINDER_SQLITE3_ROOT}/sqlite3.c"
)

target_include_directories(photofinder_sqlite3 PUBLIC
    "${PHOTOFINDER_SQLITE3_ROOT}"
)

# ---------------------------------------------------------------------------
# Tokenizers C++
# ---------------------------------------------------------------------------

add_subdirectory(
    "${CMAKE_CURRENT_SOURCE_DIR}/include/tokenizers-cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/tokenizers-cpp"
)

# ---------------------------------------------------------------------------
# Backend sources
# ---------------------------------------------------------------------------

file(GLOB_RECURSE PHOTOFINDER_BACKEND_SOURCES
    CONFIGURE_DEPENDS
    LIST_DIRECTORIES false
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
)

file(GLOB_RECURSE PHOTOFINDER_BACKEND_HEADERS
    CONFIGURE_DEPENDS
    LIST_DIRECTORIES false
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp"
)

if(NOT PHOTOFINDER_BACKEND_SOURCES)
    message(FATAL_ERROR "No C++ source files found under src/.")
endif()

# ---------------------------------------------------------------------------
# Internal dependencies
# ---------------------------------------------------------------------------

add_library(photofinder_backend_internal INTERFACE)

target_include_directories(photofinder_backend_internal INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(photofinder_backend_internal INTERFACE
    ${TORCH_LIBRARIES}
    RapidOCRLite::rapidocrlite
    ${OPENCV_TARGET}
    tokenizers_cpp
    xxHash::xxhash
    photofinder_sqlite3
    synchronization
)

# ---------------------------------------------------------------------------
# Backend objects
# ---------------------------------------------------------------------------

add_library(photofinder_backend_objects OBJECT
    ${PHOTOFINDER_BACKEND_SOURCES}
    ${PHOTOFINDER_BACKEND_HEADERS}
)

target_link_libraries(photofinder_backend_objects PRIVATE
    photofinder_backend_internal
)

# ---------------------------------------------------------------------------
# Backend DLL
# ---------------------------------------------------------------------------

add_library(photofinder_backend SHARED
    $<TARGET_OBJECTS:photofinder_backend_objects>
)

target_include_directories(photofinder_backend PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/api"
)

target_link_libraries(photofinder_backend PRIVATE
    photofinder_backend_internal
    efsw-static
)

# ---------------------------------------------------------------------------
# Runtime assets
# ---------------------------------------------------------------------------

# OCR models
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/ocr_model")
    add_custom_command(TARGET photofinder_backend POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/ocr_model"
            "$<TARGET_FILE_DIR:photofinder_backend>/ocr_model"
        VERBATIM
    )
endif()

# SigLIP models and tokenizer
set(SIGLIP_MODEL_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/src/infrastructure/models/model_dependencies"
)

foreach(MODEL_ASSET
    siglip2_vision.pt
    siglip2_text.pt
    tokenizer.json
)
    set(MODEL_SOURCE "${SIGLIP_MODEL_DIR}/${MODEL_ASSET}")

    if(EXISTS "${MODEL_SOURCE}")
        add_custom_command(TARGET photofinder_backend POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E make_directory
                "$<TARGET_FILE_DIR:photofinder_backend>/model_dependencies"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${MODEL_SOURCE}"
                "$<TARGET_FILE_DIR:photofinder_backend>/model_dependencies/${MODEL_ASSET}"
            VERBATIM
        )
    endif()
endforeach()

# ---------------------------------------------------------------------------
# Compiler / linker optimizations
# ---------------------------------------------------------------------------

target_compile_options(photofinder_backend_objects PRIVATE
    "$<$<CONFIG:Release>:/O2>"
    "$<$<CONFIG:Release>:/Gy>"
)

target_link_options(photofinder_backend PRIVATE
    "$<$<CONFIG:Release>:/OPT:REF>"
)

# ---------------------------------------------------------------------------
# Runtime DLLs
# ---------------------------------------------------------------------------

foreach(RUNTIME_TARGET
    RapidOCRLite::rapidocrlite
    ${OPENCV_TARGET}
)
    add_custom_command(TARGET photofinder_backend POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_FILE:${RUNTIME_TARGET}>"
            "$<TARGET_FILE_DIR:photofinder_backend>"
        VERBATIM
    )
endforeach()

# LibTorch runtime DLLs
add_custom_command(TARGET photofinder_backend POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        ${TORCH_RUNTIME_LIBRARIES}
        "$<TARGET_FILE_DIR:photofinder_backend>"
    COMMAND_EXPAND_LISTS
    VERBATIM
)
