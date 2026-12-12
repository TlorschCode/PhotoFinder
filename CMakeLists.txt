cmake_minimum_required(VERSION 3.27)


project(PhotoFinderBackend
    VERSION 0.1.0
    DESCRIPTION "PhotoFinder native backend"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# LibTorch is currently extracted under include/libtorch. This can be overridden
# with -DPHOTOFINDER_LIBTORCH_ROOT=<path> when building outside this checkout.
set(PHOTOFINDER_LIBTORCH_ROOT
    "${CMAKE_CURRENT_SOURCE_DIR}/include/libtorch"
    CACHE PATH "Root directory of the LibTorch distribution"
)

set(PHOTOFINDER_RAPIDOCRLITE_ROOT
    "${CMAKE_CURRENT_SOURCE_DIR}/include/rapidocrlite"
    CACHE PATH "Root directory of the RapidOCRLite installation"
)

set(_photofinder_torch_config
    "${PHOTOFINDER_LIBTORCH_ROOT}/share/cmake/Torch/TorchConfig.cmake"
)
if(NOT EXISTS "${_photofinder_torch_config}")
    message(FATAL_ERROR
        "TorchConfig.cmake was not found under '${PHOTOFINDER_LIBTORCH_ROOT}'. "
        "Set PHOTOFINDER_LIBTORCH_ROOT to the extracted LibTorch directory."
    )
endif()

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
find_package(Threads REQUIRED)

find_package(RapidOCRLite REQUIRED CONFIG
    PATHS "${PHOTOFINDER_RAPIDOCRLITE_ROOT}/lib/cmake/RapidOCRLite/"
    NO_DEFAULT_PATH
)


# CONFIGURE_DEPENDS makes CMake re-scan src/ when a .cpp file is added or
# removed. For this small project, that convenience is worth the tiny scan cost.
file(GLOB_RECURSE PHOTOFINDER_BACKEND_SOURCES
    CONFIGURE_DEPENDS
    LIST_DIRECTORIES false
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
)

if(NOT PHOTOFINDER_BACKEND_SOURCES)
    message(FATAL_ERROR "No C++ source files were found under src/.")
endif()

add_library(photofinder_backend SHARED ${PHOTOFINDER_BACKEND_SOURCES}
    src/lib/pauseable_worker.h
    src/infrastructure/models/ocr_model.h
    src/infrastructure/models/siglip_model.h)

target_include_directories(photofinder_backend
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/api>"
        "$<INSTALL_INTERFACE:include/photofinder>"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(photofinder_backend
    PRIVATE
        ${TORCH_LIBRARIES}
        Threads::Threads
        RapidOCRLite::rapidocrlite
)

add_custom_command(TARGET photofinder_backend POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
    "${CMAKE_SOURCE_DIR}/ocr_model"
    "$<PATH:GET_PARENT_PATH,$<TARGET_FILE:photofinder_backend>>/ocr_model"
)

if(MSVC)
    # /O2 favors runtime speed; it can increase DLL size and compile time versus
    # size-focused /O1. Search latency matters more here, so keep /O2 for Release.
    # Debug keeps CMake's unoptimized defaults for fast iteration and debugging.
    target_compile_options(photofinder_backend PRIVATE
        "$<$<CONFIG:Release>:/O2>"
    )

    # /Gy puts functions into separate COMDAT sections so the linker can omit
    # unused ones. It adds some object/link work but has no runtime penalty.
    target_compile_options(photofinder_backend PRIVATE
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
    target_compile_options(photofinder_backend PRIVATE
        "$<$<CONFIG:Release>:-O2>"
    )

    # Function/data sections let the linker discard unreferenced code/data.
    # They slightly increase object/link work but do not slow retained code.
    target_compile_options(photofinder_backend PRIVATE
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

include(GNUInstallDirs)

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
    # LibTorch's DLLs must sit beside the backend DLL for Windows to load it.
    add_custom_command(TARGET photofinder_backend POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            ${_photofinder_torch_runtime_libraries}
            "$<PATH:GET_PARENT_PATH,$<TARGET_FILE:photofinder_backend>>"
        COMMAND_EXPAND_LISTS
        VERBATIM
    )

    install(FILES ${_photofinder_torch_runtime_libraries}
        DESTINATION "${CMAKE_INSTALL_BINDIR}"
    )
endif()
