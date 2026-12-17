#include <infrastructure/database/database.h>
#include <infrastructure/models/model_runtime.h>   // was "models./" (typo)
#include "indexing_service.h"
#include "search_service.h"
#include <lib/workers.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <filesystem>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <knownfolders.h>

namespace fs = std::filesystem;

// C ABI export macro (Dart FFI can only see unmangled C symbols)
#define PF_API extern "C" __declspec(dllexport)


FolderWatcher folderWatcher{};

constexpr uint8 WATCHERBIT = 1 << 0;
constexpr uint8 SEARCHBIT  = 1 << 1;
constexpr uint8 STOPBIT    = 1 << 2;

std::atomic<std::uint8_t> atomicEvents{0};

// ---- shared state between the Dart-facing threads and the worker thread ----
static std::atomic<bool> running{false};
static std::mutex        lifecycleMutex;   // serialises pf_start / pf_stop
static std::thread       worker;

static std::mutex              queryMutex;      // guards pendingQueries
static std::deque<std::string> pendingQueries;

// Called on the worker thread. `json` is malloc'd; ownership passes to the
// receiver, which must release it with pf_free_string().
using ResultsCallback = void (*)(char* json);
static std::atomic<ResultsCallback> resultsCallback{nullptr};


fs::path GetWindowsScreenshotsPath() {
    PWSTR pszPath = nullptr;
    HRESULT hr = SHGetKnownFolderPath(FOLDERID_Screenshots, 0, nullptr, &pszPath);

    std::filesystem::path result;
    if (SUCCEEDED(hr) && pszPath != nullptr) {
        result = pszPath;
    }

    // Always free the memory allocated by SHGetKnownFolderPath
    if (pszPath != nullptr) {
        CoTaskMemFree(pszPath);
    }

    return result;
}

struct FileTimestamps {
    uint32 createdMins = 0;
    uint32 modifiedMins = 0;
};


uint32_t filetimeToMins(const FILETIME& ft) {
    ULARGE_INTEGER ull;
    ull.LowPart = ft.dwLowDateTime;
    ull.HighPart = ft.dwHighDateTime;

    // 1. Convert 100-ns intervals to seconds
    // 2. Subtract seconds between Jan 1, 1601 and Jan 1, 1970
    uint64_t unix_seconds = (ull.QuadPart / 10000000ULL) - 11644473600ULL;

    // 3. Convert seconds to minutes
    return static_cast<uint32_t>(unix_seconds / 60ULL);
}


FileTimestamps getFileTimestamps(const std::filesystem::path& path) {
    WIN32_FILE_ATTRIBUTE_DATA fileInfo;

    // GetFileAttributesExW natively accepts path.c_str() (wchar_t*) on Windows
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fileInfo)) {
        return {
            filetimeToMins(fileInfo.ftCreationTime),
            filetimeToMins(fileInfo.ftLastWriteTime)
        };
    }

    return {0, 0}; // File not found or access denied
}


std::string getFormatFromPath(std::string_view path) {
    size_t pos = path.find_last_of('.');
    if (pos != std::string::npos) {
        return std::string(path.substr(pos + 1));
    }
    return "";
}

ImageInfo getImageInfoFromPath(const std::string& path, Models& models) {
    ImageInfo imageInfo{};
    imageInfo.path = path;
    imageInfo.format = getFormatFromPath(path);

    std::error_code ec;
    imageInfo.fileSize = fs::file_size(path, ec);   // FIX: pass ec, otherwise this throws and ec is never set
    if (ec) { return ImageInfo{}; }

    cv::Mat mat = cv::imread(path, cv::IMREAD_COLOR);
    if (mat.empty()) {
        return ImageInfo{};
    }

    imageInfo.height = mat.rows;
    imageInfo.width = mat.cols;

    FileTimestamps timestamps = getFileTimestamps(path);
    imageInfo.modifiedTime = timestamps.modifiedMins;
    imageInfo.createdTime = timestamps.createdMins;


    std::future<torch::Tensor> imageEmbedding = models.siglip.getEmbedding(mat); // Start, then get later

    imageInfo.text = models.ocr.resultsToText(models.ocr.recognizeText(models.ocr.MatToRpocrImage(mat)).get());
    if (!imageInfo.text.empty()) {
        imageInfo.textEmbedding = models.tensorToBlob(models.siglip.getEmbedding(imageInfo.text).get());
    } else {
        imageInfo.textEmbedding = {0};
    }

    imageInfo.imageEmbedding = models.tensorToBlob(imageEmbedding.get());
    imageInfo.imageHash = models.hash(mat);

    return imageInfo;
}


// ---------------------------------------------------------------------------
// Results -> JSON -> Dart
// ---------------------------------------------------------------------------

static void appendJsonString(std::string& out, const std::string& s) {
    out += '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c < 0x20) {
                    char buf[7];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    out += '"';
}

static std::string buildResultsJson(const std::string& query, const std::vector<ImageInfo>& results) {
    std::string json = "{\"query\":";
    appendJsonString(json, query);
    json += ",\"results\":[";

    bool first = true;
    for (const ImageInfo& r : results) {
        if (!first) json += ',';
        first = false;

        json += "{\"path\":";        appendJsonString(json, r.path);
        json += ",\"format\":";      appendJsonString(json, r.format);
        json += ",\"fileSize\":"     + std::to_string(static_cast<unsigned long long>(r.fileSize));
        json += ",\"width\":"        + std::to_string(r.width);
        json += ",\"height\":"       + std::to_string(r.height);
        json += ",\"createdTime\":"  + std::to_string(r.createdTime);
        json += ",\"modifiedTime\":" + std::to_string(r.modifiedTime);
        json += ",\"text\":";        appendJsonString(json, r.text);
        json += '}';
    }

    json += "]}";
    return json;
}

static std::string buildErrorJson(const std::string& query, const char* what) {
    std::string json = "{\"query\":";
    appendJsonString(json, query);
    json += ",\"error\":";
    appendJsonString(json, what ? what : "unknown error");
    json += ",\"results\":[]}";
    return json;
}

static void deliverResults(const std::string& json) {
    ResultsCallback cb = resultsCallback.load();
    if (!cb) return;                                   // nobody listening

    char* buf = static_cast<char*>(std::malloc(json.size() + 1));
    if (!buf) return;
    std::memcpy(buf, json.c_str(), json.size() + 1);
    cb(buf);                                           // Dart frees it via pf_free_string
}

static void logError(const char* where, const char* what) {
    std::string msg = std::string("[PhotoFinder] ") + where + ": " + (what ? what : "unknown") + "\n";
    OutputDebugStringA(msg.c_str());
    std::fputs(msg.c_str(), stderr);
}


// ---------------------------------------------------------------------------
// Core (internal C++ API)
// ---------------------------------------------------------------------------

void search(const std::string& rawQuery) {
    {
        std::lock_guard<std::mutex> lock(queryMutex);
        pendingQueries.push_back(rawQuery);
    }
    atomicEvents.fetch_or(SEARCHBIT, std::memory_order_release);
    atomicEvents.notify_all();                         // FIX: waiter was never woken before
}


// Body of the worker thread (this was your start()).
static void workerMain() {
    try {
        // Everything thread-affine (SQLite handle, models) is created AND destroyed on this thread.
        DatabaseManager db{};
        db.openDB(R"(C:\Users\thoma\VS-Code Programs\REAL PROJECTS\PhotoFinderBackend\data\images.db)");

        Models models{};

        SearchService searcher{};

        // FIX: removed the second, unused local `FolderWatcher folderwatcher{}`
        // (it shadowed the global by name and did nothing).
        folderWatcher.start();
        folderWatcher.registerAtomicMultiFlag(atomicEvents, WATCHERBIT);

        // Stops the watcher before db/models/searcher are destroyed (reverse declaration order),
        // including when an exception unwinds out of the loop.
        struct WatcherGuard {
            ~WatcherGuard() { try { folderWatcher.stop(); } catch (...) {} }
        } watcherGuard;

        // Cover any event that landed between start() and registerAtomicMultiFlag().
        atomicEvents.fetch_or(WATCHERBIT, std::memory_order_release);

        while (running.load(std::memory_order_acquire)) {
            while (atomicEvents.load(std::memory_order_acquire) == 0) {
                atomicEvents.wait(0, std::memory_order_acquire);
            }
            // FIX: consume the bits. Before, they were never cleared, so the loop spun
            // forever re-processing the same flags.
            const uint8_t current = atomicEvents.exchange(0, std::memory_order_acq_rel);

            if (!running.load(std::memory_order_acquire) || (current & STOPBIT)) break;

            if (current & WATCHERBIT) {
                std::vector<FileEvent> events = folderWatcher.getEvents();
                for (const FileEvent& event : events) {
                    if (!running.load(std::memory_order_acquire)) break;
                    try {
                        switch (event.type) {
                            case FileEventType::Created:
                            case FileEventType::Edited: {
                                ImageInfo info = getImageInfoFromPath(event.path.generic_string(), models);
                                if (!info.path.empty()) {   // empty == unreadable / not an image
                                    db.insert(info);
                                }
                                break;
                            }
                            case FileEventType::Deleted:
                                db.deleteEntry(event.path.generic_string());
                                break;
                        }
                    } catch (const std::exception& e) {
                        logError("file event", e.what());   // one bad file must not kill the worker
                    } catch (...) {
                        logError("file event", "unknown exception");
                    }
                }
            }

            if (current & SEARCHBIT) {
                std::deque<std::string> queries;
                {
                    std::lock_guard<std::mutex> lock(queryMutex);
                    queries.swap(pendingQueries);
                }
                for (const std::string& q : queries) {
                    if (!running.load(std::memory_order_acquire)) break;
                    try {
                        SearchQuery query = searcher.parseStringToQuery(q, models);
                        std::vector<ImageInfo> results = searcher.searchImages(db.select(""), query);
                        deliverResults(buildResultsJson(q, results));
                    } catch (const std::exception& e) {
                        logError("search", e.what());
                        deliverResults(buildErrorJson(q, e.what()));
                    } catch (...) {
                        logError("search", "unknown exception");
                        deliverResults(buildErrorJson(q, "unknown exception"));
                    }
                }
            }

            if (!folderWatcher.isRunning()) break;
        }

        // NOTE: your trailing `while (running) { ... folderWatcher.getEventFlag().wait(true) ... }`
        // loop is gone. It ran only after the loop above had already exited, so it could never
        // do useful work (and `current` in it was unused). Shutdown is now handled by
        // WatcherGuard + pf_stop() joining this thread.
    } catch (const std::exception& e) {
        logError("worker", e.what());       // e.g. DB open / model load failure
    } catch (...) {
        logError("worker", "unknown exception");
    }

    running.store(false, std::memory_order_release);
}


// ---------------------------------------------------------------------------
// Exported C API for Dart FFI
// ---------------------------------------------------------------------------

// Starts the indexer on a background thread and returns immediately.
// Returns 0 = started, 1 = already running, -1 = failed to launch the thread.
// (DB open / model loading happens on the worker; failures there are logged and
//  running becomes false -- poll pf_is_running() if you need to detect that.)
PF_API int pf_start() {
    std::lock_guard<std::mutex> lock(lifecycleMutex);

    if (worker.joinable()) {
        if (running.load()) return 1;
        worker.join();                      // previous worker already exited on its own
    }

    {
        std::lock_guard<std::mutex> qlock(queryMutex);
        pendingQueries.clear();
    }
    atomicEvents.store(0);
    running.store(true);

    try {
        worker = std::thread(workerMain);
    } catch (...) {
        running.store(false);
        return -1;
    }
    return 0;
}

// Queues a search (UTF-8). Results arrive asynchronously through the callback.
// Returns 0 = queued, -1 = not running or null query.
PF_API int pf_search(const char* utf8Query) {
    if (!utf8Query || !running.load()) return -1;
    search(utf8Query);
    return 0;
}

// Stops the worker and blocks until it has fully shut down (watcher stopped, DB closed,
// models freed). Safe to call repeatedly / when not running. Must NOT be called from
// inside the results callback. Call it before unloading the DLL or exiting the process:
// a still-joinable std::thread at exit calls std::terminate.
PF_API void pf_stop() {
    std::lock_guard<std::mutex> lock(lifecycleMutex);
    if (!worker.joinable()) return;

    running.store(false, std::memory_order_release);
    atomicEvents.fetch_or(STOPBIT, std::memory_order_release);
    atomicEvents.notify_all();              // wake the worker if it is parked in wait()
    worker.join();
}

PF_API int pf_is_running() {
    return running.load() ? 1 : 0;
}

// Register (or clear with null) the function that receives search results as JSON.
// Invoked on the worker thread. Clear it / call pf_stop() before freeing the Dart side.
PF_API void pf_set_results_callback(ResultsCallback cb) {
    resultsCallback.store(cb);
}

// Releases a string handed to the callback.
PF_API void pf_free_string(char* s) {
    std::free(s);
}
