#include <Window/GalleryView.h>
#include <Core/Desk.h>
#include <CZ/AK/AKTheme.h>
#include <algorithm>
#include <cmath>

GalleryView::GalleryView(AKNode *parent) noexcept :
    AKContainer(YGFlexDirectionColumn, false, parent),
    m_separator(AKTheme::Separator, &m_stage)
{
    layout().setFlex(1.f);
    m_stage.layout().setFlex(1.f);
    m_stage.layout().setMinHeight(0.f);
    m_imageBox.layout().setFlex(1.f);
    m_imageBox.layout().setMinWidth(DESK_GALLERY_IMAGE_MIN);
    m_imageBox.layout().setPadding(YGEdgeAll, 20.f);
    m_imageBox.layout().setPadding(YGEdgeBottom, 8.f);
    image.layout().setFlex(1.f);
    image.layout().setMinHeight(0.f);
    m_separator.layout().setWidth(1.f);

    // Narrower in a window without room for it
    m_side.layout().setFlexShrink(1.f);
    m_side.layout().setWidth(GetDesk()->settings.previewWidth);
    m_handle.layout().setPositionType(YGPositionTypeAbsolute);
    m_handle.layout().setPosition(YGEdgeTop, 0.f);
    m_handle.layout().setPosition(YGEdgeBottom, 0.f);
    m_handle.layout().setPosition(YGEdgeLeft, -(AKDragHandle::Thickness + 1.f) / 2.f);
    m_handle.layout().setWidth(AKDragHandle::Thickness);
    m_handle.onBegin.subscribe(this, [this]{ m_dragWidth = Int32(std::lround(m_side.layout().calculatedWidth())); });
    m_handle.onDrag.subscribe(this, [this](SkScalar delta){ setPaneWidth(m_dragWidth - Int32(std::lround(delta))); });
    m_handle.onEnd.subscribe(this, []{ GetDesk()->saveSettings(); });
    m_handle.onReset.subscribe(this, [this]{
        setPaneWidth(DESK_PREVIEW_WIDTH);
        GetDesk()->saveSettings();
    });

    strip.setKeyboardScrolling(false);
    strip.setSingleRow(true);
    strip.setBatchSize(1, 6);
    strip.setContentPadding(DESK_GALLERY_PADDING);
    strip.setSpacing(DESK_GALLERY_GAP, 0.f);
    strip.setScrollAxes(true, false);
    strip.setRowBackground(AKTheme::WindowBackground);
    strip.layout().setFlexGrow(0.f);
    strip.layout().setFlexShrink(0.f);
    setOptions({});
}

void GalleryView::setPaneWidth(Int32 width) noexcept
{
    const Int32 room { Int32(m_stage.layout().calculatedWidth()) - DESK_GALLERY_IMAGE_MIN - 1 };
    width = std::clamp(width, DESK_PREVIEW_WIDTH_MIN, std::clamp(room, DESK_PREVIEW_WIDTH_MIN, DESK_PREVIEW_WIDTH_MAX));
    m_side.layout().setWidth(width);
    GetDesk()->settings.previewWidth = width;
}

void GalleryView::setOptions(const GalleryViewOptions &options) noexcept
{
    const SkISize cell { options.thumbnails().gridCell() };
    m_options = options;
    m_separator.setVisible(options.previewPane);
    m_side.setVisible(options.previewPane);
    strip.setCellSize(SkSize::Make(cell));
    strip.layout().setHeight(cell.height() + 2 * DESK_GALLERY_PADDING + DESK_GALLERY_BAR_ROOM);
}

void GalleryView::showEntry(const DeskEntry *entry) noexcept
{
    if (!entry)
    {
        image.clear();
        pane.clear();
        return;
    }

    image.setEntry(*entry, m_options.preview);

    if (m_options.previewPane)
        pane.setEntry(*entry, m_options.preview);
}
