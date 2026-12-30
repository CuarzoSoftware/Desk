#ifndef COLUMNSVIEW_H
#define COLUMNSVIEW_H

#include <Core/Desk.h>
#include <Core/Types.h>
#include <Core/ViewOptions.h>
#include <Nodes/PreviewPane.h>
#include <CZ/AK/Nodes/AKDragHandle.h>
#include <CZ/AK/Nodes/AKListView.h>
#include <CZ/AK/Nodes/AKScroll.h>
#include <CZ/AK/Nodes/AKSolidColor.h>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

class FolderListRow;

/**
 * @brief The column view of a folder window (see FolderWindow), like Finder's: a column of files per
 *        folder, each one inside of the previous one, scrolled sideways if they don't fit.
 *
 * [first folder][the folder selected in it]...[its selection: another folder, or the file's preview]
 *
 * One of the columns is the active one: the keyboard moves its selection, in the accent color (gray
 * in those before it). Its files and its selection are the window's; the others keep theirs here.
 *
 * The line at the right of a column is dragged to resize it (Alt: all of them). A double click makes
 * it as wide as its longest name.
 */
class ColumnsView final : public AKScroll
{
public:
    ColumnsView(AKNode *parent = nullptr) noexcept;
    ~ColumnsView() noexcept;

    class Column final : public AKContainer
    {
    public:
        Column(ColumnsView &view, const std::filesystem::path &dir) noexcept;
        ~Column() noexcept;

        std::filesystem::path dir;

        // Not of the active one (the window has them)
        std::vector<DeskEntry> entries;
        std::unordered_set<std::string> selected;
        std::string lastSelectedKey;

        UInt64 scanId { 0 };    ///< The read in progress (0: none)
        bool stale { false };   ///< Still showing the files of another folder, until dir is read
        Int32 width { DESK_COLUMN_WIDTH };

        AKListView list { this };
        AKSolidColor separator;
        AKDragHandle handle { AKDragHandle::Axis::Horizontal }; ///< Over the line at its right
    };

    /// The files of a column (the window's if it's the active one).
    std::function<const std::vector<DeskEntry> &(const Column &column)> entriesOf;

    /// Shows the file at @p index in a row (its options and its columns are set already).
    std::function<void(const Column &column, FolderListRow &row, size_t index)> bindRow;

    const std::vector<std::unique_ptr<Column>> &columns() const noexcept { return m_columns; }

    /// Another column at the end.
    Column &add(const std::filesystem::path &dir) noexcept;

    /// Only the first @p count columns stay.
    void truncate(size_t count) noexcept;

    void setActive(size_t index) noexcept { m_active = index; }
    size_t active() const noexcept { return m_active; }
    Column &activeColumn() const noexcept { return *m_columns[m_active]; }

    /// The column after the active one (the folder selected), nullptr if there's none.
    Column *child() const noexcept { return m_active + 1 < m_columns.size() ? m_columns[m_active + 1].get() : nullptr; }

    /// The column whose files are under @p pos (surface coordinates), not over a scroll bar or a divider.
    std::optional<size_t> columnAt(const SkPoint &pos) const noexcept;

    /// The column whose divider the pointer is over.
    std::optional<size_t> dividerAtPointer() const noexcept;

    /// Shows @p entry in the last column (nullptr: no preview).
    void showPreview(const DeskEntry *entry, bool thumbnail) noexcept;

    /// Scrolls to the last column, gliding.
    void showEnd() noexcept;

    void setOptions(const ColumnViewOptions &options) noexcept;
    const ListViewOptions &rowOptions() const noexcept { return m_rowOptions; }

    /// The width of the names of @p column (icons included, see DeskListColumns).
    static DeskListColumns RowColumns(const Column &column) noexcept;

    /// As wide as its longest name.
    void rightSize(size_t index) noexcept;
    void rightSizeAll() noexcept;

    /// All of them as wide as the longest name.
    void rightSizeEqually() noexcept;

    /// All the columns are resized to the same width: that of the new ones too (see Settings::columnWidth).
    CZSignal<Int32> onAllResized;

    /// A column has another width.
    CZSignal<> onResized;

    PreviewPane preview { PreviewPane::Style::Column };

private:
    // The columns side by side, at least as wide as the view
    struct Content final : public AKContainer
    {
        Content(ColumnsView &view) noexcept;
        ColumnsView &view;
    protected:
        void layoutEvent(const CZLayoutEvent &e) override;
    };

    Int32 rightWidth(const Column &column) const noexcept;
    Int32 widthAt(size_t index) const noexcept;
    void setWidth(size_t index, Int32 width) noexcept;
    void setAllWidths(Int32 width) noexcept;
    void layoutColumns() noexcept;

    Content m_content { *this };
    std::vector<std::unique_ptr<Column>> m_columns;
    size_t m_active { 0 };
    std::vector<Int32> m_widths; // By position, those resized (0: not)
    ColumnViewOptions m_options;
    ListViewOptions m_rowOptions;
    Int32 m_dragWidth { 0 };     // The column's when its divider was pressed
    bool m_showEnd { false };    // Once laid out
};

#endif // COLUMNSVIEW_H
