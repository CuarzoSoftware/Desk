#include <Nodes/FolderListRow.h>
#include <CZ/AssetBroker/ABCore.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/Core/Events/CZWindowStateEvent.h>
#include <CZ/Core/Utils/CZStringUtils.h>
#include <CZ/Ream/RImage.h>

FolderListRow::FolderListRow(AKNode *parent) noexcept :
    AKRoundSolidColor(0, CZBorderRadius::Make(5), parent)
{
    // Clicks are handled by the window (see FolderWindow::pointerButtonEvent())
    layout().setFlexDirection(YGFlexDirectionRow);
    layout().setAlignItems(YGAlignCenter);
    layout().setPadding(YGEdgeHorizontal, DESK_LIST_PADDING);
    layout().setGap(YGGutterColumn, DESK_LIST_GAP);

    icon.setPassive();
    icon.layout().setWidth(DESK_LIST_ICON_SIZE);
    icon.layout().setHeight(DESK_LIST_ICON_SIZE);
    icon.layout().setFlexShrink(0.f);
    icon.setSizeMode(AKImageFrame::SizeMode::Contain); // Thumbnails aren't square

    // Fixed widths (the header's, see setColumns()), the rest of the row empty; each one clips its text
    for (AKContainer *box : { &nameBox, &dateBox, &sizeBox, &kindBox })
    {
        box->setPassive();
        box->enableChildrenClipping(true);
        box->layout().setAlignItems(YGAlignCenter);
        box->layout().setHeightPercent(100.f);
        box->layout().setFlexShrink(0.f);
    }

    setColumns(DeskListColumns {});

    sizeBox.layout().setJustifyContent(YGJustifyFlexEnd); // Sizes line up on the right

    // Like the header's titles: their text after the divider at their left edge (see FolderListHeader)
    dateBox.layout().setPadding(YGEdgeLeft, DESK_LIST_TEXT_INSET);
    kindBox.layout().setPadding(YGEdgeLeft, DESK_LIST_TEXT_INSET);
    sizeBox.layout().setPadding(YGEdgeRight, 16.f);

    for (AKText *text : { &name, &date, &size, &kind })
    {
        text->setPassive();
        text->setFontSize(DESK_LIST_FONT_SIZE);
        text->layout().setFlexShrink(0.f);
    }

    // Long names end with "…" (as wide as their column)
    name.setTruncates(true);
    name.layout().setFlexShrink(1.f);

    arrow.setPassive();
    arrow.setVisible(false);
    arrow.layout().setPositionType(YGPositionTypeAbsolute);
    arrow.layout().setPosition(YGEdgeRight, 2.f);

    updateColors();
}

void FolderListRow::setArrow(bool shown) noexcept
{
    arrow.setVisible(shown);
}

void FolderListRow::setEmphasized(bool emphasized) noexcept
{
    if (m_emphasized == emphasized)
        return;

    m_emphasized = emphasized;
    updateColors();
}

void FolderListRow::setColumns(const DeskListColumns &columns) noexcept
{
    m_columns = columns;

    // Unchanged values don't lay the row out again. The name column includes the icon.
    nameBox.layout().setWidth(std::max(1, columns.name - m_options.iconSize - DESK_LIST_GAP));
    dateBox.layout().setWidth(columns.date);
    sizeBox.layout().setWidth(columns.size);
    kindBox.layout().setWidth(columns.kind);
    dateBox.setVisible(columns.showDate);
    sizeBox.setVisible(columns.showSize);
    kindBox.setVisible(columns.showKind);
}

void FolderListRow::setOptions(const ListViewOptions &options) noexcept
{
    if (options == m_options)
        return;

    m_options = options;
    icon.setVisible(options.iconSize > 0);
    icon.layout().setWidth(options.iconSize);
    icon.layout().setHeight(options.iconSize);

    for (AKText *text : { &name, &date, &size, &kind })
        text->setFontSize(options.textSize);

    setColumns(m_columns);

    if (m_entry.path.empty())
        return;

    updateTexts();
    updateImage();
}

void FolderListRow::updateTexts() noexcept
{
    name.setText(m_entry.name);
    date.setText(Desk::FormatDate(m_entry.modified, m_options.relativeDates));
    const bool folder { m_entry.kind == DeskEntry::Kind::Volume || m_entry.mimeType == "inode/directory" };
    size.setText(folder && !m_entry.sized ? "--" : CZStringUtils::FormatBytes(m_entry.size));
    kind.setText(m_entry.kindTitle());
}

void FolderListRow::updateImage() noexcept
{
    const bool sameItem { m_imagePath == m_entry.path };
    m_imagePath = m_entry.path;
    auto image { m_image.get(m_entry, m_options.iconSize, m_options.preview) };

    if (image && m_image.isThumbnail())
        icon.setImage(image);
    else if (image) // The themed icon at the exact size it's drawn at (through the AssetBroker, see Assets)
        icon.setAsyncImageProvider(ABCore::AsyncSizedProvider(image), sameItem);
    else
        icon.setImage(nullptr);
}

void FolderListRow::setEntry(const DeskEntry &entry) noexcept
{
    const bool imageChanged { entry.path != m_entry.path || entry.mimeType != m_entry.mimeType || entry.launcher != m_entry.launcher ||
        entry.modified != m_entry.modified }; // Its thumbnail
    m_entry = entry;
    updateTexts();

    if (imageChanged)
        updateImage();
}

bool FolderListRow::nameContains(const SkPoint &pos) const noexcept
{
    // The name's text, as far as its column shows it
    SkIRect text { name.worldRect() };

    if (!text.intersect(nameBox.worldRect()))
        text.setEmpty();

    return SkRect::Make(icon.worldRect()).contains(pos.x(), pos.y()) || SkRect::Make(text).contains(pos.x(), pos.y());
}

void FolderListRow::setSelected(bool selected) noexcept
{
    if (m_selected == selected)
        return;

    m_selected = selected;
    updateColors();
}

void FolderListRow::windowStateEvent(const CZWindowStateEvent &e)
{
    AKRoundSolidColor::windowStateEvent(e);
    updateColors();
}

void FolderListRow::setDimmed(bool dimmed) noexcept
{
    const Float32 opacity { dimmed ? 0.5f : 1.f };

    icon.setOpacity(opacity);

    for (AKText *text : { &name, &date, &size, &kind })
        text->setOpacity(opacity);
}

void FolderListRow::setDropTarget(bool target) noexcept
{
    if (m_dropTarget == target)
        return;

    m_dropTarget = target;
    updateColors();
}

void FolderListRow::updateColors() noexcept
{
    const bool highlighted { m_selected || m_dropTarget };
    const bool emphasized { highlighted && m_emphasized && activated() };

    // Like Finder: the accent color while the window is active, gray otherwise
    if (!highlighted)
        setBackgroundColor(SK_ColorTRANSPARENT);
    else if (emphasized)
        setBackgroundColor(AKTheme::SelectedContentBackground);
    else
        setBackgroundColor(AKTheme::UnemphasizedSelectedContentBackground);

    name.setTextColor(emphasized ? AKTheme::White : AKTheme::Label);
    arrow.setColor(emphasized ? AKTheme::White : AKTheme::SecondaryLabel);

    for (AKText *text : { &date, &size, &kind })
        text->setTextColor(emphasized ? AKTheme::White : AKTheme::SecondaryLabel);
}
