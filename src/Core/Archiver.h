#ifndef ARCHIVER_H
#define ARCHIVER_H

#include <Core/ArchiveJob.h>
#include <CZ/Core/CZObject.h>
#include <CZ/Core/CZWeak.h>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace CZ { class MDialog; class MToplevel; }
class ContextMenu;
struct DeskEntry;

/// Desk's own app for archives (data/org.cuarzo.ArchiveUtility.desktop): they're expanded in Desk itself.
inline constexpr const char *ArchiveUtilityId { "org.cuarzo.ArchiveUtility" };

/**
 * @brief Expands archives and compresses files, like macOS's Archive Utility.
 *
 * In the background, see FileJobs.
 */
class Archiver final : public CZObject
{
public:
    Archiver() noexcept;
    ~Archiver();

    /// Whether files of this type are archives (or compressed files) that can be expanded. Not those
    /// that are something else too (documents, apps, disk images…).
    static bool IsArchive(const std::string &mimeType) noexcept;

    /**
     * @brief The items of a menu for @p entries: "Expand" (all are archives), "Compress “Photos”"
     *        and "Compress As…". Nothing for disks and what's in the trash.
     * @param parent The window the menu is of, if any.
     */
    static void AddMenuItems(ContextMenu &menu, const std::vector<const DeskEntry*> &entries, CZ::MToplevel *parent) noexcept;

    /// The files (not disks) in @p entries that can be compressed: none in the trash.
    static std::vector<std::filesystem::path> Compressible(const std::vector<const DeskEntry*> &entries) noexcept;

    /// Those that are archives (none if any isn't).
    static std::vector<std::filesystem::path> Expandable(const std::vector<const DeskEntry*> &entries) noexcept;

    /// Expands archives next to them (on the desktop, if nothing can be written there).
    void expand(const std::vector<std::filesystem::path> &files) noexcept;

    /// Compresses files (and folders) into a ZIP next to them.
    void compress(const std::vector<std::filesystem::path> &files) noexcept;

    /// Asks for the name, the format and how much to compress files (over @p parent, if any), and does it.
    void askCompress(const std::vector<std::filesystem::path> &files, CZ::MToplevel *parent) noexcept;

private:
    void add(std::unique_ptr<ArchiveJob> job, bool elsewhere) noexcept; // Elsewhere: not in the folder of its files

    std::unique_ptr<CZ::MDialog> m_compressDialog;
};

#endif // ARCHIVER_H
