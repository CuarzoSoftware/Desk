#ifndef GALLERYVIEW_H
#define GALLERYVIEW_H

#include <Core/ViewOptions.h>
#include <Nodes/PreviewImage.h>
#include <Nodes/PreviewPane.h>
#include <CZ/AK/Nodes/AKContainer.h>
#include <CZ/AK/Nodes/AKDragHandle.h>
#include <CZ/AK/Nodes/AKGridView.h>
#include <CZ/AK/Nodes/AKSolidColor.h>

/**
 * @brief The gallery of a folder window (see FolderWindow), like Finder's: the file selected, large,
 *        over a strip with the thumbnails of all of them.
 *
 * [the file][its details (see PreviewPane)]
 * [thumbnails, scrolled sideways          ]
 *
 * The line before the details is dragged to resize them (double click: the default width).
 * The thumbnails are FolderItem cells the window binds.
 */
class GalleryView final : public AKContainer
{
public:
    GalleryView(AKNode *parent = nullptr) noexcept;

    void setOptions(const GalleryViewOptions &options) noexcept;

    /// Shows @p entry large (nullptr: nothing, e.g. an empty folder).
    void showEntry(const DeskEntry *entry) noexcept;

private:
    void setPaneWidth(Int32 width) noexcept;

    GalleryViewOptions m_options;
    AKContainer m_stage { YGFlexDirectionRow, false, this };
    AKContainer m_imageBox { YGFlexDirectionColumn, false, &m_stage };
    AKSolidColor m_separator;
    AKContainer m_side { YGFlexDirectionColumn, false, &m_stage }; // The pane, and the handle over its edge
    Int32 m_dragWidth { 0 }; // The pane's when the handle was pressed

public:
    PreviewImage image { PreviewImage::Sizing::Fill, &m_imageBox };
    PreviewPane pane { PreviewPane::Style::Gallery, &m_side };
    AKGridView strip { this };

private:
    AKDragHandle m_handle { AKDragHandle::Axis::Horizontal, &m_side };
};

#endif // GALLERYVIEW_H
