#pragma once

#include "core/DatabaseStore.hpp"

#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace folio {

struct ScanProgress {
    uint64_t filesVisited = 0;
    uint64_t pdfsFound    = 0;
    std::string currentFolder;
};

struct ScanOptions {
    std::vector<std::string> roots;       // Empty => scan all local drives
    bool skipSystemJunk = true;           // Skip WinSxS, $Recycle.Bin, .git, node_modules, etc.
    int  workerThreads  = 0;              // 0 => auto (hardware_concurrency)
};

class FileScanner {
public:
    using BatchCallback    = std::function<void(std::vector<DiscoveredFile>&&)>;
    using ProgressCallback = std::function<void(const ScanProgress&)>;

    /// Returns default local drive roots (e.g. "C:\\", "D:\\" on Windows; "/" on POSIX).
    static std::vector<std::string> systemDriveRoots();

    /// Scans the machine (NTFS MFT fast-path when permitted, parallel FindFirstFileExW otherwise).
    /// Blocks until completion or `cancelFlag` becomes true.
    void scan(const ScanOptions& opts,
              const std::atomic<bool>& cancelFlag,
              const BatchCallback& onBatch,
              const ProgressCallback& onProgress);
};

} // namespace folio
