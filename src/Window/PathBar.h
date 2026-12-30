#ifndef PATHBAR_H
#define PATHBAR_H

#include <Core/Desk.h>
#include <Nodes/ItemImage.h>
#include <CZ/AK/Nodes/AKFontIcon.h>
#include <CZ/AK/Nodes/AKImageFrame.h>
#include <CZ/AK/Nodes/AKRoundSolidColor.h>
#include <CZ/AK/Nodes/AKSolidColor.h>
#include <CZ/AK/Nodes/AKText.h>
#include <CZ/Core/CZDoubleClick.h>
#include <memory>
#include <optional>
#include <vector>

/**
 * @brief The route to the folder shown, at the bottom of a folder window, like Finder's path bar.
 *
 * [icon Disk] › [icon Folder] › [icon Folder] › [icon The file selected]
 *
 * From the disk the folder is in. Without room for all of them the longest names are shortened, and
 * then the farthest folders only show their icon (their name too under the pointer). The window
 * handles the clicks (see FolderWindow::pointerButtonEvent()): a click goes to a folder, a double
 * click opens the file selected, a right click shows the menu, and files are dropped into the folders.
 */
class PathBar final : public AKSolidColor
{
public:
    PathBar(AKNode *parent = nullptr) noexcept;

    /// The route to @p dir, then @p selected (nullptr: only the folder).
    void setPath(const std::filesystem::path &dir, const DeskEntry *selected) noexcept;

    /// The item under @p pos (surface coordinates).
    const DeskEntry *entryAt(const SkPoint &pos) const noexcept;

    /// The folder under @p pos, not the item selected: where files can be dropped.
    const std::filesystem::path *folderAt(const SkPoint &pos) const noexcept;

    /// Highlights the folder @p dir (empty: none).
    void setDropTarget(const std::filesystem::path &dir) noexcept;

    /**
     * @brief A press on @p entry: whether it's opened. Folders with the first one, files with a
     *        double click.
     *
     * The second press of a double click on a folder does nothing: the route changed, and another
     * folder may be there now.
     */
    bool pressed(const DeskEntry &entry) noexcept;

protected:
    void layoutEvent(const CZLayoutEvent &e) override;

private:
    void updateCompact() noexcept;
    struct Item final : public AKRoundSolidColor
    {
        Item(AKNode *parent) noexcept;
        void setEntry(const DeskEntry &entry) noexcept;
        void setLast(bool last) noexcept;
        void pointerEnterEvent(const CZPointerEnterEvent &e) override;
        void pointerLeaveEvent(const CZPointerLeaveEvent &e) override;
        void updateImage() noexcept;
        void updateShrink() noexcept;
        SkScalar minLabelWidth() const noexcept; // Shortened more, it says nothing
        DeskEntry entry;
        ItemImage image { [this]{ updateImage(); } };
        AKImageFrame icon { this };
        AKText label { "", this };
        AKFontIcon arrow { "chevron_right", 14, this };
        bool last { false }, hovered { false }, compact { false };
    };

    const Item *itemAt(const SkPoint &pos) const noexcept;
    AKSolidColor m_line;
    AKContainer m_row { YGFlexDirectionRow, true, this };
    std::vector<std::unique_ptr<Item>> m_items;
    size_t m_folders { 0 }; // The first ones: the route. Then the item selected, if any
    CZDoubleClick m_doubleClick;
    std::filesystem::path m_pressedPath;
    bool m_pressedFolder { false };
};

/// The bottom line of a folder window, like Finder's status bar: "1 of 44 selected, 1.46 GB available".
class StatusBar final : public AKSolidColor
{
public:
    StatusBar(AKNode *parent = nullptr) noexcept;

    /// @p dir: the folder shown, for the space available in its disk.
    void setInfo(size_t items, size_t selected, const std::filesystem::path &dir) noexcept;

private:
    AKSolidColor m_line;
    AKText m_text { "", this };
};

#endif // PATHBAR_H
