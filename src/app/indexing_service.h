#pragma once

#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <vector>
#include <cstdint>



/**
 * The kind of filesystem update reported by FolderWatcher.
 */
enum class FileEventType {
    Created,
    Edited,
    Deleted
};

/**
 * A processed image-file event.
 *
 * `path` is an absolute, lexically-normalized path where possible.
 */
struct FileEvent {
    FileEventType type;
    std::filesystem::path path;
};

/**
 * Watches one or more directories for image-file changes.
 *
 * The watcher has an internal worker thread. Filesystem notifications and
 * the initial scan are processed on that thread. Completed events are placed
 * into a separate, thread-safe queue for the owning application to retrieve
 * with getQueue().
 *
 * The public header does not expose efsw; only FolderWatcher.cpp needs the
 * efsw dependency.
 */
class FolderWatcher final {
public:
    using Path = std::filesystem::path;

    struct Options {
        // Match the original Python watcher's recursive=false behavior.
        bool recursive = false;

        // When true, existing images are reported as Created after start().
        bool processExistingFiles = true;

        // Files older than this can be accepted immediately if readable.
        std::chrono::seconds settleTime{10};

        // Poll interval while waiting for a file to finish being written.
        std::chrono::milliseconds pollInterval{1000};

        // Maximum time to wait for a file to become stable/readable.
        std::chrono::seconds fileTimeout{120};

        // Number of consecutive unchanged polls required for a recent file.
        unsigned int stablePollsRequired = 3;
    };

    /**
     * Construct a watcher for the supplied directories.
     *
     * Example:
     *   FolderWatcher watcher{{"C:/Users/me/Downloads", "D:/Photos"}};
     *
     * Paths are converted to absolute, lexically-normalized paths and
     * duplicates are removed. Missing/unavailable folders are skipped by
     * start(); start() throws if none of the supplied folders are usable.
     */
    explicit FolderWatcher(std::vector<Path> watchPaths);
    FolderWatcher(std::vector<Path> watchPaths, Options options);
    FolderWatcher();

    ~FolderWatcher();

    FolderWatcher(const FolderWatcher&) = delete;
    FolderWatcher& operator=(const FolderWatcher&) = delete;
    FolderWatcher(FolderWatcher&&) = delete;
    FolderWatcher& operator=(FolderWatcher&&) = delete;

    /**
     * Start watching in the background.
     *
     * Calling start() while already running throws std::logic_error.
     */
    void start();

    /**
     * Stop watching and wait for the background worker to finish.
     *
     * Safe to call more than once. Already-delivered events remain available
     * through getQueue(). Work that has not yet been processed may be dropped.
     */
    void stop() noexcept;

    bool addFolder(const Path& folder);
    bool removeFolder(const Path& folder);

    void registerAtomicMultiFlag(std::atomic<std::uint8_t>& flag, std::uint8_t mask);

    /** Returns true while the watcher is active. */
    [[nodiscard]] bool isRunning() const noexcept;

    /**
     * Return all currently pending file events and remove them from the queue.
     *
     * This function is thread-safe. Events generated after this call obtains
     * the queue lock remain queued for the next call.
     */
    [[nodiscard]] std::vector<FileEvent> getEvents();

    /**
     * Return a read-only reference to the event-available flag.
     *
     * The flag is set while the public event queue is non-empty and cleared
     * when getQueue() drains it. In C++20, a consumer can block efficiently
     * with: getEventFlag().wait(false, std::memory_order_acquire).
     *
     * The returned reference remains valid for the lifetime of this watcher.
     * Callers must not modify the flag. atomic_flag::wait() requires C++20.
     * Note that wait() has no timeout and stop() does not wake a waiter when
     * the queue is empty; use a separate shutdown signal if needed.
     */
    [[nodiscard]] const std::atomic_flag& getEventFlag() const noexcept;

private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
};
