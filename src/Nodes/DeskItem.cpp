#include <Nodes/DeskItem.h>
#include <Core/Desk.h>
#include <CZ/Ream/RImage.h>

DeskItem::DeskItem(const DeskEntry &entry, const IconOptions &options, AKNode *parent) noexcept :
    AKContainer(YGFlexDirectionColumn, false, parent),
    m_entry(entry),
    m_options(options)
{
    // Only the icon and the label's text take input (see updateLabelInput()).
    setPassive();

    layout().setPositionType(YGPositionTypeAbsolute);
    layout().setAlignItems(YGAlignCenter);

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

    // Loaded in the background
    GetDesk()->assets.onIconReady.subscribe(this, [this]{
        if (m_waitingIcon)
            updateImage();
    });
}

void DeskItem::setEntry(const DeskEntry &entry) noexcept
{
    const bool imageChanged { entry.mimeType != m_entry.mimeType || entry.launcher != m_entry.launcher ||
        entry.modified != m_entry.modified }; // Its thumbnail
    m_entry = entry;
    label.setText(entry.name);
    updateInfo();

    if (imageChanged)
        updateImage();
}

void DeskItem::setOptions(const IconOptions &options) noexcept
{
    if (m_options == options)
        return;

    m_options = options;
    applyOptions();
}

void DeskItem::applyOptions() noexcept
{
    const SkISize cell { m_options.cell() };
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
    label.setOptions(m_options);
    label.setWidth(m_options.labelWidth(cell));
    updateInfo();
    updateImage();
}

void DeskItem::updateInfo() noexcept
{
    label.setInfo(m_options.itemInfo ? GetDesk()->details->info(m_entry) : std::string {});
    updateLabelInput();
}

void DeskItem::setSelected(bool selected) noexcept
{
    if (m_selected == selected)
        return;

    m_selected = selected;
    iconBox.setBackgroundColor(selected || m_dropTarget ? DESK_ICON_SELECTION : 0x00000000);
    label.setSelected(selected);
    updateLabelInput();
}

void DeskItem::setDimmed(bool dimmed) noexcept
{
    icon.setOpacity(dimmed ? 0.5f : 1.f);
    iconBox.setOpacity(dimmed ? 0.5f : 1.f);
    label.setOpacity(dimmed ? 0.5f : 1.f);
}

bool DeskItem::acceptsDrops() const noexcept
{
    return m_entry.kind == DeskEntry::Kind::Volume ||
           (!m_entry.launcher && m_entry.mimeType == "inode/directory");
}

void DeskItem::setDropTarget(bool target) noexcept
{
    if (m_dropTarget == target)
        return;

    m_dropTarget = target;
    iconBox.setBackgroundColor(m_selected || target ? DESK_ICON_SELECTION : 0x00000000);
    updateImage();
}

void DeskItem::updateImage() noexcept
{
    auto &assets { GetDesk()->assets };
    m_waitingIcon = false;

    // A folder about to receive a drop opens, like in Finder.
    if (m_dropTarget && m_entry.kind == DeskEntry::Kind::File)
    {
        if (auto open { assets.openFolderIcon() })
        {
            icon.setImage(open, true);
            return;
        }

        m_waitingIcon = true;
    }

    if ((m_options.preview || Assets::HasLogo(m_entry.mimeType)) && m_entry.kind == DeskEntry::Kind::File && !m_entry.launcher && Assets::HasPreview(m_entry.mimeType))
    {
        // Thumbnails are loaded at 2x so they stay sharp on HiDPI screens (a smaller one it had meanwhile).
        auto thumb { assets.thumbnail(m_entry.path, m_options.iconSize * 2, m_entry.mimeType) };

        if (!thumb)
            thumb = assets.cachedThumbnail(m_entry.path);

        if (thumb)
        {
            icon.setImage(thumb, true);
            return;
        }
    }

    const auto image { assets.icon(m_entry) };
    m_waitingIcon |= !image;

    // Meanwhile it keeps the one it had, if any
    if (image || !icon.image())
        icon.setImage(image, true);
}

void DeskItem::thumbnailReady(const std::string &path) noexcept
{
    if (m_entry.path.string() == path)
        updateImage();
}

void DeskItem::updateLabelInput() noexcept
{
    const SkRect text { label.textBounds() };
    const SkRegion region { text.roundOut() };
    label.setInputRegion(&region);
}

SkRect DeskItem::labelRect() const noexcept
{
    SkRect text { label.textBounds() };
    text.offset(label.worldRect().x(), label.worldRect().y());
    return text;
}
