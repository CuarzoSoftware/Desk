#ifndef VIEWOPTIONS_H
#define VIEWOPTIONS_H

#include <Core/Types.h>
#include <CZ/skia/core/SkPoint.h>
#include <CZ/skia/core/SkSize.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <optional>

/*
 * How files are shown, chosen in the View Options window (see ViewOptionsWindow), like Finder's:
 * the desktop has its own options (IconOptions), folder windows have those of each view
 * (IconViewOptions, ListViewOptions and GalleryViewOptions): the defaults, or a folder's own (see
 * Settings). ColumnViewOptions are the same for every folder: several are shown at once.
 */

/// What a folder window's files are sorted by (the list's columns too).
enum class DeskSortColumn { Name, Date, Size, Kind };

/// Icons with their name, in a grid: the desktop's, and part of the folder windows' (IconViewOptions).
struct IconOptions
{
    Int32 iconSize { DESK_ICON_SIZE_DEFAULT };
    Int32 gridSpacing { DESK_GRID_SPACING_DEFAULT }; ///< From 0 to DESK_GRID_SPACING_MAX
    Int32 textSize { DESK_LABEL_FONT_SIZE };
    bool labelRight { false }; ///< The name at the right of the icon (false: below it)
    bool itemInfo { false };   ///< A line below the name: a folder's items, a picture's size... (see ItemDetails)
    bool preview { true };     ///< Pictures and videos show a thumbnail instead of their type's icon
    bool label { true };       ///< Their name is shown (only the gallery's thumbnails may not, see GalleryViewOptions)

    bool operator==(const IconOptions &) const = default;

    /* Where things go in an item's cell */

    /// The icon with the padding of its selection highlight (a square).
    Int32 iconBox() const noexcept { return iconSize + 2 * DESK_ICON_PADDING; }

    static Int32 LineHeight(Int32 fontSize) noexcept { return Int32(std::ceil(fontSize * 1.3f)); }

    /// Font size of the item info.
    Int32 infoSize() const noexcept { return std::max(9, textSize - 2); }

    /// The tallest a label can be: DESK_LABEL_LINES lines, and the item info.
    Int32 labelHeight() const noexcept
    {
        return DESK_LABEL_LINES * LineHeight(textSize) + 2 + (itemInfo ? LineHeight(infoSize()) : 0);
    }

    /// Size of every cell. @p narrower: this much less room for the names below the icons.
    SkISize cell(Int32 narrower = 0) const noexcept
    {
        const Int32 box { iconBox() };

        if (!label)
            return { box, box };

        if (labelRight)
            return { box + DESK_LABEL_GAP + Int32(std::lround(textSize * 9.5f)), std::max(box, labelHeight()) };

        return { std::max(box, std::max(box + 32, Int32(std::lround(textSize * 76.f / 13.f))) - narrower), box + DESK_LABEL_GAP + labelHeight() };
    }

    /// Width of the labels in cells of size @p cell.
    Int32 labelWidth(SkISize cell) const noexcept { return labelRight ? cell.width() - iconBox() - DESK_LABEL_GAP : cell.width(); }

    /// The icon's box in a cell.
    SkIPoint iconOrigin(SkISize cell) const noexcept
    {
        const Int32 box { iconBox() };
        return labelRight ? SkIPoint::Make(0, (cell.height() - box) / 2) : SkIPoint::Make((cell.width() - box) / 2, 0);
    }

    /// The label's box in a cell: @p height tall, centered at the right of the icon, or right below it.
    SkIPoint labelOrigin(SkISize cell, Int32 height) const noexcept
    {
        const Int32 end { iconBox() + DESK_LABEL_GAP };
        return labelRight ? SkIPoint::Make(end, (cell.height() - height) / 2) : SkIPoint::Make(0, end);
    }
};

/// Folder windows, as icons.
struct IconViewOptions : public IconOptions
{
    /// What's behind the icons: the window's background, a color or a picture.
    enum class Background { Default, Color, Picture };

    DeskSortColumn sort { DeskSortColumn::Name };
    bool ascending { true };
    Background background { Background::Default };
    SkColor color { SK_ColorWHITE };
    std::filesystem::path picture;

    bool operator==(const IconViewOptions &) const = default;

    /// The grid's cells: a small spacing makes them narrower, then come the gaps between them.
    SkISize gridCell() const noexcept { return cell(std::max(0, DESK_GRID_SPACING_DEFAULT - gridSpacing)); }
    Int32 columnGap() const noexcept { return std::max(0, gridSpacing - DESK_GRID_SPACING_DEFAULT) + (labelRight ? 8 : 0); }
    Int32 rowGap() const noexcept { return std::max(0, gridSpacing - DESK_GRID_SPACING_DEFAULT + DESK_WINDOW_GRID_GAP); }
};

/// Folder windows, as a list.
struct ListViewOptions
{
    Int32 iconSize { DESK_LIST_ICON_SIZE }; ///< DESK_LIST_ICON_SIZE or DESK_LIST_LARGE_ICON_SIZE
    Int32 textSize { DESK_LIST_FONT_SIZE };
    bool dateColumn { true }, sizeColumn { true }, kindColumn { true }; ///< The name's is always shown
    bool relativeDates { true };   ///< "Today at 10:32" instead of its date
    bool calculateSizes { false }; ///< The folders' too (everything in them added up)
    bool preview { false };        ///< Thumbnails, see IconOptions::preview

    DeskSortColumn sort { DeskSortColumn::Name };
    bool ascending { true };

    bool operator==(const ListViewOptions &) const = default;

    Int32 rowHeight() const noexcept
    {
        return std::max(iconSize + 10, IconOptions::LineHeight(textSize) + 7);
    }
};

/// Folder windows, as columns.
struct ColumnViewOptions
{
    Int32 textSize { DESK_LIST_FONT_SIZE };
    bool icons { true };         ///< Shown before the names
    bool preview { true };       ///< Thumbnails, see IconOptions::preview
    bool previewColumn { true }; ///< The file selected is shown in the last column

    DeskSortColumn sort { DeskSortColumn::Name };
    bool ascending { true };

    bool operator==(const ColumnViewOptions &) const = default;

    /// Those of its rows: like the list's, only with the names.
    ListViewOptions rows() const noexcept
    {
        ListViewOptions rows;
        rows.iconSize = icons ? DESK_LIST_ICON_SIZE : 0;
        rows.textSize = textSize;
        rows.dateColumn = rows.sizeColumn = rows.kindColumn = false;
        rows.preview = preview;
        return rows;
    }

    Int32 rowHeight() const noexcept
    {
        return DESK_COLUMN_ROW_HEIGHT + IconOptions::LineHeight(textSize) - IconOptions::LineHeight(DESK_LIST_FONT_SIZE);
    }
};

/// Folder windows, as a gallery.
struct GalleryViewOptions
{
    Int32 thumbnailSize { DESK_GALLERY_THUMBNAIL_SIZE };
    bool preview { true };     ///< Thumbnails, see IconOptions::preview
    bool previewPane { true }; ///< The details of the file shown, at the right
    bool names { true };       ///< Below the thumbnails

    DeskSortColumn sort { DeskSortColumn::Name };
    bool ascending { true };

    bool operator==(const GalleryViewOptions &) const = default;

    /// Those of its thumbnails: like the icon view's.
    IconViewOptions thumbnails() const noexcept
    {
        IconViewOptions icons;
        icons.iconSize = thumbnailSize;
        icons.textSize = DESK_GALLERY_TEXT_SIZE;

        // Without names, only as wide as the thumbnails
        if (!names)
            icons.gridSpacing = 0;

        icons.preview = preview;
        icons.label = names;
        return icons;
    }
};

/// What was chosen for a folder: the views without their own options use the defaults.
struct FolderOptions
{
    enum class View { Any, Icons, List, Columns, Gallery };

    View alwaysOpen { View::Any }; ///< The view it's always shown in (Any: the window's)
    bool browse { false };         ///< And the folders in it too
    std::optional<IconViewOptions> icons;
    std::optional<ListViewOptions> list;
    std::optional<GalleryViewOptions> gallery;

    bool operator==(const FolderOptions &) const = default;
    bool empty() const noexcept { return *this == FolderOptions {}; }
};

#endif // VIEWOPTIONS_H
