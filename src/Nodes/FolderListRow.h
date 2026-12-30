#ifndef FOLDERLISTROW_H
#define FOLDERLISTROW_H

#include <Core/Types.h>
#include <Core/ViewOptions.h>
#include <Nodes/ItemImage.h>
#include <Core/Desk.h>
#include <CZ/AK/Nodes/AKRoundSolidColor.h>
#include <CZ/AK/Nodes/AKContainer.h>
#include <CZ/AK/Nodes/AKImageFrame.h>
#include <CZ/AK/Nodes/AKText.h>
#include <CZ/AK/Nodes/AKFontIcon.h>

/**
 * @brief A file in the list view of a folder window (see FolderWindow), like a row of Finder's list
 *        view: its icon and name, then its modification date, size and kind.
 *
 * The columns line up with the window's list header (DESK_LIST_* widths). Selected, the whole row
 * is highlighted with the accent color (gray while the window isn't active) and its text is white.
 * A cell of an AKListView: rebound to other files while scrolling (setEntry()).
 */
class FolderListRow final : public AKRoundSolidColor
{
public:
    FolderListRow(AKNode *parent = nullptr) noexcept;

    /// Shows another file, or the same one updated.
    void setEntry(const DeskEntry &entry) noexcept;
    const DeskEntry &entry() const noexcept { return m_entry; }

    void setSelected(bool selected) noexcept;

    /// Faded while it's dragged.
    void setDimmed(bool dimmed) noexcept;

    /// Highlighted (like selected) while files dragged over it would drop into it.
    void setDropTarget(bool target) noexcept;

    /// An arrow at its right: a folder, whose files are shown in the next column (see ColumnsView).
    void setArrow(bool arrow) noexcept;

    /// Selected in gray even if the window is active: its column isn't the one with the keyboard.
    void setEmphasized(bool emphasized) noexcept;

    /// Whether @p pos (surface coordinates) is over its icon or the text of its name.
    bool nameContains(const SkPoint &pos) const noexcept;
    bool selected() const noexcept { return m_selected; }

    /// Widths of the columns, like the header's (the rest of the row is empty).
    void setColumns(const DeskListColumns &columns) noexcept;

    /// The sizes, and what's shown in the columns (see also DeskListColumns).
    void setOptions(const ListViewOptions &options) noexcept;

    AKImageFrame icon { this };
    AKContainer nameBox { YGFlexDirectionRow, false, this }; // Clips the name
    AKText name { "", &nameBox };
    AKContainer dateBox { YGFlexDirectionRow, false, this };
    AKText date { "", &dateBox };
    AKContainer sizeBox { YGFlexDirectionRow, false, this };
    AKText size { "", &sizeBox };
    AKContainer kindBox { YGFlexDirectionRow, false, this };
    AKText kind { "", &kindBox };
    AKFontIcon arrow { "chevron_right", 16, this };

protected:
    void windowStateEvent(const CZWindowStateEvent &e) override;

private:
    void updateColors() noexcept;
    void updateImage() noexcept;
    void updateTexts() noexcept;
    ListViewOptions m_options;
    DeskListColumns m_columns;
    DeskEntry m_entry;
    ItemImage m_image { [this]{ updateImage(); } };
    std::filesystem::path m_imagePath; // The file its image is of
    bool m_selected { false }, m_dropTarget { false }, m_emphasized { true };
};

#endif // FOLDERLISTROW_H
