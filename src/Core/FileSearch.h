#ifndef FILESEARCH_H
#define FILESEARCH_H

#include <Core/Types.h>
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace CZ { class CZEventSource; }
struct DeskEntry;

/**
 * @brief Searches a folder and its subfolders for files whose names contain some text (case
 *        insensitive), in the background (see FolderWindow's search field).
 *
 * The folders are read breadth first (the closest matches are found first), without following
 * symbolic links to folders, nor going into the kernel's virtual file systems (/proc, /sys, /dev,
 * /run). Hidden files (starting with ".") and backups (ending with "~") are skipped, and hidden
 * folders not entered, unless @p hidden. At most DESK_SEARCH_MAX_RESULTS are found.
 *
 * The matches are handed to the callback on the main thread (from the event loop) as they're
 * found, in batches (at most one every DESK_SEARCH_BATCH_MS), keyed by their paths. The last call
 * says it finished. Destroying it stops the search (the callback is never called again), but not
 * from the callback itself.
 */
class FileSearch final
{
public:
    /// @p finished: no more matches will come.
    using Callback = std::function<void(std::vector<DeskEntry> &&matches, bool finished)>;

    /// Starts searching @p dir for @p query. Requires the CZCore (see the class description).
    FileSearch(const std::filesystem::path &dir, const std::string &query, bool hidden, Callback callback) noexcept;
    ~FileSearch() noexcept;

    const std::string &query() const noexcept { return m_query; }

private:
    void run() noexcept;
    void deliver() noexcept;

    /// Hands the matches found so far to the main thread, unless some were handed recently (and
    /// not @p force). Returns whether it did.
    bool flush(bool force) noexcept;

    std::filesystem::path m_dir;
    std::string m_query, m_lowerQuery;
    bool m_hidden;
    Callback m_callback;

    std::mutex m_mutex;
    std::vector<DeskEntry> m_found; // Not delivered yet
    bool m_finished { false };
    UInt64 m_lastFlushMs { 0 };     // Worker thread only

    std::atomic<bool> m_quit { false };
    bool m_delivered { false };     // The final batch (main thread)
    int m_eventFd { -1 };
    std::shared_ptr<CZEventSource> m_source;
    std::thread m_thread;
};

#endif // FILESEARCH_H
