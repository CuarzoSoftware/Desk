#ifndef ITEMDETAILS_H
#define ITEMDETAILS_H

#include <Core/Types.h>
#include <CZ/Core/CZObject.h>
#include <CZ/Core/CZSignal.h>
#include <atomic>
#include <condition_variable>
#include <ctime>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>

namespace CZ { class CZEventSource; }
struct DeskEntry;

/**
 * @brief What takes time to find out about files, read in the background and remembered.
 *
 * - Their item info (see IconOptions::itemInfo): a folder's items ("12 items"), a picture's size
 *   ("1920 × 1080"), a disk's size and free space. Nothing for the others.
 * - The size of folders (see ListViewOptions::calculateSizes): everything in them added up. A
 *   thread of its own, so slow ones don't delay the rest.
 *
 * What's known is given right away, even if it's old: then it's read again, and the signals tell if
 * it changed.
 */
class ItemDetails final : public CZ::CZObject
{
public:
    /// Requires the CZCore (the results are received through its event loop).
    ItemDetails() noexcept;
    ~ItemDetails() noexcept;

    /// The item info of @p entry. Empty: it has none, or it isn't known yet (see onInfoChanged).
    std::string info(const DeskEntry &entry) noexcept;

    /**
     * @brief The size of the folder @p dir (bytes), std::nullopt if it isn't known yet (see onSizeChanged).
     *
     * @param owner Who wants it: see cancelSizes().
     */
    std::optional<UInt64> folderSize(const std::filesystem::path &dir, const void *owner) noexcept;

    /// Folders @p owner asked for and not added up yet aren't needed anymore (e.g. another one is shown).
    void cancelSizes(const void *owner) noexcept;

    /// The item info of the file at this path is known, or changed.
    CZ::CZSignal<const std::filesystem::path &> onInfoChanged;

    /// The size of this folder is known, or changed.
    CZ::CZSignal<const std::filesystem::path &> onSizeChanged;

private:
    enum class Kind { Items, Picture, Volume, Size };

    struct Request
    {
        std::filesystem::path path;
        Kind kind;
        const void *owner { nullptr };
        std::time_t modified { 0 };

        // Result
        std::string text {};
        UInt64 bytes { 0 };
        bool done { false }; // false: cancelled meanwhile
    };

    struct Worker
    {
        std::deque<Request> pending;
        std::condition_variable cv;
        std::thread thread;
        const void *owner { nullptr };          // Of the one being read
        std::atomic<bool> cancelled { false };  // It isn't needed anymore
    };

    struct Known
    {
        std::string text;
        UInt64 bytes { 0 };
        std::time_t modified { 0 };
        UInt64 ms { 0 };         // When it was read
        bool known { false };
        bool requested { false };
    };

    void request(Worker &worker, Request &&request) noexcept;
    void run(Worker &worker) noexcept;
    void deliver() noexcept;
    static void Read(Request &request, const std::atomic<bool> &cancelled) noexcept;

    std::unordered_map<std::string, Known> m_infos, m_sizes; // By path

    std::mutex m_mutex;
    Worker m_infoWorker, m_sizeWorker;
    std::deque<Request> m_finished;
    std::atomic<bool> m_quit { false };
    int m_eventFd { -1 };
    std::shared_ptr<CZ::CZEventSource> m_source;
};

#endif // ITEMDETAILS_H
