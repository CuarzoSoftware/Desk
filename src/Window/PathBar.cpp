#include <Window/PathBar.h>
#include <Window/FolderWindow.h>
#include <CZ/AssetBroker/ABCore.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/Core/Events/CZLayoutEvent.h>
#include <CZ/Core/Utils/CZStringUtils.h>
#include <algorithm>
#include <sys/statvfs.h>

namespace fs = std::filesystem;

static constexpr SkScalar PathHeight { 27.f };
static constexpr SkScalar StatusHeight { 25.f };
static constexpr SkScalar FontSize { 12.f };
static constexpr SkScalar ItemWidth { 41.f };      // Without its name
static constexpr SkScalar CharacterWidth { 8.5f }; // About
static constexpr SkScalar MinLabelWidth { 38.f };
static constexpr SkScalar LastMaxPercent { 60.f };

// Whether @p dir is @p root or it's inside of it
static bool IsInsideFolder(const fs::path &dir, const fs::path &root) noexcept
{
    return std::mismatch(root.begin(), root.end(), dir.begin(), dir.end()).first == root.end();
}

static void InitLine(AKSolidColor &line) noexcept
{
    line.setPassive();
    line.layout().setPositionType(YGPositionTypeAbsolute);
    line.layout().setPosition(YGEdgeLeft, 0.f);
    line.layout().setPosition(YGEdgeRight, 0.f);
    line.layout().setPosition(YGEdgeTop, 0.f);
    line.layout().setHeight(1.f);
}

/* ------------------------------------------ Path ------------------------------------------ */

PathBar::Item::Item(AKNode *parent) noexcept : AKRoundSolidColor(0, CZBorderRadius::Make(4), parent)
{
    layout().setFlexDirection(YGFlexDirectionRow);
    layout().setAlignItems(YGAlignCenter);
    layout().setHeight(20.f);
    layout().setPadding(YGEdgeLeft, 4.f);
    icon.setPassive();
    icon.setSizeMode(AKImageFrame::SizeMode::Contain);
    icon.layout().setWidth(DESK_LIST_ICON_SIZE);
    icon.layout().setHeight(DESK_LIST_ICON_SIZE);
    icon.layout().setFlexShrink(0.f);
    icon.layout().setMargin(YGEdgeRight, 5.f);
    label.setPassive();
    label.setFontSize(FontSize);
    label.setTextColor(AKTheme::SecondaryLabel);
    label.setTruncates(true);
    label.layout().setFlexShrink(1.f);
    label.layout().setMinWidth(0.f);
    arrow.setPassive();
    arrow.setColor(AKTheme::SecondaryLabel);
    arrow.layout().setFlexShrink(0.f);
    arrow.layout().setMargin(YGEdgeLeft, 2.f);
    updateShrink();
}

void PathBar::Item::setEntry(const DeskEntry &shown) noexcept
{
    const bool same { entry.path == shown.path && entry.mimeType == shown.mimeType && entry.kind == shown.kind };
    entry = shown;
    label.setText(entry.name);

    if (!same)
        updateImage();
}

void PathBar::Item::updateImage() noexcept
{
    if (auto themed { image.get(entry, DESK_LIST_ICON_SIZE, false) })
        icon.setAsyncImageProvider(ABCore::AsyncSizedProvider(themed), false);
    else
        icon.setImage(nullptr);
}

void PathBar::Item::setLast(bool isLast) noexcept
{
    last = isLast;
    arrow.setVisible(!last);
    layout().setPadding(YGEdgeRight, last ? 4.f : 0.f);
    updateShrink();
}

void PathBar::Item::updateShrink() noexcept
{
    // The last name is the one that matters most
    const bool whole { hovered || last };
    label.setVisible(whole || !compact);
    layout().setFlexShrink(whole ? 0.f : 1.f);
    layout().setMaxWidthPercent(last ? LastMaxPercent : 100.f);
    layout().setMinWidth(last ? ItemWidth : ItemWidth + (label.visible() ? minLabelWidth() : 0.f));
}

SkScalar PathBar::Item::minLabelWidth() const noexcept
{
    const auto characters { std::count_if(entry.name.begin(), entry.name.end(), [](char c) { return (c & 0xC0) != 0x80; }) };
    return std::min(SkScalar(characters) * CharacterWidth, MinLabelWidth);
}

void PathBar::Item::pointerEnterEvent(const CZPointerEnterEvent &e)
{
    AKRoundSolidColor::pointerEnterEvent(e);
    hovered = true;
    updateShrink();
}

void PathBar::Item::pointerLeaveEvent(const CZPointerLeaveEvent &e)
{
    AKRoundSolidColor::pointerLeaveEvent(e);
    hovered = false;
    updateShrink();
}

PathBar::PathBar(AKNode *parent) noexcept :
    AKSolidColor(AKTheme::WindowBackground, parent),
    m_line(AKTheme::Separator, this)
{
    layout().setHeight(PathHeight);
    layout().setFlexShrink(0.f);
    layout().setPadding(YGEdgeTop, 1.f);
    layout().setPadding(YGEdgeHorizontal, 8.f);
    m_row.layout().setFlex(1.f);
    m_row.layout().setAlignItems(YGAlignCenter);
    InitLine(m_line);
}

void PathBar::setPath(const fs::path &dir, const DeskEntry *selected) noexcept
{
    auto *desk { GetDesk() };

    // From the disk it's in, or the trash
    std::vector<DeskEntry> entries;
    const DeskEntry *disk { nullptr };
    const fs::path trash { FolderWindow::Normalized(Desk::TrashDir()) };

    for (const DeskEntry *volume : desk->volumes())
        if (IsInsideFolder(dir, volume->path) && (!disk || volume->path.native().size() > disk->path.native().size()))
            disk = volume;

    for (fs::path at { dir };; at = at.parent_path())
    {
        if (disk && at == disk->path)
        {
            entries.push_back(*disk);
            break;
        }

        std::error_code ec;
        DeskEntry entry { Desk::EntryFor(*desk->xdgkit, fs::directory_entry(at, ec)) };
        entry.name = desk->displayName(at);
        entry.path = at;
        entries.push_back(std::move(entry));

        if (at == trash || !at.has_parent_path() || at.parent_path() == at)
            break;
    }

    std::reverse(entries.begin(), entries.end());
    m_folders = entries.size();

    if (selected)
        entries.push_back(*selected);

    m_items.resize(std::min(m_items.size(), entries.size()));

    for (size_t i = 0; i < entries.size(); i++)
    {
        if (i == m_items.size())
            m_items.emplace_back(std::make_unique<Item>(&m_row));

        m_items[i]->setEntry(entries[i]);
        m_items[i]->setLast(i + 1 == entries.size());
    }

    updateCompact();
}

void PathBar::updateCompact() noexcept
{
    const SkScalar width { m_row.layout().calculatedWidth() };

    // Not laid out yet
    if (!(width > 0.f) || m_items.empty())
        return;

    SkScalar needed { 0.f };

    for (const auto &item : m_items)
        needed += ItemWidth + (item->last ? std::min(CharacterWidth * item->entry.name.size(), width * LastMaxPercent / 100.f - ItemWidth) : item->minLabelWidth());

    for (const auto &item : m_items)
    {
        // The farthest folders first
        item->compact = !item->last && needed > width;

        if (item->compact)
            needed -= item->minLabelWidth();

        item->updateShrink();
    }
}

void PathBar::layoutEvent(const CZLayoutEvent &e)
{
    AKSolidColor::layoutEvent(e);

    if (e.changes.has(CZLayoutChangeSize))
        updateCompact();
}

const PathBar::Item *PathBar::itemAt(const SkPoint &pos) const noexcept
{
    if (!visible() || !SkRect::Make(worldRect()).contains(pos.x(), pos.y()))
        return nullptr;

    for (const auto &item : m_items)
        if (SkRect::Make(item->worldRect()).contains(pos.x(), pos.y()))
            return item.get();

    return nullptr;
}

const DeskEntry *PathBar::entryAt(const SkPoint &pos) const noexcept
{
    const Item *item { itemAt(pos) };
    return item ? &item->entry : nullptr;
}

const fs::path *PathBar::folderAt(const SkPoint &pos) const noexcept
{
    const Item *item { itemAt(pos) };

    for (size_t i = 0; item && i < m_folders && i < m_items.size(); i++)
        if (m_items[i].get() == item)
            return &item->entry.path;

    return nullptr;
}

void PathBar::setDropTarget(const fs::path &dir) noexcept
{
    for (size_t i = 0; i < m_items.size(); i++)
        m_items[i]->setBackgroundColor(!dir.empty() && i < m_folders && m_items[i]->entry.path == dir ?
            CZAdaptiveColor(DESK_WINDOW_ICON_SELECTION) : CZAdaptiveColor(SK_ColorTRANSPARENT));
}

bool PathBar::pressed(const DeskEntry &entry) noexcept
{
    if (m_pressedPath != entry.path && !m_pressedFolder)
        m_doubleClick.reset();

    const bool twice { m_doubleClick.press() }, afterFolder { m_pressedFolder };
    m_pressedPath = entry.path;
    m_pressedFolder = !twice && entry.isFolder();
    return twice ? !afterFolder : entry.isFolder();
}

/* ----------------------------------------- Status ----------------------------------------- */

StatusBar::StatusBar(AKNode *parent) noexcept :
    AKSolidColor(AKTheme::WindowBackground, parent),
    m_line(AKTheme::Separator, this)
{
    layout().setHeight(StatusHeight);
    layout().setFlexShrink(0.f);
    layout().setPadding(YGEdgeTop, 1.f);
    layout().setPadding(YGEdgeHorizontal, 12.f);
    layout().setAlignItems(YGAlignCenter);
    layout().setJustifyContent(YGJustifyCenter);
    InitLine(m_line);
    m_text.setPassive();
    m_text.setFontSize(FontSize);
    m_text.setTextColor(AKTheme::SecondaryLabel);
    m_text.setTruncates(true);
    m_text.layout().setMaxWidthPercent(100.f);
}

void StatusBar::setInfo(size_t items, size_t selected, const fs::path &dir) noexcept
{
    std::string text { selected > 0 ? std::to_string(selected) + " of " + std::to_string(items) + " selected" :
                       items == 1 ? "1 item" : std::to_string(items) + " items" };

    // Not those without a size (e.g. /proc)
    if (struct statvfs disk; statvfs(dir.c_str(), &disk) == 0 && disk.f_blocks > 0)
        text += ", " + CZStringUtils::FormatBytes(UInt64(disk.f_bavail) * disk.f_frsize) + " available";

    m_text.setText(text);
}
