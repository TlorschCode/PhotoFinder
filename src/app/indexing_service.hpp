#pragma once
#include <efsw/efsw.hpp>

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <vector>

/**
 * Watches one or more directories for image-file changes.
 *
 * Register callbacks before calling start(). Callbacks are invoked on an
 * internal worker thread, not on the thread that calls start().
 *
 * The default behavior matches the original Python watcher:
 * - watches only the immediate contents of each supplied directory;
 * - scans existing images when started;
 * - waits for a file to settle before reporting creates/edits.
 */
class FolderWatcher final {
public:
    using Path = std::filesystem::path;
    using Callback = std::function<void(const Path&)>;

    struct Options {
        // Match watchdog's recursive=false behavior by default.
        bool recursive = false;

        // When true, existing image files are reported as create events on start.
        bool processExistingFiles = true;

        // A file that has not been modified for this long can be accepted
        // immediately, provided it can be opened for reading.
        std::chrono::seconds settleTime{10};

        // Polling interval while waiting for a file to finish being written.
        std::chrono::milliseconds pollInterval{1000};

        // Maximum time to wait for a file to become stable/readable.
        std::chrono::seconds fileTimeout{120};

        // Number of consecutive unchanged polls required for a new/recent file.
        unsigned int stablePollsRequired = 3;
    };

    /**
     * Construct a watcher.
     *
     * Example:
     *   FolderWatcher watcher{{"C:/Users/me/Downloads", "D:/Photos"}};
     *
     * Paths are converted to absolute, lexically-normalized paths. Missing
     * directories are skipped by start(); start() throws if none remain.
     */
    explicit FolderWatcher(std::vector<Path> watchPaths);
    FolderWatcher(std::vector<Path> watchPaths, Options options);

    ~FolderWatcher();

    FolderWatcher(const FolderWatcher&) = delete;
    FolderWatcher& operator=(const FolderWatcher&) = delete;

    FolderWatcher(FolderWatcher&&) noexcept;
    FolderWatcher& operator=(FolderWatcher&&) noexcept;

    // Registering another callback of the same kind replaces the previous one.
    void registerCreateCallback(Callback callback);
    void registerEditCallback(Callback callback);
    void registerDeleteCallback(Callback callback);

    // Starts watching. Calling start() while already running throws.
    void start();

    // Stops watching and waits for the worker to finish. Events already in
    // flight may finish first; pending create/edit work can be abandoned.
    // Safe to call more than once.
    void stop() noexcept;

    [[nodiscard]] bool isRunning() const noexcept;

private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
};
