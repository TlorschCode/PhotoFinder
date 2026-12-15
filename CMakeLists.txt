cmake_minimum_required(VERSION 3.27)

project(PhotoFinderBackend
    VERSION 0.1.0
    DESCRIPTION "PhotoFinder native backend"
    LANGUAGES C CXX
)

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(GNUInstallDirs)
option(BUILD_TESTING "Build and register tests" ON)

# ---------------------------------------------------------------------------
# Dependency roots. Override with -DPHOTOFINDER_<NAME>_ROOT=<path> when
# building outside this checkout.
# ---------------------------------------------------------------------------
# LibTorch is currently extracted under include/libtorch.
set(PHOTOFINDER_LIBTORCH_ROOT
    "${CMAKE_CURRENT_SOURCE_DIR}/include/libtorch"
    CACHE PATH "Root directory of the LibTorch distribution"
)

set(PHOTOFINDER_RAPIDOCRLITE_ROOT
    "${CMAKE_CURRENT_SOURCE_DIR}/include/rapidocrlite"
    CACHE PATH "Root directory of the RapidOCRLite installation"
)

set(PHOTOFINDER_OPENCV_ROOT
    "${CMAKE_CURRENT_SOURCE_DIR}/include/opencv"
    CACHE PATH "Root directory of the OpenCV installation"
)

set(PHOTOFINDER_XXHASH_ROOT
    "${CMAKE_CURRENT_SOURCE_DIR}/include/xxHash"
    CACHE PATH "Root directory of the OpenCV installation"
)

# ---------------------------------------------------------------------------
# LibTorch
# ---------------------------------------------------------------------------
if(WIN32)
    file(GLOB _photofinder_torch_import_libraries
        LIST_DIRECTORIES false
        "${PHOTOFINDER_LIBTORCH_ROOT}/lib/*.lib"
    )
    file(GLOB _photofinder_torch_runtime_libraries
        LIST_DIRECTORIES false
        "${PHOTOFINDER_LIBTORCH_ROOT}/lib/*.dll"
    )

    if(NOT _photofinder_torch_import_libraries OR
       NOT _photofinder_torch_runtime_libraries)
        message(FATAL_ERROR
            "The LibTorch package at '${PHOTOFINDER_LIBTORCH_ROOT}' is not a "
            "Windows build for MSVC (expected .lib and .dll files in lib/). "
            "This project currently has a Linux package containing .so files. "
            "Replace it with a matching Windows x64 MSVC LibTorch package."
        )
    endif()
endif()

find_package(Torch REQUIRED CONFIG
    PATHS "${PHOTOFINDER_LIBTORCH_ROOT}/share/cmake/Torch"
    NO_DEFAULT_PATH
)

# LibTorch's recommended setup: propagates its ABI flags (e.g.
# -D_GLIBCXX_USE_CXX11_ABI) so our code matches how the library was built.
# Without this, a mismatch shows up as confusing undefined-reference errors
# at link time on Linux.
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${TORCH_CXX_FLAGS}")

find_package(Threads REQUIRED)

# ---------------------------------------------------------------------------
# RapidOCRLite
# ---------------------------------------------------------------------------
find_package(RapidOCRLite REQUIRED CONFIG
    PATHS "${PHOTOFINDER_RAPIDOCRLITE_ROOT}/lib/cmake/RapidOCRLite/"
    NO_DEFAULT_PATH
)

if(MSVC)
    get_target_property(
        _photofinder_rapidocrlite_import_library
        RapidOCRLite::rapidocrlite
        IMPORTED_IMPLIB_RELEASE
    )
    if(NOT _photofinder_rapidocrlite_import_library OR
       _photofinder_rapidocrlite_import_library MATCHES "\\.a$")
        message(FATAL_ERROR
            "The RapidOCRLite package at '${PHOTOFINDER_RAPIDOCRLITE_ROOT}' "
            "does not provide an MSVC-compatible import library "
            "(CMake selected '${_photofinder_rapidocrlite_import_library}'). "
            "Install an MSVC-built RapidOCRLite package containing "
            "rapidocrlite.lib, then reconfigure."
        )
    endif()
endif()

# ---------------------------------------------------------------------------
# OpenCV
# (The root variable above was declared but never used, and the target was
# linked without a find_package, so this was previously only working if
# RapidOCRLite happened to pull OpenCV in transitively.)
# ---------------------------------------------------------------------------
if(MSVC)
    set(OPENCV_MAP_IMPORTED_CONFIG
        "DEBUG=!Release;RELWITHDEBINFO=!Release;MINSIZEREL=!Release"
    )
endif()

find_package(OpenCV REQUIRED COMPONENTS core CONFIG
    PATHS "${PHOTOFINDER_OPENCV_ROOT}"
    PATH_SUFFIXES
        lib/cmake/opencv4/
        x64/vc17/lib
        x64/vc16/lib
        build/include/
        build/
    NO_DEFAULT_PATH
)

# OpenCV's exported target name differs between versions/packagings.
if(TARGET OpenCV::opencv_core)
    set(_photofinder_opencv_target OpenCV::opencv_core)
elseif(TARGET opencv_core)
    set(_photofinder_opencv_target opencv_core)
else()
    message(FATAL_ERROR
        "OpenCV was found at '${OpenCV_DIR}' but provides neither "
        "OpenCV::opencv_core nor opencv_core."
    )
endif()


find_package(xxHash 0.8 CONFIG REQUIRED)

# ---------------------------------------------------------------------------
# SQLite3 (amalgamation)
# ---------------------------------------------------------------------------
set(PHOTOFINDER_SQLITE3_ROOT
    "${CMAKE_CURRENT_SOURCE_DIR}/include/sqlite3"
    CACHE PATH "Root directory of the SQLite3 amalgamation"
)

if(NOT EXISTS "${PHOTOFINDER_SQLITE3_ROOT}/sqlite3.c" OR
   NOT EXISTS "${PHOTOFINDER_SQLITE3_ROOT}/sqlite3.h")
    message(FATAL_ERROR
        "sqlite3.c / sqlite3.h not found in '${PHOTOFINDER_SQLITE3_ROOT}'."
    )
endif()

# Only sqlite3.c is compiled. Do NOT add shell.c (the CLI) or it will bring
# in a second main().
add_library(photofinder_sqlite3 STATIC "${PHOTOFINDER_SQLITE3_ROOT}/sqlite3.c")
target_include_directories(photofinder_sqlite3 PUBLIC "${PHOTOFINDER_SQLITE3_ROOT}")

# The static lib gets linked into a SHARED library, so it must be
# position-independent on Linux/macOS (no effect on MSVC).
set_target_properties(photofinder_sqlite3 PROPERTIES POSITION_INDEPENDENT_CODE ON)

# SQLite is threadsafe by default (needs pthreads) and uses dlopen for
# extension loading (CMAKE_DL_LIBS is empty on Windows, so this is harmless there).
target_link_libraries(photofinder_sqlite3 PUBLIC Threads::Threads ${CMAKE_DL_LIBS})

# ---------------------------------------------------------------------------
# Tokenizers C++
# ---------------------------------------------------------------------------
add_subdirectory(
    "${CMAKE_CURRENT_SOURCE_DIR}/include/tokenizers-cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/tokenizers-cpp"
)

# ---------------------------------------------------------------------------
# Target
# ---------------------------------------------------------------------------
# CONFIGURE_DEPENDS makes CMake re-scan src/ when a file is added or removed.
# For this small project, that convenience is worth the tiny scan cost.
file(GLOB_RECURSE PHOTOFINDER_BACKEND_SOURCES
    CONFIGURE_DEPENDS
    LIST_DIRECTORIES false
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
)

if(NOT PHOTOFINDER_BACKEND_SOURCES)
    message(FATAL_ERROR "No C++ source files were found under src/.")
endif()

# Headers are globbed too so IDEs list them, instead of hard-coding individual
# headers in add_library().
file(GLOB_RECURSE PHOTOFINDER_BACKEND_HEADERS
    CONFIGURE_DEPENDS
    LIST_DIRECTORIES false
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp"
)

add_library(photofinder_backend_objects OBJECT
    ${PHOTOFINDER_BACKEND_SOURCES}
    ${PHOTOFINDER_BACKEND_HEADERS}
)

add_library(photofinder_backend_internal INTERFACE)
target_include_directories(photofinder_backend_internal INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(photofinder_backend_internal INTERFACE
    ${TORCH_LIBRARIES}
    Threads::Threads
    RapidOCRLite::rapidocrlite
    ${_photofinder_opencv_target}
    tokenizers_cpp
    xxHash::xxhash
    photofinder_sqlite3
)

if(WIN32)
    target_link_libraries(photofinder_backend_internal INTERFACE synchronization)
endif()

target_link_libraries(photofinder_backend_objects
    PRIVATE
        photofinder_backend_internal
)

add_library(photofinder_backend SHARED
    $<TARGET_OBJECTS:photofinder_backend_objects>
)

target_include_directories(photofinder_backend
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/api>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/photofinder>"
)

target_link_libraries(photofinder_backend
    PRIVATE
        photofinder_backend_internal
)

# Ship the OCR models next to the built library.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/ocr_model")
    add_custom_command(TARGET photofinder_backend POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/ocr_model"
            "$<TARGET_FILE_DIR:photofinder_backend>/ocr_model"
        VERBATIM
    )
else()
    message(WARNING
        "ocr_model/ not found in '${CMAKE_CURRENT_SOURCE_DIR}'; it will not be "
        "copied next to the backend library."
    )
endif()

set(_photofinder_siglip_model_dir
    "${CMAKE_CURRENT_SOURCE_DIR}/src/infrastructure/models/model_dependencies"
)
if(EXISTS "${_photofinder_siglip_model_dir}")
    add_custom_command(TARGET photofinder_backend POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory
            "$<TARGET_FILE_DIR:photofinder_backend>/model_dependencies"
        VERBATIM
    )
    foreach(_photofinder_model_asset
            siglip2_vision.pt
            siglip2_text.pt
            tokenizer.json)
        set(_photofinder_model_asset_source
            "${_photofinder_siglip_model_dir}/${_photofinder_model_asset}"
        )
        if(EXISTS "${_photofinder_model_asset_source}")
            add_custom_command(TARGET photofinder_backend POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                    "${_photofinder_model_asset_source}"
                    "$<TARGET_FILE_DIR:photofinder_backend>/model_dependencies/${_photofinder_model_asset}"
                VERBATIM
            )
        else()
            message(WARNING
                "SigLIP asset '${_photofinder_model_asset_source}' is missing; "
                "any existing staged copy will be left untouched."
            )
        endif()
    endforeach()
endif()

# ---------------------------------------------------------------------------
# Compiler / linker options
# ---------------------------------------------------------------------------
if(MSVC)
    # /O2 favors runtime speed; it can increase DLL size and compile time versus
    # size-focused /O1. Search latency matters more here, so keep /O2 for Release.
    # Debug keeps CMake's unoptimized defaults for fast iteration and debugging.
    #
    # /Gy puts functions into separate COMDAT sections so the linker can omit
    # unused ones. It adds some object/link work but has no runtime penalty.
    target_compile_options(photofinder_backend_objects PRIVATE
        "$<$<CONFIG:Release>:/O2>"
        "$<$<CONFIG:Release>:/Gy>"
    )

    # /OPT:REF removes unreferenced COMDATs (including unneeded functions);
    # exported API functions remain. It can slightly increase link time, with
    # no runtime penalty. Avoid /OPT:ICF because folding can affect address
    # identity, and avoid /GL/LTCG to keep rebuilds responsive.
    target_link_options(photofinder_backend PRIVATE
        "$<$<CONFIG:Release>:/OPT:REF>"
    )
elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    # -O2 favors runtime speed over maximum size reduction; -Os can reduce size
    # further but may slow image/search processing. Debug remains unoptimized.
    #
    # Function/data sections let the linker discard unreferenced code/data.
    # They slightly increase object/link work but do not slow retained code.
    target_compile_options(photofinder_backend_objects PRIVATE
        "$<$<CONFIG:Release>:-O2>"
        "$<$<CONFIG:Release>:-ffunction-sections>"
        "$<$<CONFIG:Release>:-fdata-sections>"
    )

    if(APPLE)
        target_link_options(photofinder_backend PRIVATE
            "$<$<CONFIG:Release>:-Wl,-dead_strip>"
        )
    else()
        target_link_options(photofinder_backend PRIVATE
            "$<$<CONFIG:Release>:-Wl,--gc-sections>"
        )
    endif()
endif()

# ---------------------------------------------------------------------------
# Windows runtime DLLs
# ---------------------------------------------------------------------------
if(WIN32)
    foreach(_photofinder_runtime_target
            RapidOCRLite::rapidocrlite
            ${_photofinder_opencv_target})
        add_custom_command(TARGET photofinder_backend POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_FILE:${_photofinder_runtime_target}>"
                "$<TARGET_FILE_DIR:photofinder_backend>"
            VERBATIM
        )
    endforeach()

    # LibTorch's DLLs must sit beside the backend DLL for Windows to load it.
    add_custom_command(TARGET photofinder_backend POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            ${_photofinder_torch_runtime_libraries}
            "$<TARGET_FILE_DIR:photofinder_backend>"
        COMMAND_EXPAND_LISTS
        VERBATIM
    )
endif()

# ---------------------------------------------------------------------------
# Install
# ---------------------------------------------------------------------------
install(TARGETS photofinder_backend
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/api/photofinder_api.h")
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/api/photofinder_api.h"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/photofinder"
    )
endif()

if(WIN32)
    install(FILES ${_photofinder_torch_runtime_libraries}
        DESTINATION "${CMAKE_INSTALL_BINDIR}"
    )
endif()

# ---------------------------------------------------------------------------
# MARK: Tests
# ---------------------------------------------------------------------------
if(BUILD_TESTING)
    enable_testing()

    foreach(_photofinder_test_suite unit integration)
        set(_photofinder_test_dir
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/${_photofinder_test_suite}"
        )

        if(EXISTS "${_photofinder_test_dir}/CMakeLists.txt")
            add_subdirectory(
                "${_photofinder_test_dir}"
                "${CMAKE_CURRENT_BINARY_DIR}/tests/${_photofinder_test_suite}"
            )
        else()
            file(GLOB_RECURSE _photofinder_test_sources
                CONFIGURE_DEPENDS
                LIST_DIRECTORIES false
                "${_photofinder_test_dir}/*.cpp"
                "${_photofinder_test_dir}/*.cxx"
            )

            foreach(_photofinder_test_source IN LISTS _photofinder_test_sources)
                file(SIZE
                    "${_photofinder_test_source}"
                    _photofinder_test_source_size
                )
                if(_photofinder_test_source_size EQUAL 0)
                    message(STATUS
                        "Skipping empty test source: ${_photofinder_test_source}"
                    )
                    continue()
                endif()

                get_filename_component(
                    _photofinder_test_name
                    "${_photofinder_test_source}"
                    NAME_WE
                )
                set(_photofinder_test_target
                    "${_photofinder_test_suite}_${_photofinder_test_name}"
                )

                add_executable(
                    "${_photofinder_test_target}"
                    "${_photofinder_test_source}"
                )
                target_link_libraries(
                    "${_photofinder_test_target}"
                    PRIVATE
                        photofinder_backend_objects
                        photofinder_backend_internal
                )
                add_dependencies(
                    "${_photofinder_test_target}"
                    photofinder_backend
                )
                if(_photofinder_test_target STREQUAL "unit_embedding_test")
                    set(_photofinder_embedding_reference
                        "${_photofinder_test_dir}/image_embedding.bin"
                    )
                    if(NOT EXISTS "${_photofinder_embedding_reference}")
                        message(FATAL_ERROR
                            "Embedding test reference is missing: "
                            "'${_photofinder_embedding_reference}'."
                        )
                    endif()
                    add_custom_command(TARGET "${_photofinder_test_target}" POST_BUILD
                        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                            "${_photofinder_embedding_reference}"
                            "$<TARGET_FILE_DIR:${_photofinder_test_target}>/image_embedding.bin"
                        VERBATIM
                    )
                endif()
                add_test(
                    NAME "${_photofinder_test_suite}/${_photofinder_test_name}"
                    COMMAND "${_photofinder_test_target}"
                )
                set_tests_properties(
                    "${_photofinder_test_suite}/${_photofinder_test_name}"
                    PROPERTIES
                        WORKING_DIRECTORY "$<TARGET_FILE_DIR:photofinder_backend>"
                )
            endforeach()
        endif()
    endforeach()

    set(_photofinder_text_image_test_source
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/textimagetest.cpp"
    )
    if(EXISTS "${_photofinder_text_image_test_source}")
        add_executable(
            textimagetest
            "${_photofinder_text_image_test_source}"
        )
        target_link_libraries(
            textimagetest
            PRIVATE
                photofinder_backend_objects
                photofinder_backend_internal
        )
        add_dependencies(textimagetest photofinder_backend)
        add_test(
            NAME "integration/textimagetest"
            COMMAND textimagetest
        )
        set_tests_properties(
            "integration/textimagetest"
            PROPERTIES
                WORKING_DIRECTORY "$<TARGET_FILE_DIR:photofinder_backend>"
        )
    endif()
endif()