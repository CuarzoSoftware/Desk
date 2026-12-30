#include <Window/ColumnsView.h>
#include <Core/FolderScanner.h>
#include <Nodes/FolderListRow.h>
#include <CZ/AK/AKDraw.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/Core/CZKeymap.h>
#include <CZ/Core/Events/CZLayoutEvent.h>
#include <algorithm>
#include <cmath>

namespace fs = std::filesystem;

static constexpr Int32 ArrowWidth { 12 }; // The room of the folders' arrow, at the end of the rows

ColumnsView::Content::Content(ColumnsView &view) noexcept : AKContainer(YGFlexDirectionRow, false, &view), view(view)
{
    layout().setWidthPercent(100.f);
    layout().setHeightPercent(100.f);
    layout().setFlexShrink(0.f);

    // AKScroll measures its content through it alone
    enableChildrenClipping(true);
}

void ColumnsView::Content::layoutEvent(const CZLayoutEvent &e)
{
    AKContainer::layoutEvent(e);

    if (!e.changes.has(CZLayoutChangeSize))
        return;

    view.calculateContentBounds();
    view.applyConstraints();

    if (view.m_showEnd)
        view.showEnd();
}

ColumnsView::ColumnsView(AKNode *parent) noexcept : AKScroll(parent)
{
    setKeyboardScrolling(false); // The arrow keys move the selection
    setScrollAxes(true, false);
    setOptions({});
    preview.setParent(&m_content);
    preview.layout().setMinWidth(DESK_PREVIEW_WIDTH);
    preview.setVisible(false);
}

ColumnsView::~ColumnsView() noexcept
{
    m_columns.clear();
}

ColumnsView::Column::Column(ColumnsView &view, const fs::path &dir) noexcept :
    AKContainer(YGFlexDirectionColumn, true),
    dir(dir),
    separator(AKTheme::Separator, this)
{
    layout().setHeightPercent(100.f);
    layout().setFlexShrink(0.f);

    list.setKeyboardScrolling(false);
    list.setScrollAxes(false, true);
    list.setContentPadding(DESK_COLUMN_PADDING);
    list.setRowBackground(AKTheme::WindowBackground);
    list.setRowHeight(view.m_options.rowHeight());
    list.makeCell = []{ return std::make_unique<FolderListRow>(); };
    list.bindCell = [this, &view](AKNode &cell, size_t index){
        auto &row { static_cast<FolderListRow&>(cell) };
        row.setOptions(view.m_rowOptions);
        row.setColumns(RowColumns(*this));
        view.bindRow(*this, row, index);
    };

    separator.setPassive();
    separator.layout().setPositionType(YGPositionTypeAbsolute);
    separator.layout().setPosition(YGEdgeRight, 0.f);
    separator.layout().setPosition(YGEdgeTop, 0.f);
    separator.layout().setPosition(YGEdgeBottom, 0.f);
    separator.layout().setWidth(1.f);

    handle.layout().setPositionType(YGPositionTypeAbsolute);
    handle.layout().setPosition(YGEdgeTop, 0.f);
    handle.layout().setPosition(YGEdgeBottom, 0.f);
    handle.layout().setWidth(AKDragHandle::Thickness);
}

ColumnsView::Column::~Column() noexcept
{
    if (scanId && GetDesk()->scanner)
        GetDesk()->scanner->cancel(scanId);
}

ColumnsView::Column &ColumnsView::add(const fs::path &dir) noexcept
{
    const size_t index { m_columns.size() };
    auto &column { *m_columns.emplace_back(std::make_unique<Column>(*this, dir)) };
    column.insertBefore(&preview);

    column.handle.onBegin.subscribe(&column.handle, [this, index]{ m_dragWidth = m_columns[index]->width; });
    column.handle.onDrag.subscribe(&column.handle, [this, index](SkScalar delta){
        const Int32 width { m_dragWidth + Int32(std::lround(delta)) };

        // Alt: all of them
        if (CZKeymap::AltHeld())
            setAllWidths(width);
        else
            setWidth(index, width);
    });
    column.handle.onEnd.subscribe(&column.handle, [this]{
        if (CZKeymap::AltHeld() && !m_columns.empty())
            onAllResized.notify(m_columns.front()->width);
    });
    column.handle.onReset.subscribe(&column.handle, [this, index]{ rightSize(index); });

    layoutColumns();
    showEnd();
    return column;
}

void ColumnsView::truncate(size_t count) noexcept
{
    if (count >= m_columns.size())
        return;

    m_columns.resize(count);
    m_active = std::min(m_active, count == 0 ? 0 : count - 1);
    layoutColumns();
}

Int32 ColumnsView::widthAt(size_t index) const noexcept
{
    return index < m_widths.size() && m_widths[index] > 0 ? m_widths[index] : GetDesk()->settings.columnWidth;
}

void ColumnsView::setWidth(size_t index, Int32 width) noexcept
{
    if (index >= m_widths.size())
        m_widths.resize(index + 1, 0);

    m_widths[index] = std::clamp(width, DESK_COLUMN_WIDTH_MIN, DESK_COLUMN_WIDTH_MAX);
    layoutColumns();
}

void ColumnsView::setAllWidths(Int32 width) noexcept
{
    m_widths.assign(std::max(m_widths.size(), m_columns.size()), std::clamp(width, DESK_COLUMN_WIDTH_MIN, DESK_COLUMN_WIDTH_MAX));
    layoutColumns();
}

DeskListColumns ColumnsView::RowColumns(const Column &column) noexcept
{
    DeskListColumns columns;
    columns.name = std::max(1, column.width - 2 * DESK_COLUMN_PADDING - 2 * DESK_LIST_PADDING - ArrowWidth);
    columns.showDate = columns.showSize = columns.showKind = false;
    return columns;
}

void ColumnsView::layoutColumns() noexcept
{
    Int32 x { 0 };
    bool resized { false };

    for (size_t i = 0; i < m_columns.size(); i++)
    {
        Column &column { *m_columns[i] };

        if (const Int32 width { widthAt(i) }; width != column.width || column.layout().width().value != width)
        {
            column.width = width;
            column.layout().setWidth(width);
            resized = true;

            for (const auto &[index, cell] : column.list.visibleCells())
                static_cast<FolderListRow*>(cell)->setColumns(RowColumns(column));
        }

        // Half over the next column: above all of them
        x += column.width;
        column.handle.setParent(&m_content);
        column.handle.layout().setPosition(YGEdgeLeft, x - AKDragHandle::Thickness / 2.f);
    }

    m_content.layout().setMinWidth(x + (preview.visible() ? DESK_PREVIEW_WIDTH : 0));

    if (resized)
        onResized.notify();
}

void ColumnsView::showPreview(const DeskEntry *entry, bool thumbnail) noexcept
{
    const bool wasVisible { preview.visible() };

    if (entry)
        preview.setEntry(*entry, thumbnail);
    else
        preview.clear();

    if (wasVisible == (entry != nullptr))
        return;

    preview.setVisible(entry != nullptr);
    layoutColumns();

    if (entry)
        showEnd();
}

void ColumnsView::showEnd() noexcept
{
    // The content as wide as it will be first (see Content::layoutEvent())
    // Never laid out, its size is NaN
    const SkScalar view { layout().calculatedWidth() };
    const SkScalar width { std::max(m_content.layout().minWidth().value, view) };
    m_showEnd = !(view > 0.f) || !(std::abs(m_content.layout().calculatedWidth() - width) <= 1.f);

    if (!m_showEnd)
        glideTo(view - width, 0.f);
}

std::optional<size_t> ColumnsView::columnAt(const SkPoint &pos) const noexcept
{
    if (!SkRect::Make(worldRect()).contains(pos.x(), pos.y()) || horizontalBar().hasPointerFocus() || dividerAtPointer())
        return std::nullopt;

    for (size_t i = 0; i < m_columns.size(); i++)
        if (const auto &list { m_columns[i]->list }; SkRect::Make(list.worldRect()).contains(pos.x(), pos.y()))
            return list.verticalBar().hasPointerFocus() ? std::nullopt : std::optional<size_t>(i);

    return std::nullopt;
}

std::optional<size_t> ColumnsView::dividerAtPointer() const noexcept
{
    for (size_t i = 0; i < m_columns.size(); i++)
        if (m_columns[i]->handle.hasPointerFocus())
            return i;

    return std::nullopt;
}

void ColumnsView::setOptions(const ColumnViewOptions &options) noexcept
{
    m_options = options;
    m_rowOptions = options.rows();

    for (auto &column : m_columns)
    {
        column->list.setRowHeight(options.rowHeight());
        column->list.reloadItems();
    }
}

/* ---------------------------------------- Right size ---------------------------------------- */

Int32 ColumnsView::rightWidth(const Column &column) const noexcept
{
    // Only the longest ones are measured
    std::vector<const std::string*> names;

    for (const DeskEntry &entry : entriesOf(column))
        names.emplace_back(&entry.name);

    const size_t count { std::min<size_t>(names.size(), 40) };
    std::partial_sort(names.begin(), names.begin() + count, names.end(), [](const std::string *a, const std::string *b){ return a->size() > b->size(); });

    const SkFont font { AKDraw::Font(m_options.textSize) };
    SkScalar longest { 0.f };

    for (size_t i = 0; i < count; i++)
        longest = std::max(longest, AKDraw::TextWidth(*names[i], font));

    // What isn't the name (see RowColumns() and FolderListRow), and some room
    const Int32 rest { column.width - RowColumns(column).name + m_rowOptions.iconSize + DESK_LIST_GAP + 6 };
    return std::clamp(Int32(std::ceil(longest)) + rest, DESK_COLUMN_WIDTH_MIN, DESK_COLUMN_WIDTH_MAX);
}

void ColumnsView::rightSize(size_t index) noexcept
{
    if (index < m_columns.size())
        setWidth(index, rightWidth(*m_columns[index]));
}

void ColumnsView::rightSizeAll() noexcept
{
    for (size_t i = 0; i < m_columns.size(); i++)
        rightSize(i);
}

void ColumnsView::rightSizeEqually() noexcept
{
    Int32 width { 0 };

    for (const auto &column : m_columns)
        width = std::max(width, rightWidth(*column));

    if (width == 0)
        return;

    setAllWidths(width);
    onAllResized.notify(m_columns.front()->width);
}
