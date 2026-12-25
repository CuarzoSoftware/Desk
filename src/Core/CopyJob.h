#ifndef COPYJOB_H
#define COPYJOB_H

#include <Core/FileJob.h>
#include <sys/types.h>
#include <vector>

/**
 * @brief Copies files and folders into another folder, or moves them in the same disk.
 *
 * Files already there are skipped, and folders with the same name merged, unless the item replaces
 * what's there (see Item::replace). It's then deleted only once the new one is complete: it stays if
 * it fails or is cancelled.
 *
 * The copies keep their modification date and permissions. Where the file system can share
 * the contents of files (e.g. Btrfs), it's done at once.
 *
 * Cancelled or failed, the item that was being copied is deleted, and the ones already copied stay
 * (like in Finder).
 */
class CopyJob final : public FileJob
{
public:
    /// What to copy, and where (its new path).
    struct Item
    {
        std::filesystem::path from, to;
        bool replace { false };
    };

    /**
     * @param dir     Where they're copied, for the title.
     * @param dirName The name it's shown with.
     * @param flush   Counts what's really written in the disk, not what the system has yet to
     *                write (removable disks: it could be all of it).
     * @param move   Moves them instead: only in the same disk.
     */
    CopyJob(const std::vector<Item> &items, const std::filesystem::path &dir, const std::string &dirName, bool flush, bool move = false) noexcept;
    ~CopyJob() { stop(); }

    std::string title() const noexcept override;
    std::string failureTitle() const noexcept override;
    std::string preparing() const noexcept override { return m_move ? "Preparing to move…" : "Preparing to copy…"; }
    std::string windowTitle() const noexcept override { return m_move ? "Move" : "Copy"; }
    std::vector<std::string> icons() const noexcept override;

private:
    bool run() noexcept override;
    bool measure(const std::filesystem::path &path, UInt64 &total) noexcept;
    bool copy(const std::filesystem::path &from, const std::filesystem::path &to) noexcept;
    bool copyFile(const std::filesystem::path &from, const std::filesystem::path &to, UInt64 size) noexcept;
    bool copyContents(int in, int out, const std::filesystem::path &from) noexcept;
    bool copyItem(const Item &item) noexcept;
    bool move(const std::filesystem::path &from, const std::filesystem::path &to) noexcept;
    bool replace(const std::filesystem::path &from, const std::filesystem::path &to) noexcept;
    bool failErrno(const std::filesystem::path &file, int error) noexcept;
    void undo() noexcept;

    std::vector<Item> m_items;
    std::filesystem::path m_dir;
    std::string m_dirName;
    bool m_flush, m_move;
    bool m_folders { false }; // Only a folder

    // The current item's copy, until it replaces the one there, and what it's called then
    std::filesystem::path m_temp, m_tempTo;

    // Made for the current item, folders before what's in them
    std::vector<std::filesystem::path> m_created;

    // The copies of read only folders, and the permissions they get once everything is in them
    std::vector<std::pair<std::filesystem::path, mode_t>> m_locked;
};

#endif // COPYJOB_H
