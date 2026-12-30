#include <Nodes/FolderItem.h>
#include <CZ/Ream/RImage.h>

// The names over the background chosen (see IconViewOptions::background)
static ItemLabel::Backdrop BackdropOf(const IconViewOptions &options) noexcept
{
    using Background = IconViewOptions::Background;

    if (options.background == Background::Picture && !options.picture.empty())
        return ItemLabel::Backdrop::Picture;

    if (options.background != Background::Color)
        return ItemLabel::Backdrop::Default;

    const float luminance { 0.299f * SkColorGetR(options.color) + 0.587f * SkColorGetG(options.color) + 0.114f * SkColorGetB(options.color) };
    return luminance > 140.f ? ItemLabel::Backdrop::Light : ItemLabel::Backdrop::Dark;
}

FolderItem::FolderItem(const IconViewOptions &options, const DeskEntry &entry, AKNode *parent) noexcept :
    AKContainer(YGFlexDirectionColumn, false, parent),
    m_options(options),
    m_entry(entry)
{
    // Clicks are handled by the window (see FolderWindow::pointerButtonEvent())

    layout().setAlignItems(YGAlignCenter);
    layout().setFlexShrink(0.f);
    iconBox.layout().setAlignItems(YGAlignCenter);
    iconBox.layout().setJustifyContent(YGJustifyCenter);
    iconBox.layout().setFlexShrink(0.f);
    label.layout().setFlexShrink(0.f);

    label.setText(entry.name);
    applyOptions();

    GetDesk()->details->onInfoChanged.subscribe(this, [this](const std::filesystem::path &path){
        if (m_options.itemInfo && path == m_entry.path)
            updateInfo();
    });

    // A cell created empty shows nothing until it's given a file (see FolderWindow)
    if (!entry.path.empty())
    {
        updateImage();
        updateInfo();
    }
}

void FolderItem::setOptions(const IconViewOptions &options) noexcept
{
    if (m_options == options)
        return;

    m_options = options;
    applyOptions();

    if (!m_entry.path.empty())
    {
        updateImage();
        updateInfo();
    }
}

void FolderItem::applyOptions() noexcept
{
    const SkISize cell { m_options.gridCell() };
    const Int32 box { m_options.iconBox() };

    layout().setFlexDirection(m_options.labelRight ? YGFlexDirectionRow : YGFlexDirectionColumn);
    layout().setWidth(cell.width());
    layout().setHeight(cell.height());
    iconBox.layout().setWidth(box);
    iconBox.layout().setHeight(box);
    iconBox.layout().setMargin(YGEdgeBottom, m_options.labelRight ? 0.f : DESK_LABEL_GAP);
    iconBox.layout().setMargin(YGEdgeRight, m_options.labelRight ? DESK_LABEL_GAP : 0.f);
    icon.layout().setWidth(m_options.iconSize);
    icon.layout().setHeight(m_options.iconSize);
    label.setVisible(m_options.label);
    label.setOptions(m_options);
    label.setWidth(m_options.labelWidth(cell));
    label.setBackdrop(BackdropOf(m_options));
    updateSelectionColor();
}

void FolderItem::updateInfo() noexcept
{
    label.setInfo(m_options.itemInfo ? GetDesk()->details->info(m_entry) : std::string {});
}

void FolderItem::setEntry(const DeskEntry &entry) noexcept
{
    // Another file (a cell reused while scrolling) or another type: the image changes
    const bool imageChanged { entry.path != m_entry.path || entry.mimeType != m_entry.mimeType || entry.launcher != m_entry.launcher ||
        entry.modified != m_entry.modified }; // Its thumbnail
    m_entry = entry;
    label.setText(entry.name);
    updateInfo();

    if (imageChanged)
        updateImage();
}

void FolderItem::setSelected(bool selected) noexcept
{
    if (m_selected == selected)
        return;

    m_selected = selected;
    label.setSelected(selected);
    updateSelectionColor();
}

bool FolderItem::isFolder() const noexcept
{
    return m_entry.kind == DeskEntry::Kind::Volume || (!m_entry.launcher && m_entry.mimeType == "inode/directory");
}

void FolderItem::setDimmed(bool dimmed) noexcept
{
    const Float32 opacity { dimmed ? 0.5f : 1.f };
    iconBox.setOpacity(opacity);
    label.setOpacity(opacity);
}

void FolderItem::setDropTarget(bool target) noexcept
{
    if (m_dropTarget == target)
        return;

    m_dropTarget = target;
    updateSelectionColor();
}

void FolderItem::updateSelectionColor() noexcept
{
    CZAdaptiveColor color { SK_ColorTRANSPARENT };

    if (m_selected || m_dropTarget)
        switch (BackdropOf(m_options))
        {
        case ItemLabel::Backdrop::Default: color = DESK_WINDOW_ICON_SELECTION; break;
        case ItemLabel::Backdrop::Light: color = DESK_WINDOW_ICON_SELECTION.light(); break;
        case ItemLabel::Backdrop::Dark: color = DESK_WINDOW_ICON_SELECTION.dark(); break;
        case ItemLabel::Backdrop::Picture: color = DESK_ICON_SELECTION; break;
        }

    iconBox.setBackgroundColor(color);
}

void FolderItem::updateImage() noexcept
{
    // Of another file (a cell reused while scrolling): the previous one's image isn't kept meanwhile
    const bool sameItem { m_imagePath == m_entry.path };
    m_imagePath = m_entry.path;
    icon.setImage(m_image.get(m_entry, m_options.iconSize, m_options.preview), sameItem);
}

bool FolderItem::contains(const SkPoint &pos) const noexcept
{
    return SkRect::Make(iconBox.worldRect()).contains(pos.x(), pos.y()) || nameContains(pos);
}

bool FolderItem::nameContains(const SkPoint &pos) const noexcept
{
    if (!m_options.label)
        return false;

    SkRect text { label.textBounds() };
    text.offset(label.worldRect().x(), label.worldRect().y());
    return text.contains(pos.x(), pos.y());
}
