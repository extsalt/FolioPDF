# FolioPDF

A native C++20 / Qt 6 / PDFium / SQLite FTS5 / x86-64 AVX2 Assembly desktop PDF library manager and reader built for whole-machine scanning, instant search, low memory footprint, and cross-platform portability.

## Architecture & Performance

- **Whole-Machine Scanner (`src/core/FileScanner.cpp`)**
  - **Windows NTFS MFT Fast-Path:** Uses `FSCTL_ENUM_USN_DATA` / `FSCTL_QUERY_USN_JOURNAL` when permitted to enumerate NTFS volumes directly.
  - **Parallel Crawler Fallback:** Multi-threaded work-stealing `FindFirstFileExW` (`FindExInfoBasic` + `FIND_FIRST_EX_LARGE_FETCH`) on Windows and `opendir`/`lstat` on POSIX.
  - **Hot-Folder Watching:** Monitors `Downloads`, `Documents`, and `Desktop` for newly added PDFs.
- **x86-64 SIMD Assembly Kernels (`src/asm/simd_kernels.asm`)**
  - Runtime `CPUID` + `XGETBV` detection with portable C++ fallbacks.
  - `asm_avx2_ci_contains`: 32-byte/cycle case-insensitive substring matching (`~0.9 ms` across 20,000 paths).
  - `asm_avx2_lowercase_ascii`: 32-byte/cycle branchless ASCII lowercase conversion.
  - `asm_crc32c_hw`: Hardware `crc32` instruction hashing (8 bytes/step) for paths and thumbnail cache keys.
  - `asm_avx2_invert_bgra_page`: 32-byte/cycle RGB inversion preserving alpha for instant Night Page reading mode.
- **Low-Memory Catalog & Search (`src/core/DocumentTypes.hpp`, `src/core/DatabaseStore.cpp`, `src/core/SearchEngine.cpp`)**
  - Compact 72-byte `DocumentEntry` catalog backed by a single contiguous `StringArena` (no per-document heap string allocations).
  - Full-text content and metadata persisted in SQLite WAL + FTS5 (`unicode61 remove_diacritics 2`) with a 16 MB cache cap.
  - Disk-cached cover thumbnails (`48 MB` bounded `QPixmapCache` + async `QImageReader` scaled decoding).
- **Native Tabbed PDF Reader (`src/ui/PdfReaderTab.cpp`, `src/core/PdfEngine.cpp`)**
  - Powered by PDFium (`FPDF_RenderPageBitmap` directly into `QImage::Format_ARGB32`, zero extra pixel copy).
  - Virtualized continuous scroll with an 8-page LRU bitmap cache, outline/TOC tree, page thumbnails, in-document search highlights, drag-box text copy, rotation, Fit Width/Page, Night Page mode, and automatic reading progress persistence.

## Search Operators

- Free text: `neural networks` (matches filename, title, author, tags, folder, and full PDF text via FTS5)
- Exact phrase: `"attention is all"`
- Filters: `folder:downloads`, `author:knuth`, `tag:ml`, `size:>10mb`, `pages:10..50`, `starred`, `unread`

## Keyboard Shortcuts

- `Ctrl+K`: Focus search bar
- `Space`: Quick Peek preview modal (with page flipping & match snippet)
- `Enter`: Open selected PDF in built-in Reader tab
- `Ctrl+F`: Find inside active PDF (or focus library search)
- `Ctrl+1` / `Ctrl+2`: Switch Grid / List view
- `Ctrl+H`: Toggle Minimal Interface (hides all chrome; `Esc` exits)
- `Ctrl+B`: Toggle sidebar
- `Ctrl+I`: Toggle inspector (hidden by default)
- `F5`: Scan entire machine
- `F11`: Toggle fullscreen
- `Ctrl+Shift+T`: Toggle Dark / Classic Light theme
- `Ctrl+O`: Open external PDF

## Building

Requires CMake 3.22+, C++20 compiler (MinGW-w64 / GCC / Clang / MSVC), Qt 6 (`Core`, `Gui`, `Widgets`, `Svg`), and NASM (optional, for x86-64 SIMD kernels).

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=D:\Qt
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

## Acknowledgements

FolioPDF is built with the following open-source libraries and tools:

- **Qt 6** (`6.8.3` — `QtCore`, `QtGui`, `QtWidgets`, `QtSvg`) — Cross-platform native UI framework, model/view virtualization, and SVG icon rendering (The Qt Company Ltd.).
- **PDFium** (`chromium/8193`, `160.0.8193.0`) — High-speed PDF parsing, metadata/bookmark extraction, text search/selection, and page rasterization (The PDFium Authors, BSD-3-Clause / Apache-2.0; prebuilt Windows binaries from [pdfium-binaries](https://github.com/bblanchon/pdfium-binaries), MIT).
  - Bundled PDFium third-party dependencies (`third_party/pdfium/licenses/`): Abseil, AGG23, Dragonbox, fast_float, FreeType, HarfBuzz, Highway, ICU, Little CMS (`lcms`), libjpeg-turbo, OpenJPEG (`libopenjpeg`), libpng, LLVM libc, simdutf, and zlib.
- **SQLite 3** (`3.54.1` amalgamation with **FTS5**) — Embedded transactional metadata catalog and full-text search index (Public Domain).
- **NASM** (`2.16.01`) — Netwide Assembler used to assemble the x86-64 AVX2 / SSE4.2 SIMD kernels (`src/asm/simd_kernels.asm`).
- **MinGW-w64 / GCC** (`13.1.0`), **CMake** (`3.29.2`), **Ninja**, and **Win32 / DWM APIs** (`FindFirstFileExW`, `FSCTL_ENUM_USN_DATA`, `DwmSetWindowAttribute`) — Build toolchain and native Windows filesystem/windowing integration.
- **Design & UX Inspirations:** VLC Media Player (utilitarian layout, flat minimal geometry, and `Ctrl+H` Minimal Interface) and voidtools Everything (instant desktop-wide search).

