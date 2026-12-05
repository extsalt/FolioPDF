#include "core/FileScanner.hpp"
#include "core/SimdKernels.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winioctl.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace folio {

namespace {

inline bool endsWithPdf(std::string_view name) noexcept {
    if (name.size() < 4) return false;
    const size_t n = name.size();
    return name[n - 4] == '.' &&
           (name[n - 3] == 'p' || name[n - 3] == 'P') &&
           (name[n - 2] == 'd' || name[n - 2] == 'D') &&
           (name[n - 1] == 'f' || name[n - 1] == 'F');
}

#ifdef _WIN32

inline bool endsWithPdfW(const wchar_t* name, size_t len) noexcept {
    if (len < 4) return false;
    return name[len - 4] == L'.' &&
           (name[len - 3] == L'p' || name[len - 3] == L'P') &&
           (name[len - 2] == L'd' || name[len - 2] == L'D') &&
           (name[len - 1] == L'f' || name[len - 1] == L'F');
}

std::string wideToUtf8(const wchar_t* wstr, int len = -1) {
    if (!wstr || len == 0) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, wstr, len, nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr, len, out.data(), needed, nullptr, nullptr);
    if (len == -1 && !out.empty() && out.back() == '\0') out.pop_back();
    return out;
}

std::wstring utf8ToWide(const std::string& str) {
    if (str.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, str.data(), static_cast<int>(str.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, str.data(), static_cast<int>(str.size()), out.data(), needed);
    return out;
}

inline int64_t fileTimeToUnixSeconds(FILETIME ft) noexcept {
    ULARGE_INTEGER ull;
    ull.LowPart = ft.dwLowDateTime;
    ull.HighPart = ft.dwHighDateTime;
    constexpr uint64_t EPOCH_DIFF = 116444736000000000ULL;
    if (ull.QuadPart < EPOCH_DIFF) return 0;
    return static_cast<int64_t>((ull.QuadPart - EPOCH_DIFF) / 10000000ULL);
}

bool shouldSkipDirW(const wchar_t* name, size_t len, const std::wstring& fullPath) {
    if (len == 0) return false;
    // Skip hidden system/recycle/cache directories that waste scan time
    if (_wcsicmp(name, L"$Recycle.Bin") == 0 ||
        _wcsicmp(name, L"System Volume Information") == 0 ||
        _wcsicmp(name, L"Recovery") == 0 ||
        _wcsicmp(name, L"WinSxS") == 0 ||
        _wcsicmp(name, L"node_modules") == 0 ||
        _wcsicmp(name, L".git") == 0 ||
        _wcsicmp(name, L".vs") == 0 ||
        _wcsicmp(name, L"__pycache__") == 0 ||
        _wcsicmp(name, L"Installer") == 0 ||
        _wcsicmp(name, L"SoftwareDistribution") == 0 ||
        _wcsicmp(name, L"Package Cache") == 0) {
        return true;
    }
    if (fullPath.find(L"\\Windows\\WinSxS") != std::wstring::npos ||
        fullPath.find(L"\\Windows\\servicing") != std::wstring::npos ||
        fullPath.find(L"\\AppData\\Local\\Temp") != std::wstring::npos) {
        return true;
    }
    return false;
}

/// Fast NTFS Master File Table (USN) enumeration when elevated on an NTFS volume.
bool tryScanNtfsMft(wchar_t driveLetter,
                    bool skipSystemJunk,
                    const std::atomic<bool>& cancelFlag,
                    const FileScanner::BatchCallback& onBatch,
                    std::atomic<uint64_t>& filesVisited,
                    std::atomic<uint64_t>& pdfsFound) {
    wchar_t rootPath[] = {driveLetter, L':', L'\\', L'\0'};
    wchar_t fsName[32] = {};
    if (!GetVolumeInformationW(rootPath, nullptr, 0, nullptr, nullptr, nullptr, fsName, 32)) {
        return false;
    }
    if (_wcsicmp(fsName, L"NTFS") != 0) return false;

    wchar_t volPath[] = {L'\\', L'\\', L'.', L'\\', driveLetter, L':', L'\0'};
    HANDLE hVol = CreateFileW(volPath,
                              GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr,
                              OPEN_EXISTING,
                              0,
                              nullptr);
    if (hVol == INVALID_HANDLE_VALUE) return false;

    USN_JOURNAL_DATA journal{};
    DWORD bytesRet = 0;
    if (!DeviceIoControl(hVol, FSCTL_QUERY_USN_JOURNAL, nullptr, 0,
                         &journal, sizeof(journal), &bytesRet, nullptr)) {
        CloseHandle(hVol);
        return false;
    }

    struct MftDirNode {
        uint64_t parentFrn;
        std::wstring name;
    };
    struct MftPdfCandidate {
        uint64_t parentFrn;
        std::wstring name;
    };

    std::unordered_map<uint64_t, MftDirNode> dirs;
    dirs.reserve(65536);
    std::vector<MftPdfCandidate> pdfs;
    pdfs.reserve(4096);

    MFT_ENUM_DATA med{};
    med.StartFileReferenceNumber = 0;
    med.LowUsn = 0;
    med.HighUsn = journal.NextUsn;

    constexpr DWORD BUF_SIZE = 1024 * 1024; // 1 MB sequential MFT read buffer
    std::vector<uint8_t> buffer(BUF_SIZE);

    while (!cancelFlag.load(std::memory_order_relaxed)) {
        if (!DeviceIoControl(hVol, FSCTL_ENUM_USN_DATA, &med, sizeof(med),
                             buffer.data(), BUF_SIZE, &bytesRet, nullptr)) {
            break;
        }
        if (bytesRet <= sizeof(USN)) break;

        med.StartFileReferenceNumber = *reinterpret_cast<DWORDLONG*>(buffer.data());

        DWORD offset = sizeof(USN);
        while (offset + sizeof(USN_RECORD) <= bytesRet) {
            auto* rec = reinterpret_cast<const USN_RECORD*>(buffer.data() + offset);
            if (rec->RecordLength == 0 || offset + rec->RecordLength > bytesRet) break;
            offset += rec->RecordLength;

            if (rec->MajorVersion != 2) continue;
            const wchar_t* fname = reinterpret_cast<const wchar_t*>(
                reinterpret_cast<const uint8_t*>(rec) + rec->FileNameOffset);
            const size_t flen = rec->FileNameLength / sizeof(wchar_t);
            if (flen == 0) continue;

            filesVisited.fetch_add(1, std::memory_order_relaxed);

            if (rec->FileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                dirs.emplace(rec->FileReferenceNumber,
                             MftDirNode{rec->ParentFileReferenceNumber, std::wstring(fname, flen)});
            } else if (endsWithPdfW(fname, flen)) {
                pdfs.push_back({rec->ParentFileReferenceNumber, std::wstring(fname, flen)});
            }
        }
    }

    CloseHandle(hVol);
    if (cancelFlag.load(std::memory_order_relaxed)) return true;

    // Reconstruct paths & stat only the matching PDFs
    std::vector<DiscoveredFile> batch;
    batch.reserve(256);

    std::wstring pathParts[64];
    for (const auto& cand : pdfs) {
        if (cancelFlag.load(std::memory_order_relaxed)) break;

        int depth = 0;
        uint64_t cur = cand.parentFrn;
        bool skip = false;
        while (depth < 64) {
            auto it = dirs.find(cur);
            if (it == dirs.end()) break;
            if (skipSystemJunk && shouldSkipDirW(it->second.name.c_str(), it->second.name.size(), L"")) {
                skip = true;
                break;
            }
            pathParts[depth++] = it->second.name;
            if (it->second.parentFrn == cur) break;
            cur = it->second.parentFrn;
        }
        if (skip) continue;

        std::wstring fullW;
        fullW.reserve(128);
        fullW.push_back(driveLetter);
        fullW.append(L":\\");
        for (int i = depth - 1; i >= 0; --i) {
            fullW.append(pathParts[i]);
            fullW.push_back(L'\\');
        }
        std::wstring folderW = fullW;
        if (folderW.size() > 3 && folderW.back() == L'\\') folderW.pop_back();
        fullW.append(cand.name);

        if (skipSystemJunk && shouldSkipDirW(L"", 0, fullW)) continue;

        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (!GetFileAttributesExW(fullW.c_str(), GetFileExInfoStandard, &fad)) continue;
        if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;

        DiscoveredFile df;
        df.path = wideToUtf8(fullW.c_str(), static_cast<int>(fullW.size()));
        df.fileName = wideToUtf8(cand.name.c_str(), static_cast<int>(cand.name.size()));
        df.folder = wideToUtf8(folderW.c_str(), static_cast<int>(folderW.size()));
        df.pathHash = simd::hash64(df.path);
        ULARGE_INTEGER sz;
        sz.LowPart = fad.nFileSizeLow;
        sz.HighPart = fad.nFileSizeHigh;
        df.fileSize = sz.QuadPart;
        df.modifiedUtc = fileTimeToUnixSeconds(fad.ftLastWriteTime);

        pdfsFound.fetch_add(1, std::memory_order_relaxed);
        batch.push_back(std::move(df));
        if (batch.size() >= 256) {
            onBatch(std::move(batch));
            batch.clear();
            batch.reserve(256);
        }
    }

    if (!batch.empty()) onBatch(std::move(batch));
    return true;
}

#endif // _WIN32

} // namespace

std::vector<std::string> FileScanner::systemDriveRoots() {
    std::vector<std::string> roots;
#ifdef _WIN32
    wchar_t buf[512] = {};
    DWORD len = GetLogicalDriveStringsW(511, buf);
    const wchar_t* p = buf;
    while (p < buf + len && *p != L'\0') {
        UINT type = GetDriveTypeW(p);
        if (type == DRIVE_FIXED || type == DRIVE_REMOVABLE) {
            roots.push_back(wideToUtf8(p));
        }
        p += wcslen(p) + 1;
    }
#else
    roots.emplace_back("/");
#endif
    return roots;
}

void FileScanner::scan(const ScanOptions& opts,
                       const std::atomic<bool>& cancelFlag,
                       const BatchCallback& onBatch,
                       const ProgressCallback& onProgress) {
    std::vector<std::string> roots = opts.roots.empty() ? systemDriveRoots() : opts.roots;
    if (roots.empty()) return;

    std::atomic<uint64_t> filesVisited{0};
    std::atomic<uint64_t> pdfsFound{0};
    std::vector<std::string> fallbackRoots;

#ifdef _WIN32
    // Try NTFS MFT fast-path for whole-drive roots first
    for (const auto& root : roots) {
        if (cancelFlag.load(std::memory_order_relaxed)) return;
        const bool isDriveRoot = (root.size() == 3 && root[1] == ':' && (root[2] == '\\' || root[2] == '/')) ||
                                 (root.size() == 2 && root[1] == ':');
        if (isDriveRoot) {
            wchar_t driveChar = static_cast<wchar_t>(root[0]);
            if (tryScanNtfsMft(driveChar, opts.skipSystemJunk, cancelFlag, onBatch, filesVisited, pdfsFound)) {
                if (onProgress) {
                    onProgress({filesVisited.load(), pdfsFound.load(), root});
                }
                continue;
            }
        }
        fallbackRoots.push_back(root);
    }
#else
    fallbackRoots = roots;
#endif

    if (fallbackRoots.empty() || cancelFlag.load(std::memory_order_relaxed)) return;

    // Parallel work-stealing directory traversal using FindFirstFileExW (LARGE_FETCH) on Windows
    const int hw = static_cast<int>(std::thread::hardware_concurrency());
    const int numWorkers = opts.workerThreads > 0 ? opts.workerThreads : std::clamp(hw, 2, 12);

#ifdef _WIN32
    std::deque<std::wstring> dirQueue;
    for (auto r : fallbackRoots) {
        while (r.size() > 3 && (r.back() == '\\' || r.back() == '/')) r.pop_back();
        std::replace(r.begin(), r.end(), '/', '\\');
        dirQueue.push_back(utf8ToWide(r));
    }
#else
    std::deque<std::string> dirQueue;
    for (auto r : fallbackRoots) {
        while (r.size() > 1 && r.back() == '/') r.pop_back();
        dirQueue.push_back(std::move(r));
    }
#endif

    std::mutex qMutex;
    std::condition_variable qCv;
    std::atomic<int> activeWorkers{0};
    std::mutex cbMutex;
    auto lastProgressTime = std::chrono::steady_clock::now();

    auto workerFn = [&]() {
        std::vector<DiscoveredFile> localBatch;
        localBatch.reserve(256);

        while (!cancelFlag.load(std::memory_order_relaxed)) {
#ifdef _WIN32
            std::wstring curDir;
#else
            std::string curDir;
#endif
            {
                std::unique_lock lk(qMutex);
                qCv.wait(lk, [&]() {
                    return !dirQueue.empty() || activeWorkers.load() == 0 || cancelFlag.load();
                });
                if (cancelFlag.load() || (dirQueue.empty() && activeWorkers.load() == 0)) {
                    break;
                }
                curDir = std::move(dirQueue.front());
                dirQueue.pop_front();
                activeWorkers.fetch_add(1, std::memory_order_relaxed);
            }

#ifdef _WIN32
            std::wstring folderClean = curDir;
            if (folderClean.size() > 3 && folderClean.back() == L'\\') folderClean.pop_back();
            std::wstring searchPattern = folderClean;
            if (searchPattern.back() != L'\\') searchPattern.push_back(L'\\');
            searchPattern.push_back(L'*');

            // Use long-path prefix when path approaches MAX_PATH
            std::wstring queryPattern = searchPattern;
            if (queryPattern.size() > 240 && queryPattern.rfind(L"\\\\?\\", 0) != 0) {
                queryPattern = L"\\\\?\\" + queryPattern;
            }

            WIN32_FIND_DATAW fd{};
            HANDLE hFind = FindFirstFileExW(
                queryPattern.c_str(),
                FindExInfoBasic, // Skips 8.3 short-name lookup for huge speed boost
                &fd,
                FindExSearchNameMatch,
                nullptr,
                FIND_FIRST_EX_LARGE_FETCH);

            std::vector<std::wstring> subDirs;
            if (hFind != INVALID_HANDLE_VALUE) {
                const std::string folderUtf8 = wideToUtf8(folderClean.c_str(), static_cast<int>(folderClean.size()));
                do {
                    if (cancelFlag.load(std::memory_order_relaxed)) break;
                    const wchar_t* name = fd.cFileName;
                    if (name[0] == L'.' && (name[1] == L'\0' || (name[1] == L'.' && name[2] == L'\0'))) {
                        continue;
                    }
                    const size_t nameLen = wcslen(name);
                    filesVisited.fetch_add(1, std::memory_order_relaxed);

                    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                        // Do not follow reparse points/symlinks to avoid infinite loops
                        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
                        std::wstring childDir = folderClean;
                        if (childDir.back() != L'\\') childDir.push_back(L'\\');
                        childDir.append(name, nameLen);
                        if (opts.skipSystemJunk && shouldSkipDirW(name, nameLen, childDir)) {
                            continue;
                        }
                        subDirs.push_back(std::move(childDir));
                    } else if (endsWithPdfW(name, nameLen)) {
                        DiscoveredFile df;
                        df.fileName = wideToUtf8(name, static_cast<int>(nameLen));
                        df.folder = folderUtf8;
                        df.path = folderUtf8;
                        if (!df.path.empty() && df.path.back() != '\\') df.path.push_back('\\');
                        df.path.append(df.fileName);
                        df.pathHash = simd::hash64(df.path);
                        ULARGE_INTEGER sz;
                        sz.LowPart = fd.nFileSizeLow;
                        sz.HighPart = fd.nFileSizeHigh;
                        df.fileSize = sz.QuadPart;
                        df.modifiedUtc = fileTimeToUnixSeconds(fd.ftLastWriteTime);

                        pdfsFound.fetch_add(1, std::memory_order_relaxed);
                        localBatch.push_back(std::move(df));
                        if (localBatch.size() >= 128) {
                            std::lock_guard cbLk(cbMutex);
                            onBatch(std::move(localBatch));
                            localBatch.clear();
                            localBatch.reserve(256);
                        }
                    }
                } while (FindNextFileW(hFind, &fd));
                FindClose(hFind);
            }
#else
            std::vector<std::string> subDirs;
            if (DIR* d = opendir(curDir.c_str())) {
                struct dirent* ent;
                while ((ent = readdir(d)) != nullptr) {
                    if (cancelFlag.load(std::memory_order_relaxed)) break;
                    const char* name = ent->d_name;
                    if (std::strcmp(name, ".") == 0 || std::strcmp(name, "..") == 0) continue;
                    filesVisited.fetch_add(1, std::memory_order_relaxed);
                    std::string full = curDir + (curDir == "/" ? "" : "/") + name;
                    struct stat st{};
                    if (lstat(full.c_str(), &st) != 0) continue;
                    if (S_ISDIR(st.st_mode)) {
                        if (opts.skipSystemJunk &&
                            (full == "/proc" || full == "/sys" || full == "/dev" || full == "/run" ||
                             std::strcmp(name, ".git") == 0 || std::strcmp(name, "node_modules") == 0)) {
                            continue;
                        }
                        subDirs.push_back(std::move(full));
                    } else if (S_ISREG(st.st_mode) && endsWithPdf(name)) {
                        DiscoveredFile df;
                        df.path = std::move(full);
                        df.fileName = name;
                        df.folder = curDir;
                        df.pathHash = simd::hash64(df.path);
                        df.fileSize = static_cast<uint64_t>(st.st_size);
                        df.modifiedUtc = static_cast<int64_t>(st.st_mtime);
                        pdfsFound.fetch_add(1, std::memory_order_relaxed);
                        localBatch.push_back(std::move(df));
                        if (localBatch.size() >= 128) {
                            std::lock_guard cbLk(cbMutex);
                            onBatch(std::move(localBatch));
                            localBatch.clear();
                            localBatch.reserve(256);
                        }
                    }
                }
                closedir(d);
            }
#endif

            {
                std::lock_guard lk(qMutex);
                for (auto& sd : subDirs) {
                    dirQueue.push_back(std::move(sd));
                }
                activeWorkers.fetch_sub(1, std::memory_order_relaxed);
            }
            qCv.notify_all();

            if (onProgress) {
                auto now = std::chrono::steady_clock::now();
                if (now - lastProgressTime > std::chrono::milliseconds(90)) {
                    std::lock_guard cbLk(cbMutex);
                    if (now - lastProgressTime > std::chrono::milliseconds(90)) {
                        lastProgressTime = now;
#ifdef _WIN32
                        std::string curUtf8 = wideToUtf8(curDir.c_str(), static_cast<int>(curDir.size()));
                        onProgress({filesVisited.load(), pdfsFound.load(), curUtf8});
#else
                        onProgress({filesVisited.load(), pdfsFound.load(), curDir});
#endif
                    }
                }
            }
        }

        if (!localBatch.empty()) {
            std::lock_guard cbLk(cbMutex);
            onBatch(std::move(localBatch));
        }
        qCv.notify_all();
    };

    std::vector<std::thread> threads;
    threads.reserve(static_cast<size_t>(numWorkers));
    for (int i = 0; i < numWorkers; ++i) {
        threads.emplace_back(workerFn);
    }
    for (auto& t : threads) t.join();

    if (onProgress) {
        onProgress({filesVisited.load(), pdfsFound.load(), ""});
    }
}

} // namespace folio
