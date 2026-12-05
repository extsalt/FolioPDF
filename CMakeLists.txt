cmake_minimum_required(VERSION 3.22)
project(FolioPDF VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# ----------------------------------------------------------------------------
# Dependencies: Qt6, SQLite3 (FTS5), PDFium, NASM x86-64 SIMD
# ----------------------------------------------------------------------------
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Svg Test)

# SQLite3 amalgamation with FTS5 enabled
add_library(sqlite3_static STATIC
    third_party/sqlite/sqlite3.c
)
target_include_directories(sqlite3_static PUBLIC third_party/sqlite)
target_compile_definitions(sqlite3_static PRIVATE
    SQLITE_ENABLE_FTS5
    SQLITE_THREADSAFE=1
    SQLITE_DEFAULT_MEMSTATUS=0
    SQLITE_OMIT_DEPRECATED
)
if (NOT MSVC)
    target_compile_options(sqlite3_static PRIVATE -O3 -w)
endif()

# PDFium prebuilt C API
set(PDFIUM_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/pdfium")
set(PDFIUM_INCLUDE_DIR "${PDFIUM_ROOT}/include")
if (WIN32)
    set(PDFIUM_DLL "${PDFIUM_ROOT}/bin/pdfium.dll")
    set(PDFIUM_LIB "${PDFIUM_ROOT}/lib/pdfium.dll.lib")
    if (MINGW)
        # MinGW ld links directly against the PE DLL export table cleanly
        set(PDFIUM_LINK_TARGET "${PDFIUM_DLL}")
    else()
        set(PDFIUM_LINK_TARGET "${PDFIUM_LIB}")
    endif()
else()
    find_library(PDFIUM_LINK_TARGET NAMES pdfium PATHS "${PDFIUM_ROOT}/lib" REQUIRED)
endif()

# Optional x86-64 NASM SIMD Assembly Kernels
set(FOLIO_CORE_ASM_OBJ "")
find_program(NASM_EXECUTABLE nasm)
if (NASM_EXECUTABLE AND (CMAKE_SYSTEM_PROCESSOR MATCHES "AMD64|x86_64|x64"))
    set(ASM_SRC "${CMAKE_CURRENT_SOURCE_DIR}/src/asm/simd_kernels.asm")
    if (WIN32)
        set(ASM_OBJ "${CMAKE_CURRENT_BINARY_DIR}/simd_kernels.obj")
        set(ASM_FMT "-f" "win64" "-DWIN64")
    else()
        set(ASM_OBJ "${CMAKE_CURRENT_BINARY_DIR}/simd_kernels.o")
        set(ASM_FMT "-f" "elf64")
    endif()
    add_custom_command(
        OUTPUT "${ASM_OBJ}"
        COMMAND "${NASM_EXECUTABLE}" ${ASM_FMT} "${ASM_SRC}" -o "${ASM_OBJ}"
        DEPENDS "${ASM_SRC}"
        COMMENT "Assembling x86-64 AVX2/SSE4.2 SIMD kernels with NASM"
        VERBATIM
    )
    set(FOLIO_CORE_ASM_OBJ "${ASM_OBJ}")
    set(FOLIO_HAS_ASM 1)
else()
    set(FOLIO_HAS_ASM 0)
endif()

# ----------------------------------------------------------------------------
# Core Library (Engine, Scanner, Indexer, Search, Assembly)
# ----------------------------------------------------------------------------
add_library(folio_core STATIC
    src/core/SimdKernels.cpp
    src/core/QueryParser.cpp
    src/core/DatabaseStore.cpp
    src/core/FileScanner.cpp
    src/core/PdfEngine.cpp
    src/core/SearchEngine.cpp
    src/core/LibraryController.cpp
    ${FOLIO_CORE_ASM_OBJ}
)
target_include_directories(folio_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${PDFIUM_INCLUDE_DIR}"
)
target_link_libraries(folio_core PUBLIC
    Qt6::Core
    Qt6::Gui
    sqlite3_static
    "${PDFIUM_LINK_TARGET}"
)
if (FOLIO_HAS_ASM)
    target_compile_definitions(folio_core PUBLIC FOLIO_HAS_X86_ASM=1)
endif()
if (NOT MSVC)
    target_compile_options(folio_core PRIVATE -O3 -Wall -Wextra -Wno-unused-parameter)
endif()

# ----------------------------------------------------------------------------
# UI Library & Desktop Application (FolioPDF)
# ----------------------------------------------------------------------------
add_library(folio_ui STATIC
    src/ui/Icons.cpp
    src/ui/Theme.cpp
    src/ui/LibraryModel.cpp
    src/ui/PdfCardDelegate.cpp
    src/ui/QuickPeekDialog.cpp
    src/ui/PdfReaderTab.cpp
    src/ui/MainWindow.cpp
)
target_link_libraries(folio_ui PUBLIC
    folio_core
    Qt6::Widgets
    Qt6::Svg
)
if (NOT MSVC)
    target_compile_options(folio_ui PRIVATE -O3 -Wall -Wextra -Wno-unused-parameter)
endif()

add_executable(FolioPDF WIN32
    src/main.cpp
    $<$<PLATFORM_ID:Windows>:src/app.rc>
)
target_link_libraries(FolioPDF PRIVATE
    folio_ui
)
if (NOT MSVC)
    target_compile_options(FolioPDF PRIVATE -O3 -Wall -Wextra -Wno-unused-parameter)
endif()

if (WIN32)
    add_custom_command(TARGET FolioPDF POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PDFIUM_DLL}" "$<TARGET_FILE_DIR:FolioPDF>/pdfium.dll"
        COMMENT "Copying pdfium.dll next to FolioPDF.exe"
    )
endif()

# ----------------------------------------------------------------------------
# Automated Tests & Benchmarks
# ----------------------------------------------------------------------------
enable_testing()
add_executable(folio_tests
    tests/test_core.cpp
)
target_link_libraries(folio_tests PRIVATE
    folio_ui
    Qt6::Test
)
if (WIN32)
    add_custom_command(TARGET folio_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PDFIUM_DLL}" "$<TARGET_FILE_DIR:folio_tests>/pdfium.dll"
    )
endif()
add_test(NAME folio_core_tests COMMAND folio_tests)

add_executable(folio_bench
    tests/bench_profile.cpp
)
target_link_libraries(folio_bench PRIVATE
    folio_core
    Qt6::Widgets
)
if (WIN32)
    add_custom_command(TARGET folio_bench POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PDFIUM_DLL}" "$<TARGET_FILE_DIR:folio_bench>/pdfium.dll"
    )
endif()
