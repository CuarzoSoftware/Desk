#ifndef COPYJOB_H
#define COPYJOB_H

#include <Core/FileJob.h>
#include <sys/types.h>
#include <utility>
#include <vector>

/**
 * @brief Copies files and folders into another folder.
 *
 * Files already there are never replaced: they're skipped, and folders with the same name are
 * merged. The copies keep their modification date and permissions. Where the file system can share
 * the contents of files (e.g. Btrfs), it's done at once.
 *
 * Cancelled or failed, the item that was being copied is deleted, and the ones already copied stay
 * (like in Finder).
 */
class CopyJob final : public FileJob
{
public:
    /// What to copy, and where (its new path).
    using Item = std::pair<std::filesystem::path, std::filesystem::path>;

    /**
     * @param dir     Where they're copied, for the title.
     * @param dirName The name it's shown with.
     * @param flush   Counts what's really written in the disk, not what the system has yet to
     *                write (removable disks: it could be all of it).
     */
    CopyJob(const std::vector<Item> &items, const std::filesystem::path &dir, const std::string &dirName, bool flush) noexcept;
    ~CopyJob() { stop(); }

    std::string title() const noexcept override;
    std::string failureTitle() const noexcept override;
    std::string preparing() const noexcept override { return "Preparing to copy…"; }
    std::string windowTitle() const noexcept override { return "Copy"; }
    std::vector<std::string> icons() const noexcept override;

private:
    bool run() noexcept override;
    bool measure(const std::filesystem::path &path, UInt64 &total) noexcept;
    bool copy(const std::filesystem::path &from, const std::filesystem::path &to) noexcept;
    bool copyFile(const std::filesystem::path &from, const std::filesystem::path &to, UInt64 size) noexcept;
    bool copyContents(int in, int out, const std::filesystem::path &from) noexcept;
    void undo() noexcept;

    std::vector<Item> m_items;
    std::filesystem::path m_dir;
    std::string m_dirName;
    bool m_flush;
    bool m_folders { false }; // Only a folder

    // Made for the current item, folders before what's in them
    std::vector<std::filesystem::path> m_created;

    // The copies of read only folders, and the permissions they get once everything is in them
    std::vector<std::pair<std::filesystem::path, mode_t>> m_locked;
};

#endif // COPYJOB_H
