#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <iostream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include "indexing_service.hpp"


namespace {

// The original Python implementation used this same set of extensions.
const std::unordered_set<std::string>& imageExtensions() {
    static const std::unordered_set<std::string> extensions{
        ".jpg", ".jpeg", ".jpe", ".png", ".webp", ".gif", ".bmp",
        ".avif", ".heic", ".heif", ".jxl"
    };
    return extensions;
}

bool isImagePath(const std::filesystem::path& path) {
    std::string extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
        [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return imageExtensions().find(extension) != imageExtensions().end();
}

// efsw expects UTF-8 paths. u8path() converts its UTF-8 event strings back
// into native filesystem paths, including on Windows.
std::filesystem::path fromUtf8(const std::string& value) {
    return std::filesystem::u8path(value);
}

std::string toUtf8(const std::filesystem::path& value) {
    return value.string();
}

std::string pathKey(const std::filesystem::path& path) {
    std::string key = path.lexically_normal().generic_string();

#ifdef _WIN32
    // Windows paths are case-insensitive for ordinary local filesystems.
    // ASCII folding is sufficient for common paths; the original path is
    // retained separately for callbacks.
    std::transform(key.begin(), key.end(), key.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
#endif

    return key;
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
        if (options.pollInterval <= std::chrono::milliseconds::zero()) {
            throw std::invalid_argument("FolderWatcher pollInterval must be greater than zero.");
        }
        if (options.fileTimeout <= std::chrono::seconds::zero()) {
            throw std::invalid_argument("FolderWatcher fileTimeout must be greater than zero.");
        }
        if (options.settleTime < std::chrono::seconds::zero()) {
            throw std::invalid_argument("FolderWatcher settleTime cannot be negative.");
        }
        if (options.stablePollsRequired == 0) {
            throw std::invalid_argument("FolderWatcher stablePollsRequired must be at least 1.");
        }

        // Normalize and deduplicate the supplied paths.
        std::unordered_set<std::string> seen;
        for (const auto& path : paths) {
            if (path.empty()) {
                continue;
            }

            std::error_code ec;
            Path absolutePath = std::filesystem::absolute(path, ec);
            if (ec) {
                absolutePath = path;
            }
            absolutePath = absolutePath.lexically_normal();

            if (seen.insert(pathKey(absolutePath)).second) {
                watchPaths.push_back(std::move(absolutePath));
            }
        }
    }

    ~Impl() {
        stop();
    }

    void setCreateCallback(Callback callback) {
        std::lock_guard lock(callbackMutex);
        createCallback = std::move(callback);
    }

    void setEditCallback(Callback callback) {
        std::lock_guard lock(callbackMutex);
        editCallback = std::move(callback);
    }

    void setDeleteCallback(Callback callback) {
        std::lock_guard lock(callbackMutex);
        deleteCallback = std::move(callback);
    }

    void start() {
        std::lock_guard lifecycleLock(lifecycleMutex);

        if (running.load()) {
            throw std::logic_error("FolderWatcher is already running.");
        }

        std::vector<Path> validPaths;
        validPaths.reserve(watchPaths.size());

        for (const auto& folder : watchPaths) {
            std::error_code ec;
            if (std::filesystem::is_directory(folder, ec) && !ec) {
                validPaths.push_back(folder);
            } else {
                std::cerr << "FolderWatcher: skipping missing/inaccessible folder: "
                          << folder << '\n';
            }
        }

        if (validPaths.empty()) {
            throw std::runtime_error("None of the FolderWatcher directories exist.");
        }

        {
            std::lock_guard queueLock(queueMutex);
            stopRequested = false;
            events.clear();
        }

        // Keep the listener alive until after FileWatcher has been destroyed.
        listener = std::make_unique<Listener>(*this);
        fileWatcher = std::make_unique<efsw::FileWatcher>();

        try {
            for (const auto& folder : validPaths) {
                const efsw::WatchID id = fileWatcher->addWatch(
                    toUtf8(folder), listener.get(), options.recursive);

                if (id < 0) {
                    const std::string detail = efsw::Errors::Log::getLastErrorLog();
                    throw std::runtime_error(
                        "efsw could not watch '" + toUtf8(folder) + "': " + detail);
                }
            }

            // Start the consumer before the notification source so that events
            // arriving immediately after watch() always have somewhere to go.
            worker = std::thread([this] { workerLoop(); });
            running.store(true);
            fileWatcher->watch();

            // Start watching before scanning, so changes during the initial
            // scan are captured and later deduplicated by file fingerprint.
            if (options.processExistingFiles) {
                for (const auto& folder : validPaths) {
                    scanFolder(folder);
                }
            }
        } catch (...) {
            running.store(false);
            fileWatcher.reset();
            {
                std::lock_guard queueLock(queueMutex);
                stopRequested = true;
            }
            queueCondition.notify_all();
            if (worker.joinable()) {
                worker.join();
            }
            listener.reset();
            throw;
        }
    }

    void stop() noexcept {
        std::lock_guard lifecycleLock(lifecycleMutex);

        // Destroying efsw's FileWatcher stops and joins its native watcher
        // thread. The listener remains alive until that has completed.
        fileWatcher.reset();
        listener.reset();

        {
            std::lock_guard queueLock(queueMutex);
            stopRequested = true;
        }
        queueCondition.notify_all();

        if (worker.joinable()) {
            // stop() is intended to be called by the owner/control thread,
            // not from one of the callbacks running on this worker.
            if (worker.get_id() == std::this_thread::get_id()) {
                std::cerr << "FolderWatcher: stop() cannot join its own callback thread. "
                             "Call stop() from the owning thread instead.\n";
                return;
            }
            try {
                worker.join();
            } catch (const std::exception& e) {
                std::cerr << "FolderWatcher: error joining worker thread: " << e.what() << '\n';
            }
        }

        running.store(false);
    }

    bool isRunning() const noexcept {
        return running.load();
    }

private:
    enum class EventType {
        ProcessFile,
        DeleteFile,
        RescanDirectory
    };

    struct Event {
        EventType type;
        Path path;
        bool directoryHint = false;
    };

    struct Fingerprint {
        std::uintmax_t size{};
        std::filesystem::file_time_type modified{};

        friend bool operator==(const Fingerprint& lhs, const Fingerprint& rhs) {
            return lhs.size == rhs.size && lhs.modified == rhs.modified;
        }
    };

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

            std::error_code ec;
            const bool newIsDirectory = std::filesystem::is_directory(newPath, ec) && !ec;
            if (newIsDirectory) {
                owner.rememberDirectory(newPath);
            }

            switch (action) {
            case efsw::Actions::Add:
            case efsw::Actions::Modified:
                owner.enqueue({EventType::ProcessFile, newPath, newIsDirectory});
                break;

            case efsw::Actions::Delete: {
                const bool wasDirectory = newIsDirectory || owner.isKnownDirectory(newPath);
                owner.enqueue({EventType::DeleteFile, newPath, wasDirectory});
                break;
            }

            case efsw::Actions::Moved: {
                Path oldPath;
                if (!oldFilename.empty()) {
                    oldPath = fromUtf8(oldFilename);
                    if (oldPath.is_relative()) {
                        oldPath = dir / oldPath;
                    }
                    oldPath = oldPath.lexically_normal();
                }

                if (newIsDirectory) {
                    // Directory moves are not image-file events. Update the
                    // bookkeeping so a later deletion of the new path is
                    // still recognized as a directory deletion.
                    if (!oldPath.empty()) {
                        owner.forgetDirectory(oldPath);
                    }
                    owner.rememberDirectory(newPath);
                } else {
                    if (!oldPath.empty()) {
                        owner.enqueue({EventType::DeleteFile, oldPath,
                                       owner.isKnownDirectory(oldPath)});
                    }
                    owner.enqueue({EventType::ProcessFile, newPath, false});
                }
                break;
            }

            default:
                break;
            }
        }

        void handleMissedFileActions(efsw::WatchID,
                                     const std::string& directory) override {
            owner.enqueue({EventType::RescanDirectory, fromUtf8(directory), true});
        }

    private:
        Impl& owner;
    };

    void enqueue(Event event) {
        {
            std::lock_guard lock(queueMutex);
            if (stopRequested) {
                return;
            }
            events.push_back(std::move(event));
        }
        queueCondition.notify_one();
    }

    void workerLoop() {
        for (;;) {
            std::vector<Event> batch;
            {
                std::unique_lock lock(queueMutex);
                queueCondition.wait(lock, [this] {
                    return stopRequested || !events.empty();
                });

                if (events.empty() && stopRequested) {
                    break;
                }

                batch.reserve(events.size());
                while (!events.empty()) {
                    batch.push_back(std::move(events.front()));
                    events.pop_front();
                }
            }

            try {
                processBatch(batch);
            } catch (const std::exception& e) {
                std::cerr << "FolderWatcher: event-processing error: " << e.what() << '\n';
            } catch (...) {
                std::cerr << "FolderWatcher: unknown event-processing error.\n";
            }
        }
    }

    void processBatch(const std::vector<Event>& batch) {
        std::vector<Event> deletions;
        std::vector<Path> processes;
        std::vector<Path> rescans;
        std::unordered_set<std::string> seenDeletes;
        std::unordered_set<std::string> seenProcesses;
        std::unordered_set<std::string> seenRescans;

        for (const Event& event : batch) {
            const std::string key = pathKey(event.path);
            switch (event.type) {
            case EventType::DeleteFile:
                if (seenDeletes.insert(key).second) {
                    deletions.push_back(event);
                }
                break;
            case EventType::ProcessFile:
                if (!event.directoryHint && seenProcesses.insert(key).second) {
                    processes.push_back(event.path);
                }
                break;
            case EventType::RescanDirectory:
                if (seenRescans.insert(key).second) {
                    rescans.push_back(event.path);
                }
                break;
            }
        }

        // Match the Python implementation: deletions first, then file work.
        for (const auto& event : deletions) {
            processDelete(event.path, event.directoryHint);
        }
        for (const auto& path : processes) {
            processFile(path);
        }
        for (const auto& folder : rescans) {
            scanFolder(folder);
        }
    }

    void scanFolder(const Path& folder) {
        std::error_code ec;
        if (!std::filesystem::is_directory(folder, ec) || ec) {
            return;
        }

        if (options.recursive) {
            std::filesystem::recursive_directory_iterator it(
                folder,
                std::filesystem::directory_options::skip_permission_denied,
                ec);
            const std::filesystem::recursive_directory_iterator end;

            while (it != end) {
                if (ec) {
                    ec.clear();
                    it.increment(ec);
                    continue;
                }

                const Path path = it->path();
                std::error_code entryError;
                if (it->is_directory(entryError) && !entryError) {
                    rememberDirectory(path);
                } else if (it->is_regular_file(entryError) && !entryError && isImagePath(path)) {
                    enqueue({EventType::ProcessFile, path, false});
                }
                it.increment(ec);
            }
        } else {
            std::filesystem::directory_iterator it(
                folder,
                std::filesystem::directory_options::skip_permission_denied,
                ec);
            const std::filesystem::directory_iterator end;

            while (it != end) {
                if (ec) {
                    ec.clear();
                    it.increment(ec);
                    continue;
                }

                const Path path = it->path();
                std::error_code entryError;
                if (it->is_directory(entryError) && !entryError) {
                    rememberDirectory(path);
                } else if (it->is_regular_file(entryError) && !entryError && isImagePath(path)) {
                    enqueue({EventType::ProcessFile, path, false});
                }
                it.increment(ec);
            }
        }
    }

    void processFile(const Path& path) {
        if (!isImagePath(path)) {
            return;
        }

        std::error_code ec;
        if (std::filesystem::is_directory(path, ec) && !ec) {
            rememberDirectory(path);
            return;
        }

        const auto fingerprint = waitUntilReady(path);
        if (!fingerprint) {
            return; // The file disappeared, stayed busy, or timed out.
        }

        const std::string key = pathKey(path);
        const auto previous = fingerprints.find(key);

        if (previous != fingerprints.end() && previous->second == *fingerprint) {
            return; // Duplicate notification or unchanged file.
        }

        const bool isEdit = previous != fingerprints.end();
        fingerprints[key] = *fingerprint;

        Callback callback;
        {
            std::lock_guard lock(callbackMutex);
            callback = isEdit ? editCallback : createCallback;
        }

        invokeCallback(callback, path, isEdit ? "edit" : "create");
    }

    void processDelete(const Path& path, bool directoryHint) {
        const bool wasKnownDirectory = forgetDirectory(path);
        if (directoryHint || wasKnownDirectory) {
            return;
        }
        if (!isImagePath(path)) {
            return;
        }

        fingerprints.erase(pathKey(path));

        Callback callback;
        {
            std::lock_guard lock(callbackMutex);
            callback = deleteCallback;
        }

        invokeCallback(callback, path, "delete");
    }

    std::optional<Fingerprint> waitUntilReady(const Path& path) {
        const auto deadline = std::chrono::steady_clock::now() + options.fileTimeout;
        std::optional<Fingerprint> previous;
        unsigned int stablePolls = 0;

        while (std::chrono::steady_clock::now() < deadline) {
            {
                std::lock_guard lock(queueMutex);
                if (stopRequested) {
                    return std::nullopt;
                }
            }

            std::error_code sizeError;
            const auto size = std::filesystem::file_size(path, sizeError);
            if (sizeError) {
                if (sizeError == std::errc::no_such_file_or_directory ||
                    sizeError == std::errc::not_a_directory) {
                    return std::nullopt;
                }
                stablePolls = 0;
                std::this_thread::sleep_for(options.pollInterval);
                continue;
            }

            std::error_code timeError;
            const auto modified = std::filesystem::last_write_time(path, timeError);
            if (timeError) {
                stablePolls = 0;
                std::this_thread::sleep_for(options.pollInterval);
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

            std::this_thread::sleep_for(options.pollInterval);
            {
                std::lock_guard lock(queueMutex);
                if (stopRequested) {
                    return std::nullopt;
                }
            }
        }

        return std::nullopt;
    }

    void rememberDirectory(const Path& path) {
        if (path.empty()) {
            return;
        }
        std::lock_guard lock(directoryMutex);
        knownDirectories.insert(pathKey(path));
    }

    bool isKnownDirectory(const Path& path) const {
        std::lock_guard lock(directoryMutex);
        return knownDirectories.find(pathKey(path)) != knownDirectories.end();
    }

    bool forgetDirectory(const Path& path) {
        std::lock_guard lock(directoryMutex);
        return knownDirectories.erase(pathKey(path)) != 0;
    }

    static void invokeCallback(const Callback& callback,
                               const Path& path,
                               const char* eventName) noexcept {
        if (!callback) {
            return;
        }

        try {
            callback(path);
        } catch (const std::exception& e) {
            std::cerr << "FolderWatcher: " << eventName << " callback threw for '"
                      << path << "': " << e.what() << '\n';
        } catch (...) {
            std::cerr << "FolderWatcher: " << eventName
                      << " callback threw an unknown exception for '" << path << "'.\n";
        }
    }

    Options options;
    std::vector<Path> watchPaths;

    mutable std::mutex callbackMutex;
    Callback createCallback;
    Callback editCallback;
    Callback deleteCallback;

    std::mutex lifecycleMutex;
    std::atomic<bool> running{false};

    std::unique_ptr<Listener> listener;
    std::unique_ptr<efsw::FileWatcher> fileWatcher;

    std::mutex queueMutex;
    std::condition_variable queueCondition;
    std::deque<Event> events;
    bool stopRequested = false;
    std::thread worker;

    // Accessed only by the worker thread (except directory tracking, which is
    // protected separately because the efsw listener runs on another thread).
    std::unordered_map<std::string, Fingerprint> fingerprints;
    mutable std::mutex directoryMutex;
    std::unordered_set<std::string> knownDirectories;
};

FolderWatcher::FolderWatcher(std::vector<Path> watchPaths)
    : FolderWatcher(std::move(watchPaths), Options{}) {}

FolderWatcher::FolderWatcher(std::vector<Path> watchPaths, Options options)
    : m_impl(std::make_unique<Impl>(std::move(watchPaths), std::move(options))) {}

FolderWatcher::~FolderWatcher() = default;

FolderWatcher::FolderWatcher(FolderWatcher&&) noexcept = default;
FolderWatcher& FolderWatcher::operator=(FolderWatcher&&) noexcept = default;

void FolderWatcher::registerCreateCallback(Callback callback) {
    m_impl->setCreateCallback(std::move(callback));
}

void FolderWatcher::registerEditCallback(Callback callback) {
    m_impl->setEditCallback(std::move(callback));
}

void FolderWatcher::registerDeleteCallback(Callback callback) {
    m_impl->setDeleteCallback(std::move(callback));
}

void FolderWatcher::start() {
    m_impl->start();
}

void FolderWatcher::stop() noexcept {
    if (m_impl) {
        m_impl->stop();
    }
}

bool FolderWatcher::isRunning() const noexcept {
    return m_impl && m_impl->isRunning();
}
