#include "indexing_service.h"

#include <efsw/efsw.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <cstdint>
#include <cwctype>
#include <deque>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_set>
#include <utility>

namespace {

// The image extensions supported by the original Python watcher.
bool isImagePath(const std::filesystem::path& path) {
    static const std::unordered_set<std::string> extensions{
        ".jpg", ".jpeg", ".jpe", ".png", ".webp", ".gif", ".bmp",
        ".avif", ".heic", ".heif", ".jxl"
    };

    // All supported extensions are ASCII, so they can be compared without
    // converting the native (UTF-16 on Windows) string to another encoding.
    std::string extension;
    const std::filesystem::path nativeExtension = path.extension();
    for (const auto ch : nativeExtension.native()) {
        const auto code = static_cast<std::uint32_t>(ch);
        if (code > 127) {
            return false;
        }
        extension.push_back(static_cast<char>(std::tolower(static_cast<int>(code))));
    }
    return extensions.count(extension) != 0;
}

// efsw's API uses UTF-8 std::strings on every platform, while a std::string
// given to (or taken from) std::filesystem::path on Windows uses the ANSI code
// page. These two conversions are only needed at that boundary.
std::filesystem::path fromUtf8(const std::string& value) {
    return std::u8string(value.begin(), value.end());
}

std::string toUtf8(const std::filesystem::path& value) {
    const std::u8string utf8 = value.u8string();
    return {utf8.begin(), utf8.end()};
}

using PathKey = std::filesystem::path::string_type;

PathKey pathKey(const std::filesystem::path& path) {
    PathKey key = path.lexically_normal().native();

#ifdef _WIN32
    // Windows paths are normally case-insensitive. Keep the original path in
    // the event itself; only the lookup key is folded.
    std::transform(key.begin(), key.end(), key.begin(),
        [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
#endif

    return key;
}

std::filesystem::path normalizeFolderPath(const std::filesystem::path& path) {
    std::error_code ec;
    std::filesystem::path result = std::filesystem::absolute(path, ec);
    if (ec) {
        result = path;
    }
    result = result.lexically_normal();

    // Make "photos" and "photos/" the same folder, without stripping "C:\".
    if (!result.has_filename() && result.has_relative_path()) {
        result = result.parent_path();
    }
    return result;
}

// True only if we can positively say nothing exists at this path. Other
// failures (access denied, a sharing violation, etc.) are not proof of deletion.
bool isMissing(const std::filesystem::path& path) {
    std::error_code ec;
    return std::filesystem::symlink_status(path, ec).type() ==
           std::filesystem::file_type::not_found;
}

bool isReadable(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return file.good();
}

} // namespace

class FolderWatcher::Impl final {
public:
    explicit Impl(std::vector<Path> paths, Options opts)
        : options(std::move(opts)) {
        validateOptions();
        for (const auto& path : paths) {
            if (!path.empty()) {
                insertRoot(normalizeFolderPath(path));
            }
        }
    }

    ~Impl() {
        stop();
    }

    void start() {
        std::lock_guard<std::mutex> lifecycleLock(lifecycleMutex);

        if (running.load(std::memory_order_acquire)) {
            throw std::logic_error("FolderWatcher is already running.");
        }

        std::vector<Path> validPaths;
        validPaths.reserve(roots.size());

        for (const auto& root : roots) {
            std::error_code ec;
            if (std::filesystem::is_directory(root.path, ec) && !ec) {
                validPaths.push_back(root.path);
            } else {
                std::cerr << "FolderWatcher: skipping missing/inaccessible folder: "
                          << toUtf8(root.path) << '\n';
            }
        }

        // Starting with no folders is fine (they can be added later), but if
        // folders were given and none of them work, that's an error.
        if (!roots.empty() && validPaths.empty()) {
            throw std::runtime_error(
                "None of the FolderWatcher directories exist or are accessible.");
        }

        {
            std::lock_guard<std::mutex> workLock(workMutex);
            stopRequested = false;
            workQueue.clear();
        }

        listener = std::make_unique<Listener>(*this);

        try {
            fileWatcher = std::make_unique<efsw::FileWatcher>();

            {
                // With processExistingFiles, what we knew before a stop() is
                // kept, so the initial scan reports what changed in between.
                // Without it, everything present right now is the baseline.
                std::lock_guard<std::mutex> rootsLock(rootsMutex);
                if (!options.processExistingFiles) {
                    knownFiles.clear();
                }
            }

            for (const auto& folder : validPaths) {
                if (!options.processExistingFiles) {
                    recordExistingFiles(folder, false);
                }
                findRoot(folder)->watchId = addNativeWatch(folder);
            }

            // Start consuming queued work before enabling filesystem callbacks.
            worker = std::thread([this] { workerLoop(); });
            running.store(true, std::memory_order_release);

            // efsw starts its native watcher thread and returns immediately.
            fileWatcher->watch();

            // Scan only after watching has begun, so nothing can slip between
            // the two. For baselined folders this only reports differences.
            for (const auto& folder : validPaths) {
                enqueue({WorkType::Rescan, folder});
            }
        } catch (...) {
            // Stop the efsw notification thread before destroying its listener.
            fileWatcher.reset();
            listener.reset();
            clearWatchIds();

            {
                std::lock_guard<std::mutex> workLock(workMutex);
                stopRequested = true;
                workQueue.clear();
            }
            workCondition.notify_all();

            if (worker.joinable()) {
                worker.join();
            }

            running.store(false, std::memory_order_release);
            signalMultiFlag();
            throw;
        }
    }

    void stop() noexcept {
        std::lock_guard<std::mutex> lifecycleLock(lifecycleMutex);

        // Destroying FileWatcher stops its native notification thread. Keep
        // Listener alive until that destruction has finished.
        fileWatcher.reset();
        listener.reset();
        clearWatchIds();

        {
            std::lock_guard<std::mutex> workLock(workMutex);
            stopRequested = true;
            workQueue.clear();
        }
        workCondition.notify_all();

        if (worker.joinable()) {
            try {
                worker.join();
            } catch (const std::exception& e) {
                std::cerr << "FolderWatcher: error joining worker thread: "
                          << e.what() << '\n';
            } catch (...) {
                std::cerr << "FolderWatcher: unknown error joining worker thread.\n";
            }
        }

        running.store(false, std::memory_order_release);

        // Signal last: the worker has finished publishing, and a caller woken
        // by this will see isRunning() == false.
        signalMultiFlag();
    }

    void registerAtomicMultiFlag(std::atomic<std::uint8_t>& flag, std::uint8_t mask) {
        if (mask == 0) {
            throw std::invalid_argument(
                "FolderWatcher: registerAtomicMultiFlag mask cannot be zero.");
        }

        std::lock_guard<std::mutex> outputLock(outputMutex);
        multiFlag = &flag;
        multiFlagMask = mask;

        // Don't make the caller wait for events that are already queued.
        if (!outputQueue.empty()) {
            signalMultiFlagLocked();
        }
    }

    bool addFolder(const Path& path) {
        if (path.empty()) {
            throw std::invalid_argument("FolderWatcher: folder path cannot be empty.");
        }

        std::lock_guard<std::mutex> lifecycleLock(lifecycleMutex);
        const Path folder = normalizeFolderPath(path);
        const bool isRunningNow = running.load(std::memory_order_acquire);

        auto root = findRoot(folder);
        const bool alreadyListed = root != roots.end();
        if (alreadyListed && (!isRunningNow || root->watchId)) {
            return false;
        }

        std::error_code ec;
        if (!std::filesystem::is_directory(folder, ec) || ec) {
            throw std::runtime_error("FolderWatcher: '" + toUtf8(folder) +
                                     "' does not exist or is not an accessible directory.");
        }

        if (isRunningNow && !options.processExistingFiles) {
            // Must happen before the folder is listed and watched. Files that
            // another folder already covers are that folder's business.
            recordExistingFiles(folder, !alreadyListed);
        }

        // The folder must be in the list before efsw can report events for it,
        // or the worker would discard them.
        if (!alreadyListed) {
            insertRoot(folder);
            root = findRoot(folder);
        }

        if (isRunningNow) {
            try {
                root->watchId = addNativeWatch(folder);
            } catch (...) {
                if (!alreadyListed) {
                    eraseRoot(root);
                }
                throw;
            }
            enqueue({WorkType::Rescan, folder});
        }

        return true;
    }

    bool removeFolder(const Path& path) {
        if (path.empty()) {
            return false;
        }

        std::lock_guard<std::mutex> lifecycleLock(lifecycleMutex);
        const auto root = findRoot(normalizeFolderPath(path));
        if (root == roots.end()) {
            return false;
        }

        const std::optional<efsw::WatchID> watchId = root->watchId;
        eraseRoot(root);

        // Don't hold rootsMutex or workMutex here: efsw may wait for an
        // in-progress callback to finish.
        if (watchId && fileWatcher) {
            fileWatcher->removeWatch(*watchId);
        }
        return true;
    }

    bool isRunning() const noexcept {
        return running.load(std::memory_order_acquire);
    }

    std::vector<FileEvent> getQueue() {
        std::vector<FileEvent> result;
        std::lock_guard<std::mutex> queueLock(outputMutex);
        result.swap(outputQueue);

        // swap() empties outputQueue. publish() uses the same mutex, so an
        // event arriving immediately after this drain will set the flag again
        // before the producer releases outputMutex.
        outputHasEvents.clear(std::memory_order_release);

        return result;
    }

    const std::atomic_flag& getEventFlag() const noexcept {
        return outputHasEvents;
    }

private:
    struct Root {
        Path path;
        PathKey key;
        std::optional<efsw::WatchID> watchId; // guarded by lifecycleMutex
    };

    enum class WorkType {
        Added,       // Something appeared: a file or a whole directory.
        Modified,    // Something changed. Only interesting for files.
        Removed,     // Something may be gone: a file or a whole directory.
        ForceRemove, // Old spelling of a case-only rename; it still "exists".
        Rescan       // Compare a whole directory against what we know.
    };

    struct WorkEvent {
        WorkType type;
        Path path;
    };

    struct Fingerprint {
        std::uintmax_t size{};
        std::filesystem::file_time_type modified{};

        friend bool operator==(const Fingerprint& lhs, const Fingerprint& rhs) {
            return lhs.size == rhs.size && lhs.modified == rhs.modified;
        }
    };

    struct KnownFile {
        Path path; // Original spelling, for events.
        Fingerprint fingerprint;
    };

    // The listener only translates events. All filesystem inspection happens
    // on the worker, so efsw's thread is never held up.
    class Listener final : public efsw::FileWatchListener {
    public:
        explicit Listener(Impl& owner) : owner(owner) {}

        void handleFileAction(efsw::WatchID,
                              const std::string& directory,
                              const std::string& filename,
                              efsw::Action action,
                              const std::string& oldFilename = "") override {
            const Path dir = fromUtf8(directory);
            const Path newPath = (dir / fromUtf8(filename)).lexically_normal();

            switch (action) {
            case efsw::Actions::Add:
                owner.enqueue({WorkType::Added, newPath});
                break;

            case efsw::Actions::Modified:
                owner.enqueue({WorkType::Modified, newPath});
                break;

            case efsw::Actions::Delete:
                owner.enqueue({WorkType::Removed, newPath});
                break;

            case efsw::Actions::Moved:
                if (!oldFilename.empty()) {
                    Path oldPath = fromUtf8(oldFilename);
                    if (oldPath.is_relative()) {
                        oldPath = dir / oldPath;
                    }
                    oldPath = oldPath.lexically_normal();

                    const bool caseOnly = pathKey(oldPath) == pathKey(newPath) &&
                                          oldPath.native() != newPath.native();
                    owner.enqueue({caseOnly ? WorkType::ForceRemove : WorkType::Removed,
                                   std::move(oldPath)});
                }
                owner.enqueue({WorkType::Added, newPath});
                break;

            default:
                break;
            }
        }

        void handleMissedFileActions(efsw::WatchID,
                                     const std::string& directory) override {
            owner.enqueue({WorkType::Rescan,
                           normalizeFolderPath(fromUtf8(directory))});
        }

    private:
        Impl& owner;
    };

    void validateOptions() const {
        if (options.pollInterval <= std::chrono::milliseconds::zero()) {
            throw std::invalid_argument(
                "FolderWatcher pollInterval must be greater than zero.");
        }
        if (options.fileTimeout <= std::chrono::seconds::zero()) {
            throw std::invalid_argument(
                "FolderWatcher fileTimeout must be greater than zero.");
        }
        if (options.settleTime < std::chrono::seconds::zero()) {
            throw std::invalid_argument(
                "FolderWatcher settleTime cannot be negative.");
        }
        if (options.stablePollsRequired == 0) {
            throw std::invalid_argument(
                "FolderWatcher stablePollsRequired must be at least 1.");
        }
    }

    // The functions below that modify or search roots are called either from
    // the constructor or while holding lifecycleMutex. rootsMutex additionally
    // protects roots from the worker thread, which reads it in isCovered().
    std::vector<Root>::iterator findRoot(const Path& folder) {
        const PathKey key = pathKey(folder);
        return std::find_if(roots.begin(), roots.end(),
            [&](const Root& root) { return root.key == key; });
    }

    void insertRoot(Path folder) {
        if (findRoot(folder) != roots.end()) {
            return;
        }
        std::lock_guard<std::mutex> rootsLock(rootsMutex);
        PathKey key = pathKey(folder);
        roots.push_back({std::move(folder), std::move(key), std::nullopt});
    }

    void eraseRoot(std::vector<Root>::iterator root) {
        std::lock_guard<std::mutex> rootsLock(rootsMutex);
        roots.erase(root);

        // Forget files that no remaining folder covers, so that re-adding the
        // folder later behaves like adding it for the first time.
        std::erase_if(knownFiles, [this](const auto& entry) {
            return !isCoveredLocked(entry.second.path);
        });
    }

    void clearWatchIds() {
        for (auto& root : roots) {
            root.watchId.reset();
        }
    }

    efsw::WatchID addNativeWatch(const Path& folder) {
        const efsw::WatchID watchId = fileWatcher->addWatch(
            toUtf8(folder), listener.get(), options.recursive);

        if (watchId < 0) {
            throw std::runtime_error(
                "efsw could not watch '" + toUtf8(folder) + "': " +
                efsw::Errors::Log::getLastErrorLog());
        }
        return watchId;
    }

    // Requires rootsMutex.
    bool isCoveredLocked(const Path& path) const {
        const Path candidate(pathKey(path));
        const Path parent = candidate.parent_path();

        for (const Root& root : roots) {
            const Path rootPath(root.key);
            if (candidate == rootPath) {
                return true;
            }
            if (options.recursive) {
                const auto mismatch = std::mismatch(rootPath.begin(), rootPath.end(),
                                                    candidate.begin(), candidate.end());
                if (mismatch.first == rootPath.end()) {
                    return true;
                }
            } else if (parent == rootPath) {
                return true;
            }
        }
        return false;
    }

    bool isCovered(const Path& path) const {
        std::lock_guard<std::mutex> rootsLock(rootsMutex);
        return isCoveredLocked(path);
    }

    bool stopRequestedSnapshot() const {
        std::lock_guard<std::mutex> workLock(workMutex);
        return stopRequested;
    }

    void enqueue(WorkEvent event) {
        {
            std::lock_guard<std::mutex> workLock(workMutex);
            if (stopRequested) {
                return;
            }
            workQueue.push_back(std::move(event));
        }
        workCondition.notify_one();
    }

    // Requires outputMutex.
    void signalMultiFlagLocked() noexcept {
        if (multiFlag) {
            multiFlag->fetch_or(multiFlagMask, std::memory_order_release);
            multiFlag->notify_all();
        }
    }

    void signalMultiFlag() noexcept {
        std::lock_guard<std::mutex> outputLock(outputMutex);
        signalMultiFlagLocked();
    }

    void publish(FileEvent event) {
        {
            std::lock_guard<std::mutex> outputLock(outputMutex);
            outputQueue.push_back(std::move(event));

            // Mark the public queue as non-empty while holding its mutex.
            outputHasEvents.test_and_set(std::memory_order_release);
            signalMultiFlagLocked();
        }

        // C++20 atomic waiters blocked on false are now eligible to wake.
        outputHasEvents.notify_all();
    }

    void workerLoop() {
        for (;;) {
            std::vector<WorkEvent> batch;

            {
                std::unique_lock<std::mutex> workLock(workMutex);
                workCondition.wait(workLock, [this] {
                    return stopRequested || !workQueue.empty();
                });

                // On shutdown, don't start another batch. Work already in the
                // current batch can notice stopRequested in processBatch().
                if (stopRequested) {
                    break;
                }

                batch.reserve(workQueue.size());
                while (!workQueue.empty()) {
                    batch.push_back(std::move(workQueue.front()));
                    workQueue.pop_front();
                }
            }

            try {
                processBatch(batch);
            } catch (const std::exception& e) {
                std::cerr << "FolderWatcher: event-processing error: "
                          << e.what() << '\n';
            } catch (...) {
                std::cerr << "FolderWatcher: unknown event-processing error.\n";
            }
        }
    }

    void processBatch(const std::vector<WorkEvent>& batch) {
        // Collapse duplicate events, keeping removals ahead of everything else.
        std::vector<WorkEvent> removals;
        std::vector<WorkEvent> others;
        std::map<std::pair<WorkType, PathKey>, bool> seen;

        for (const WorkEvent& event : batch) {
            if (!seen.try_emplace({event.type, pathKey(event.path)}, true).second) {
                continue;
            }
            const bool isRemoval = event.type == WorkType::Removed ||
                                   event.type == WorkType::ForceRemove;
            (isRemoval ? removals : others).push_back(event);
        }

        removals.insert(removals.end(), others.begin(), others.end());

        for (const WorkEvent& event : removals) {
            if (stopRequestedSnapshot()) {
                return;
            }
            processEvent(event);
        }
    }

    // Events only say where to look. What gets published is decided by
    // comparing what is on disk now with knownFiles, so late, duplicated or
    // out-of-order notifications don't produce wrong results.
    void processEvent(const WorkEvent& event) {
        const Path& path = event.path;

        switch (event.type) {
        case WorkType::ForceRemove:
            removeKnownFiles(path, true);
            return;

        case WorkType::Rescan:
            scanFolder(path);
            return;

        case WorkType::Removed:
            removeKnownFiles(path, false);
            break; // It may have been recreated already; check below.

        case WorkType::Modified:
            if (isMissing(path)) {
                removeKnownFiles(path, false);
                return;
            }
            break;

        case WorkType::Added:
            break;
        }

        std::error_code ec;
        const auto linkStatus = std::filesystem::symlink_status(path, ec);
        if (ec) {
            return;
        }

        if (std::filesystem::is_directory(linkStatus)) {
            // A directory is "modified" whenever its contents change; those
            // changes get their own events. A new one must be scanned, since
            // files may have arrived with it or before it was being watched.
            if (event.type != WorkType::Modified) {
                scanFolder(path);
            }
        } else if (std::filesystem::is_regular_file(path, ec) && !ec) {
            processFile(path);
        }
    }

    // Calls fn for every image in folder, descending into subdirectories only
    // if options.recursive is set. Directory symlinks are not followed, and an
    // unreadable subdirectory doesn't abort the rest of the walk.
    template <typename Function>
    void forEachImage(const Path& folder, Function&& fn) const {
        std::vector<Path> pending{folder};

        while (!pending.empty()) {
            const Path current = std::move(pending.back());
            pending.pop_back();

            std::error_code ec;
            std::filesystem::directory_iterator it(
                current, std::filesystem::directory_options::skip_permission_denied, ec);
            const std::filesystem::directory_iterator end;

            for (; !ec && it != end; it.increment(ec)) {
                std::error_code entryError;
                const auto linkStatus = it->symlink_status(entryError);
                if (entryError) {
                    continue;
                }

                if (std::filesystem::is_directory(linkStatus)) {
                    if (options.recursive) {
                        pending.push_back(it->path());
                    }
                } else if (isImagePath(it->path()) &&
                           it->is_regular_file(entryError) && !entryError) {
                    fn(it->path());
                }
            }
        }
    }

    // Remember the images already in folder without publishing anything.
    void recordExistingFiles(const Path& folder, bool skipCovered) {
        std::vector<KnownFile> found;
        forEachImage(folder, [&](const Path& path) {
            std::error_code sizeError, timeError;
            const auto size = std::filesystem::file_size(path, sizeError);
            const auto modified = std::filesystem::last_write_time(path, timeError);
            if (!sizeError && !timeError) {
                found.push_back({path, {size, modified}});
            }
        });

        std::lock_guard<std::mutex> rootsLock(rootsMutex);
        for (KnownFile& file : found) {
            if (skipCovered && isCoveredLocked(file.path)) {
                continue;
            }
            PathKey key = pathKey(file.path);
            knownFiles.try_emplace(std::move(key), std::move(file));
        }
    }

    void scanFolder(const Path& folder) {
        {
            // Without recursion, the watched folders themselves are the only
            // directories we ever look inside.
            std::lock_guard<std::mutex> rootsLock(rootsMutex);
            const PathKey key = pathKey(folder);
            const bool allowed = options.recursive
                ? isCoveredLocked(folder)
                : std::any_of(roots.begin(), roots.end(),
                      [&](const Root& root) { return root.key == key; });
            if (!allowed) {
                return;
            }
        }

        std::error_code ec;
        if (!std::filesystem::is_directory(folder, ec) || ec) {
            return;
        }

        removeKnownFiles(folder, false);
        forEachImage(folder, [this](const Path& path) {
            enqueue({WorkType::Modified, path});
        });
    }

    void processFile(const Path& path) {
        if (!isImagePath(path) || !isCovered(path)) {
            return;
        }

        const std::optional<Fingerprint> fingerprint = waitUntilReady(path);
        if (!fingerprint) {
            return; // The file disappeared, stayed unavailable, or timed out.
        }

        // Check again after waiting: the folder may have been removed meanwhile.
        // Holding rootsMutex through publish() guarantees that nothing is
        // published for a folder after removeFolder() has returned.
        std::lock_guard<std::mutex> rootsLock(rootsMutex);
        if (!isCoveredLocked(path)) {
            return;
        }

        const PathKey key = pathKey(path);
        const auto previous = knownFiles.find(key);

        if (previous != knownFiles.end() &&
            previous->second.fingerprint == *fingerprint) {
            return; // Duplicate notification or unchanged file.
        }

        const FileEventType eventType =
            previous == knownFiles.end() ? FileEventType::Created
                                         : FileEventType::Edited;

        knownFiles.insert_or_assign(key, KnownFile{path, *fingerprint});
        publish({eventType, path});
    }

    // Publishes Deleted for every known image at `path` or anywhere beneath it
    // that no longer exists (or for all of them, if force is true).
    void removeKnownFiles(const Path& path, bool force) {
        std::lock_guard<std::mutex> rootsLock(rootsMutex);

        const auto removeIfGone = [&](auto it) {
            if (!force && !isMissing(it->second.path)) {
                return std::next(it);
            }
            publish({FileEventType::Deleted, it->second.path});
            return knownFiles.erase(it);
        };

        PathKey key = pathKey(path);
        if (const auto exact = knownFiles.find(key); exact != knownFiles.end()) {
            removeIfGone(exact);
        }

        // The separator keeps "C:/foo" from matching "C:/foobar". Since the map
        // is ordered, everything inside the directory is one contiguous range.
        constexpr auto separator = Path::preferred_separator;
        if (key.empty() || key.back() != separator) {
            key.push_back(separator);
        }

        auto it = knownFiles.lower_bound(key);
        while (it != knownFiles.end() && it->first.compare(0, key.size(), key) == 0) {
            it = removeIfGone(it);
        }
    }

    std::optional<Fingerprint> waitUntilReady(const Path& path) {
        const auto deadline = std::chrono::steady_clock::now() + options.fileTimeout;
        std::optional<Fingerprint> previous;
        unsigned int stablePolls = 0;

        while (std::chrono::steady_clock::now() < deadline) {
            if (stopRequestedSnapshot()) {
                return std::nullopt;
            }

            std::error_code sizeError;
            const std::uintmax_t size = std::filesystem::file_size(path, sizeError);
            if (sizeError) {
                if (sizeError == std::errc::no_such_file_or_directory ||
                    sizeError == std::errc::not_a_directory) {
                    return std::nullopt;
                }

                stablePolls = 0;
                if (waitForNextPoll()) {
                    return std::nullopt;
                }
                continue;
            }

            std::error_code timeError;
            const auto modified = std::filesystem::last_write_time(path, timeError);
            if (timeError) {
                stablePolls = 0;
                if (waitForNextPoll()) {
                    return std::nullopt;
                }
                continue;
            }

            const Fingerprint current{size, modified};
            if (previous && *previous == current) {
                ++stablePolls;
            } else {
                stablePolls = 0;
            }
            previous = current;

            const auto fileNow = std::filesystem::file_time_type::clock::now();
            const bool oldEnough = fileNow >= modified &&
                (fileNow - modified) >= options.settleTime;

            if (oldEnough || stablePolls >= options.stablePollsRequired) {
                if (isReadable(path)) {
                    return current;
                }
                stablePolls = 0;
            }

            if (waitForNextPoll()) {
                return std::nullopt;
            }
        }

        return std::nullopt;
    }

    // Returns true if shutdown was requested while waiting.
    bool waitForNextPoll() {
        std::unique_lock<std::mutex> workLock(workMutex);
        return workCondition.wait_for(workLock, options.pollInterval,
            [this] { return stopRequested; });
    }

    Options options;

    mutable std::mutex rootsMutex;
    std::vector<Root> roots;

    std::mutex lifecycleMutex;
    std::atomic<bool> running{false};

    std::unique_ptr<Listener> listener;
    std::unique_ptr<efsw::FileWatcher> fileWatcher;
    std::thread worker;

    // Internal work queue: populated by efsw callbacks and by directory scans.
    mutable std::mutex workMutex;
    std::condition_variable workCondition;
    std::deque<WorkEvent> workQueue;
    bool stopRequested = true; // guarded by workMutex

    // Public result queue: populated by the worker, drained by getQueue().
    std::mutex outputMutex;
    std::vector<FileEvent> outputQueue;
    std::atomic_flag outputHasEvents = ATOMIC_FLAG_INIT;
    std::atomic<std::uint8_t>* multiFlag = nullptr; // guarded by outputMutex
    std::uint8_t multiFlagMask = 0;                 // guarded by outputMutex

    // Every image we have reported (or baselined), ordered by path key.
    // Guarded by rootsMutex.
    std::map<PathKey, KnownFile> knownFiles;
};

FolderWatcher::FolderWatcher()
    : FolderWatcher(std::vector<Path>{}, Options{}) {}

FolderWatcher::FolderWatcher(std::vector<Path> watchPaths)
    : FolderWatcher(std::move(watchPaths), Options{}) {}

FolderWatcher::FolderWatcher(std::vector<Path> watchPaths, Options options)
    : m_impl(std::make_unique<Impl>(std::move(watchPaths), std::move(options))) {}

FolderWatcher::~FolderWatcher() = default;

void FolderWatcher::start() {
    m_impl->start();
}

void FolderWatcher::stop() noexcept {
    if (m_impl) {
        m_impl->stop();
    }
}

bool FolderWatcher::addFolder(const Path& folder) {
    if (!m_impl) {
        throw std::logic_error("FolderWatcher has been moved from.");
    }
    return m_impl->addFolder(folder);
}

bool FolderWatcher::removeFolder(const Path& folder) {
    return m_impl && m_impl->removeFolder(folder);
}

void FolderWatcher::registerAtomicMultiFlag(std::atomic<std::uint8_t>& flag,
                                            std::uint8_t mask) {
    if (!m_impl) {
        throw std::logic_error("FolderWatcher has been moved from.");
    }
    m_impl->registerAtomicMultiFlag(flag, mask);
}

bool FolderWatcher::isRunning() const noexcept {
    return m_impl && m_impl->isRunning();
}

std::vector<FileEvent> FolderWatcher::getEvents() {
    return m_impl ? m_impl->getQueue() : std::vector<FileEvent>{};
}

const std::atomic_flag& FolderWatcher::getEventFlag() const noexcept {
    return m_impl->getEventFlag();
}