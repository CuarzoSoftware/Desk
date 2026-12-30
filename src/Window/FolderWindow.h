#ifndef FOLDERWINDOW_H
#define FOLDERWINDOW_H

#include <Core/Types.h>
#include <Core/ViewOptions.h>
#include <Core/Desk.h>
#include <Nodes/FolderItem.h>
#include <Window/FolderSidebar.h>
#include <Surfaces/ContextMenu.h>
#include <CZ/Marco/Roles/MDialog.h>
#include <CZ/AK/Nodes/AKButton.h>
#include <CZ/Marco/Roles/MToplevel.h>
#include <CZ/AK/Nodes/AKSolidColor.h>
#include <CZ/AK/Nodes/AKGridView.h>
#include <CZ/AK/Nodes/AKListView.h>
#include <CZ/AK/Nodes/AKToolbarButton.h>
#include <Nodes/ViewPopUp.h>
#include <Nodes/FolderListRow.h>
#include <Window/FolderListHeader.h>
#include <Window/ColumnsView.h>
#include <Window/GalleryView.h>
#include <Window/PathBar.h>
#include <Nodes/RenameField.h>
#include <CZ/Marco/MCommands.h>
#include <Nodes/SelectionBox.h>
#include <Nodes/DragStack.h>
#include <Nodes/DragGather.h>
#include <Nodes/OpenZoom.h>
#include <CZ/Marco/Roles/MDND.h>
#include <CZ/Core/CZLinearAnimation.h>
#include <CZ/AK/Nodes/AKText.h>
#include <CZ/AK/Nodes/AKSearchField.h>
#include <CZ/AK/Nodes/AKActivityIndicator.h>
#include <CZ/AK/Effects/AKEdgeShadow.h>
#include <CZ/Core/CZTimer.h>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace CZ { class CZEventSource; }
class FileSearch;

/**
 * @brief A window showing the files of a folder, like a Finder window in icon view.
 *
 * [sidebar (vibrancy, window buttons, Favorites, Locations)][toolbar (back, forward, name, view) / icons]
 *
 * Double clicking a folder (or Ctrl+Down) opens it in the same window, other files open with their
 * default apps. Back and forward go through the folders shown before, like a browser. The folder is
 * watched: the icons follow its changes. If it goes away (deleted, its disk ejected) the window
 * shows the closest folder that still exists.
 *
 * In the list, Shift+click selects the rows from the last one clicked to it, Ctrl+click adds or
 * removes a row. (In the icon view both add or remove an icon, like the desktop.)
 *
 * Keyboard (⌃ = Ctrl): arrows move the selection, Enter or ⌃↓ opens it, ⌃↑ / Backspace goes to the
 * enclosing folder, ⌃[ ⌃] / Alt+←→ go back and forward, ⌃A selects all, Delete or ⌃⌫ moves to the
 * trash, ⌃⇧N creates a folder, ⌃H shows hidden files, ⌃F searches, ⌃N opens another window and ⌃W
 * closes it.
 * ⌃I shows the info of the selected files (of the folder, if there are none: see InfoWindow).
 * ⌃⇧H, ⌃⇧D, ⌃⇧O, ⌃⇧L and ⌃⇧C go to Home, Desktop, Documents, Downloads and the system disk.
 *
 * A file is renamed in place (see RenameField, in both views) with F2, the context menu's Rename,
 * or clicking the name of the only file selected (slowly: not a double click).
 *
 * In the icon view, dragging from the empty space between the icons selects the files the
 * rectangle touches, like the desktop (Ctrl/Shift: adding to the selection). The list has no
 * rubber band: its rows are dragged from anywhere. Scrolling meanwhile extends it, and dragging it near the view's top or bottom edge
 * (or past it) scrolls the view, faster the farther it goes.
 *
 * Files are dragged (drag & drop, like the desktop's icons) from their icon or name (a row of the
 * list from anywhere): into folders
 * and disks (of this or another window, or the desktop), to the desktop or to other apps (as
 * text/uri-list). Several fly to the pointer and stack up with a count. Files dropped here (from
 * other windows, the desktop or other apps) go into the folder or disk under the pointer, or into
 * the folder shown: moved, copied to other disks (see Desk::dropInto()).
 *
 * The files are a model (their entries and the names selected), shown as icons (an AKGridView of
 * FolderItem cells) or as a list (an AKListView of FolderListRow rows, with Finder's columns: Name,
 * Date Modified, Size and Kind), switched from the toolbar like in Finder (the last one chosen is
 * remembered). Both only create the cells in view, so folders with thousands of files scroll as
 * smoothly as small ones. Clicking a column title of the list sorts by it (again: reversed).
 *
 * There are two more views, not in file choosers:
 * - Columns (see ColumnsView): the folder selected is shown in the next column, and so on; a file, in
 *   a preview. Left and right go from column to column. The model is the active column's (m_dir is
 *   its folder), and it's swapped with another one's when that one is clicked (activateColumn()).
 *   The folder shown (folder()) is that of the last column.
 * - Gallery (see GalleryView): the file selected, large, over the thumbnails of all of them. There's
 *   always one selected.
 *
 * Below the files, the route to the folder (see PathBar) and its items and free space (StatusBar),
 * each hidden from the View menu.
 *
 * The search field (⌃F, at the toolbar's right) finds the files of the folder and its subfolders
 * whose names contain what's typed (see FileSearch): they replace the folder's files as they're
 * found, in either view, sorted like them, and act like them (opened, dragged, renamed, trashed...).
 * Clearing the field (or Escape in it) shows the folder again; going to another folder ends the
 * search.
 *
 * In Mode::Picker it's the base of the file chooser (see FilePicker): the same sidebar, toolbar and
 * views, but nothing that changes files (no drag & drop, renaming, trash, cut/copy/paste or context
 * menus besides New Folder and Show Hidden Files), other menus in the menu bar, and a subclass decides
 * which files are shown (showsEntry()), whether several can be selected (allowsMultipleSelection())
 * and what opening the selection does (openSelection()).
 */
class FolderWindow : public MToplevel
{
public:
    /// A file manager window, or the base of a file chooser (see the class description).
    enum class Mode { Browser, Picker };

    FolderWindow(const std::filesystem::path &dir, Mode mode = Mode::Browser) noexcept;
    ~FolderWindow() noexcept;

    Mode mode() const noexcept { return m_mode; }
    bool picker() const noexcept { return m_mode == Mode::Picker; }

    /// The folder shown (as columns, the last one's).
    const std::filesystem::path &folder() const noexcept;

    /// Shows @p dir (recorded in the history: see goBack()). @p inside: it was opened from the one
    /// shown, whose columns stay before its own.
    void go(const std::filesystem::path &dir, bool inside = false) noexcept;

    /// Selects the file named @p name (nothing if it's not here).
    void select(const std::string &name) noexcept;

    /// How folders are compared: absolute, without symlinks, "..", or trailing separators.
    static std::filesystem::path Normalized(const std::filesystem::path &dir) noexcept;
    void goBack() noexcept;
    void goForward() noexcept;
    bool canGoBack() const noexcept { return !m_backStack.empty(); }
    bool canGoForward() const noexcept { return !m_forwardStack.empty(); }

    /// Shows the enclosing folder, selecting the one shown now.
    void goUp() noexcept;

    /* Selection */
    std::vector<const DeskEntry*> selectedEntries() const noexcept;

    /// Selects only the file at @p index (none: nullopt), scrolling to it.
    void selectOnly(std::optional<size_t> index) noexcept;
    void clearSelection() noexcept;

    /// Selects only the files from the anchor (the last one clicked without Shift) to @p index,
    /// like Finder's lists. No anchor: only @p index.
    void selectRange(size_t index) noexcept;
    void selectAll() noexcept;

    /**
     * @brief Opens the selected items.
     *
     * A single folder is shown in this window (in a new one with @p newWindow). Several folders
     * open in their own windows. Files open with their default apps.
     */
    virtual void openSelection(bool newWindow = false) noexcept;
    void trashSelection() noexcept;

    /// The selected files on the clipboard: copied, or moved if @p cut, where they're pasted (see Desk::copyFiles()).
    void copySelection(bool cut) noexcept;

    /// The clipboard's files into the folder shown (see Desk::pasteInto()).
    void paste() noexcept;

    /// Creates a new folder here and selects it, its name ready to be typed (like Finder).
    void newFolder() noexcept;

    /// Whether the trash is shown (not a folder inside it).
    bool showsTrash() const noexcept;

    /// Asks before deleting everything in the trash for good (the Empty button).
    void askEmptyTrash() noexcept;

    /// Shows the info of the selected files (see InfoWindow), or of the folder shown if there are none.
    void infoSelection() noexcept;

    /// Edits the name of the only file selected (see RenameField).
    void renameSelection() noexcept;

    using View = FolderOptions::View;

    /// How the files are shown (never View::Any).
    void setView(View view) noexcept;

    /// The one shown (searching from the columns, a list: see searchFor()).
    View shownView() const noexcept { return m_view; }

    /* How the files are shown (see ViewOptions.h): the folder's own options, else the defaults.
     * Changing them gives the folder its own (only for the view shown). The columns' are the same
     * for every folder. */
    const IconViewOptions &iconOptions() const noexcept { return m_icons; }
    const ListViewOptions &listOptions() const noexcept { return m_list; }
    const ColumnViewOptions &columnOptions() const noexcept { return m_columnOptions; }
    const GalleryViewOptions &galleryOptions() const noexcept { return m_gallery; }

    /// @p save: false while a slider is being dragged.
    void setIconOptions(const IconViewOptions &options, bool save = true) noexcept;
    void setListOptions(const ListViewOptions &options, bool save = true) noexcept;
    void setColumnOptions(const ColumnViewOptions &options, bool save = true) noexcept;
    void setGalleryOptions(const GalleryViewOptions &options, bool save = true) noexcept;

    /// The folder is always shown in @p view (and the folders in it with @p browse).
    void setAlwaysOpen(FolderOptions::View view, bool browse) noexcept;

    /// The options of the view shown are now the defaults, for every folder without its own.
    void useOptionsAsDefaults() noexcept;

    /// The folder, the view or its options changed (see ViewOptionsWindow).
    CZSignal<> onViewChanged;

    using SortColumn = DeskSortColumn;

    /// Sorts the files by @p column (both views).
    void sortBy(SortColumn column, bool ascending) noexcept;
    SortColumn sortColumn() const noexcept { return m_sortColumn; }
    bool sortAscending() const noexcept { return m_sortAscending; }

    /// Finds the files of the folder and its subfolders whose names contain @p query (see the
    /// class description). Empty: shows the folder's files again. As columns, the matches are
    /// shown as a list meanwhile.
    void searchFor(const std::string &query) noexcept;

    /// The text searched (empty: the folder's files are shown).
    const std::string &searchQuery() const noexcept { return m_searchQuery; }
    bool searching() const noexcept { return !m_searchQuery.empty(); }

    /// The path and status bars, shown or not (see Settings::pathBar).
    void showBars() noexcept;

    /// Gives the keyboard to the search field (⌃F).
    void focusSearch() noexcept;

    /// Shows the hidden files (starting with ".") too.
    void setShowsHidden(bool shows) noexcept;
    bool showsHidden() const noexcept { return m_showsHidden; }

    FolderSidebar sidebar { this };

    // Next to the sidebar: a toolbar the window is dragged by and the icons (scrolled).
    struct Content : public AKSolidColor
    {
        Content(AKNode *parent) noexcept;
        AKContainer toolbar { YGFlexDirectionRow, false, this };
        AKToolbarButton back { "chevron_left", &toolbar };
        AKToolbarButton forward { "chevron_right", &toolbar };
        AKText title { "", &toolbar };
        AKContainer toolbarSpacer { YGFlexDirectionRow, false, &toolbar }; // What follows is at the right
        AKButton emptyTrash { "Empty", &toolbar }; // Showing the trash only (see askEmptyTrash())
        ViewPopUp viewSwitch { &toolbar }; // Grid, List...
        AKSearchField searchField { "Search", &toolbar };     // Not in Mode::Picker (see FilePicker)
        AKActivityIndicator searchActivity { 16, &searchField }; // In place of its magnifying glass while searching (see searchFor())
        // List view only: the column titles, scrolled horizontally with the list (in a clipping box)
        AKContainer listHeaderClip { YGFlexDirectionRow, true, this };
        FolderListHeader listHeader { DESK_WINDOW_LIST_INSET, &listHeaderClip };
        // Behind the icons, a color or a picture (see IconViewOptions::background)
        AKSolidColor gridBackground { SK_ColorTRANSPARENT, this };
        AKImageFrame gridPicture { &gridBackground };
        AKGridView grid { this }; // The files' icons (FolderItem cells)
        AKListView list { this }; // The files' rows (FolderListRow cells)
        ColumnsView columns { this };
        GalleryView gallery { this };
        PathBar pathBar { this };     // Below the files in every view, not in Mode::Picker
        StatusBar statusBar { this };
        SelectionBox selectionBox { this }; // Rubber band selection, over the files
        AKEdgeShadow separator { CZEdgeLeft, this }; // Over the sidebar's trailing edge

        // Under the toolbar, above the icons: shown while they're scrolled under it (like Finder)
        AKEdgeShadow toolbarShadow { CZEdgeBottom, this };

        // Over the name being edited (see renameSelection()), one per view
        RenameField gridRenameField { this, RenameField::Style::Grid };
        RenameField listRenameField { this, RenameField::Style::List };
    } content { this };

    /// Its menus in the global menu bar, shown while it's active, and their shortcuts.
    MCommands commands { this };

protected:
    /// Adds the View and Go menus to @p menus (the same in folder windows and file choosers).
    void addViewAndGo(std::vector<MCommands::Menu> &menus) noexcept;

    /// A key of the name being edited (see renameSelection()): typed in it, or the Enter/Escape that
    /// just closed it (the press reaches the window after the field). Not for the window's shortcuts.
    bool renameOwnsKey(const CZKeyboardKeyEvent &e) noexcept;

    /// Whether the file read @p entry is shown (Mode::Picker only: e.g. a file chooser's filters).
    virtual bool showsEntry(const DeskEntry &entry) const noexcept { (void)entry; return true; }

    /// showsEntry() changed: the files already read are shown again (Mode::Picker only).
    void refilter() noexcept;

    /// Whether several files can be selected at once (Ctrl/Shift clicks, the rubber band, ⌃A).
    virtual bool allowsMultipleSelection() const noexcept { return true; }

    /// The selection, the folder or the files shown are about to change (they may not have yet).
    virtual void stateChanged() noexcept;

    /// The files shown (in view order).
    const std::vector<DeskEntry> &entries() const noexcept { return m_entries; }

    /// Whether the previous folder's files are still shown (see m_stale): nothing can be selected.
    bool stale() const noexcept { return m_stale; }

    void layoutEvent(const CZLayoutEvent &e) override;
    void windowStateEvent(const CZWindowStateEvent &e) override;
    void pointerButtonEvent(const CZPointerButtonEvent &e) override;
    void pointerMoveEvent(const CZPointerMoveEvent &e) override;
    void keyboardKeyEvent(const CZKeyboardKeyEvent &e) override;

private:
    Mode m_mode;
    std::vector<DeskEntry> m_read; // Mode::Picker: the files read, those shown or not (see refilter())
    std::unique_ptr<MDialog> m_dialog; // "Are you sure you want to empty the trash?"

    /// Shows @p dir (without recording it), selecting the item @p select if any. @p root: its first
    /// column, if it's inside (none: itself).
    void navigate(const std::filesystem::path &dir, const std::string &select = {}, const std::filesystem::path &root = {}) noexcept;

    // Where back and forward go: a folder and its first column
    struct Place
    {
        std::filesystem::path dir, root;
    };

    Place place() const noexcept { return { folder(), m_columnRoot }; }

    /// Reads the folder again (in the background), then updates the icons (keeping the selection).
    void rescan() noexcept;

    /// The previous folder's files, still shown, are cleared (see m_stale).
    void clearStale() noexcept;

    /// The folder was read: shown (keeping the selection of the files still there).
    void showEntries(std::vector<DeskEntry> &&entries) noexcept;

    /// Matches of the search found (see searchFor()): added to those shown.
    void showMatches(std::vector<DeskEntry> &&matches, bool finished) noexcept;

    /// Searching: the matches that are gone (moved, deleted) are no longer shown (instead of rescan()).
    void pruneMatches() noexcept;

    /// Ends the search (if any) without showing the folder's files again (e.g. going to another one).
    void stopSearch() noexcept;

    /// Hides the selection of the files shown and forgets it (they're about to be replaced).
    void forgetSelection() noexcept;

    /// Shows the activity indicator in the search field instead of its magnifying glass (or back).
    void setSearchActive(bool active) noexcept;

    /// The window's and toolbar's titles: the folder's name (searching: what's searched too).
    void updateTitle() noexcept;

    /// Watches the folder for changes (inotify), and those of the other columns.
    void watch() noexcept;

    /// Some of those watched changed: they're read again.
    void rescanChanged() noexcept;

    /// The folder went away (deleted, its disk ejected...): shows the closest one that exists.
    bool leaveIfGone() noexcept;

    void updateNavigation() noexcept;

    /// The view shown (a list is an AKGridView too): as columns, the active one.
    const AKGridView &view() const noexcept;
    AKGridView &view() noexcept { return const_cast<AKGridView&>(std::as_const(*this).view()); }

    /// Whether its cells are rows (FolderListRow), or icons (FolderItem).
    bool rows() const noexcept { return m_view == View::List || m_view == View::Columns; }

    /// The options of the icons, or of the rows, of the view shown.
    const IconViewOptions &itemOptions() const noexcept { return m_view == View::Gallery ? m_thumbnails : m_icons; }
    const ListViewOptions &rowOptions() const noexcept { return m_view == View::Columns ? content.columns.rowOptions() : m_list; }

    /// Where the view shown is (content coordinates), as its scrolls and columns are now (before they're laid out).
    SkIPoint viewOrigin() const noexcept;

    /* Columns (see ColumnsView) */

    using Column = ColumnsView::Column;

    bool isActive(const Column &column) const noexcept { return !content.columns.columns().empty() && &column == &content.columns.activeColumn(); }

    /// The columns from m_columnRoot to m_dir, the active one. @p fresh: another folder is shown now
    /// (nothing after it).
    void ensureColumns(bool fresh) noexcept;

    /// The keyboard and the selection go to another column: its files are the model now.
    void activateColumn(size_t index) noexcept;

    /// The column of the folder selected (if any) is the active one now.
    void activateChild() noexcept;

    /// Reads the folder of a column which isn't the active one (that's rescan()).
    void scanColumn(Column &column) noexcept;
    void columnRead(Column &column, std::vector<DeskEntry> &&entries) noexcept;

    /// What follows the selection: the next column or the preview, the file shown by the gallery.
    void syncSelection() noexcept;

    /// The path and status bars follow the folder, its files and the selection.
    void updateBars() noexcept;

    /// Searched from the columns: shown again once the search ends.
    void restoreColumns() noexcept;

    void openDividerMenu(size_t column, const CZPointerButtonEvent &event) noexcept;

    /// Shows @p selected on a cell of the view shown.
    void setCellSelected(AKNode &cell, bool selected) noexcept;

    /// Sorts m_entries (see sortBy()).
    void sortEntries() noexcept;
    void sort(std::vector<DeskEntry> &entries) const noexcept;
    void indexEntries() noexcept;

    /// The file whose icon or name is under @p pos (scene coordinates).
    std::optional<size_t> indexAt(const SkPoint &pos) const noexcept;

    /// The file named @p key (its file name).
    std::optional<size_t> indexOf(const std::string &key) const noexcept;

    bool isSelected(size_t index) const noexcept { return index < m_entries.size() && m_selected.contains(m_entries[index].key); }
    void setSelected(size_t index, bool selected) noexcept;

    /// Moves the selection to the neighbor of the last selected item (arrow keys).
    void moveSelection(Int32 dx, Int32 dy) noexcept;

    /// @p pos (scene coordinates) in the view's content (scrolled: where the cells are, see AKGridView::cellRect()).
    SkPoint toViewContent(const SkPoint &pos) const noexcept;

    /// Selects the files the rubber band touches (and those of m_bandBase), and shows it.
    void updateBand() noexcept;
    void endBand() noexcept;

    /// The rubber band's scroll speed (points per second, down positive) for where the pointer is.
    SkScalar bandScrollSpeed() const noexcept;

    /// Scrolls the view while the rubber band is near its edges (see bandScrollSpeed()).
    void bandAutoScroll() noexcept;

    /* Drag & drop */

    /// Starts dragging the selection, grabbed by the file at @p grabbed.
    void startDrag(size_t grabbed) noexcept;
    void endDrag() noexcept;

    // Several: the other icons in view fly to the pointer (see DragGather), then the drag icon
    // becomes the whole stack (like the desktop's, see Background)
    void gatherFinished() noexcept;
    void setDragImage(const std::vector<std::shared_ptr<RImage>> &images, UInt32 count) noexcept;

    void dragOver(MDNDOffer &offer, const SkPoint &pos) noexcept;
    void dropped(MDNDOffer &offer, const SkPoint &pos) noexcept;

    /// The folder or disk a drag over @p pos would drop into, if any.
    const DeskEntry *dropTargetAt(MDNDOffer &offer, const SkPoint &pos) const noexcept;
    void setDropTarget(const std::filesystem::path &path) noexcept;

    /// The folder whose files are under @p pos, where a drag not over one of them would drop.
    const std::filesystem::path *dropFolderAt(const SkPoint &pos) const noexcept;

    /// Hides what shows where a drag would drop (highlighted files and favorites, the favorites' line).
    void clearDropFeedback() noexcept;

    /// Whether the drag is a sidebar favorite being reordered (see FolderSidebar).
    bool reorderingFavorite(MDNDOffer &offer) const noexcept;

    /// Whether the drag carries @p dir's own files only (dropping them there does nothing).
    bool dragsFrom(MDNDOffer &offer, const std::filesystem::path &dir) const noexcept;

    /// The files and apps of the selection about to be opened (not folders): their icons grow in
    /// place while fading out (see OpenZoom), those in view (a few of them at most, it's a hint).
    void animateOpening() noexcept;

    /// Where the icon of @p index is drawn (content coordinates; small in the list).
    SkRect iconRect(size_t index) const noexcept;

    /// The image of @p index's icon (its thumbnail if it's in view with one).
    std::shared_ptr<RImage> iconImage(size_t index) const noexcept;

    /* View options */

    /// Shows the files as the folder shown wants (its own options, else the defaults).
    void applyViewOptions() noexcept;

    /// The view options shown reach the views (@p force: even if they didn't change).
    void applyIcons(const IconViewOptions &options, bool force = false) noexcept;
    void showGridPicture(std::shared_ptr<RImage> picture) noexcept;
    std::shared_ptr<ABRequest> m_pictureRequest; // The grid's background, being loaded
    void applyList(const ListViewOptions &options, bool force = false) noexcept;
    void applyColumnView(const ColumnViewOptions &options, bool force = false) noexcept;
    void applyGallery(const GalleryViewOptions &options, bool force = false) noexcept;

    /// The folder's options in Settings, created if it has none.
    FolderOptions &ownOptions() noexcept;

    /// Whether the folder has its own options for the view shown.
    bool hasOwnOptions() const noexcept;

    /// The sort order of the view shown is shown.
    void applySort() noexcept;

    /// Shows the files in another view, without choosing it (see setView()).
    void showView(View view) noexcept;

    /// The size of the folders shown (see ListViewOptions::calculateSizes): asked for, or forgotten.
    void updateFolderSizes() noexcept;
    void folderSizeChanged(const std::filesystem::path &dir) noexcept;

    /* List columns */

    /// Shows m_columns (header, rows, the list's content width).
    void applyColumns() noexcept;

    /// The name column follows the list's visible width (see Settings::listNameOffset): it grows
    /// and shrinks by as much as the window does. The others keep their widths.
    void layoutNameColumn() noexcept;

    /// The list's visible width (its viewport, not its content: 0 if it isn't known yet).
    SkScalar listViewportWidth() const noexcept;

    /// The rename field of the view shown.
    RenameField &renameField() noexcept { return rows() ? content.listRenameField : content.gridRenameField; }
    const RenameField &renameField() const noexcept { return rows() ? content.listRenameField : content.gridRenameField; }

    /// Where the name of @p index is edited (content coordinates, see renameSelection()): the
    /// label's box (as wide as the cell) or the row's name column.
    SkIRect nameBox(size_t index) const noexcept;

    /// Keeps the name being edited over its row (it moved, e.g. scrolled). Out of view: ended.
    void placeRename() noexcept;

    /// Ends the name being edited, renaming it if possible.
    void endRename() noexcept;

    void openItemsMenu(const CZPointerButtonEvent &event) noexcept;
    void openFolderMenu(const CZPointerButtonEvent &event) noexcept;
    void openPathMenu(const DeskEntry &entry, const CZPointerButtonEvent &event) noexcept;
    void openFavoriteMenu(const std::filesystem::path &folder, const CZPointerButtonEvent &event) noexcept;

    std::filesystem::path m_dir;
    std::filesystem::path m_columnRoot; // The folder of the first column (m_dir or one it's in)
    std::vector<Place> m_backStack, m_forwardStack;
    // The model: the files (in grid order) and the selected ones (by key)
    std::vector<DeskEntry> m_entries;
    std::unordered_map<std::string, size_t> m_indexByKey;
    std::unordered_set<std::string> m_selected;

    // Searching (see searchFor()): the matches are shown instead of the folder's files, keyed by their paths
    std::string m_searchQuery;
    std::unique_ptr<FileSearch> m_search; // In progress
    UInt64 m_searchStartMs { 0 };
    CZTimer m_searchTimer;          // Typing: searched once it pauses (see DESK_SEARCH_DELAY_MS)
    std::filesystem::path m_renamingPath; // The match being renamed (its new key is its file name)

    // Reading (see rescan())
    UInt64 m_scanId { 0 };          // The read in progress (0: none)
    UInt32 m_scanStartMs { 0 };
    std::string m_selectWhenLoaded; // Selected once the folder is read
    bool m_renameWhenLoaded { false }; // And its name edited (a new folder, see newFolder())
    bool m_selectFirstWhenLoaded { false }; // The first one (entered with the keyboard, see activateChild())

    std::string m_lastSelectedKey; // Where the arrow keys move from
    std::string m_anchorKey;       // Where a Shift+click range starts (the list, see selectRange())
    View m_view { View::Icons };
    CZTimer m_syncTimer;           // See syncSelection()
    CZTimer m_barsTimer;           // See updateBars()
    CZTimer m_childTimer;          // Reading the folder selected takes long: the column's previous files go (see Column::stale)
    std::filesystem::path m_syncedDir; // folder() the last time
    size_t m_galleryIndex { 0 };   // The one shown: if it goes away, the next one is
    bool m_columnsAfterSearch { false }; // See restoreColumns()

    // How the files are shown (see applyViewOptions()), and what the user chose for this window: it
    // goes with it from folder to folder (those with their own options have theirs)
    IconViewOptions m_icons;
    ListViewOptions m_list;
    ColumnViewOptions m_columnOptions;
    GalleryViewOptions m_gallery;
    IconViewOptions m_thumbnails { m_gallery.thumbnails() };
    View m_windowView { View::Icons };
    std::optional<std::pair<SortColumn, bool>> m_windowSort;
    bool m_optionsPending { false };  // Another folder: applied once its files are shown
    std::filesystem::path m_optionsDir;                            // The last applied
    View m_optionsView { View::Any }; // And the view it always opens in
    CZTimer m_sizesTimer;             // Folder sizes known: sorted again, once for several

    // The list's columns: the shared ones (Settings::listColumns), with the name's width for this
    // window's width (see layoutNameColumn())
    DeskListColumns m_columns;
    SortColumn m_sortColumn { SortColumn::Name };
    bool m_sortAscending { true };

    UInt64 m_lastClickMs { 0 };
    std::string m_lastClickKey;
    bool m_showsHidden { false };

    Int32 m_inotify { -1 };
    std::unordered_map<Int32, std::filesystem::path> m_watches;
    std::unordered_set<std::string> m_changed; // Folders to read again (see rescanChanged())
    std::shared_ptr<CZEventSource> m_inotifySource;
    CZTimer m_rescanTimer;

    /* Going to another folder, the files of the previous one stay in view (not clickable) until
     * the new one is read: no frame shows an empty window. If reading takes longer than
     * DESK_STALE_VIEW_MS, they're cleared. */
    bool m_stale { false };
    CZTimer m_staleTimer;

    // Rubber band selection: a press that may start one (dragged far enough), and the one in progress
    bool m_bandPossible { false }, m_bandActive { false };
    SkPoint m_bandPressPos {};          // Scene coordinates
    SkPoint m_bandStart {};             // In the view's content (see toViewContent())
    std::unordered_set<std::string> m_bandBase; // Kept selected (Ctrl/Shift)
    CZTimer m_bandScrollTimer;          // Auto-scroll ticks (see bandAutoScroll())
    UInt64 m_bandScrollMs { 0 };        // The last tick
    SkScalar m_bandScrollRest { 0.f };  // Fractions of a point not scrolled yet

    // A press on a file that may start a drag (moved far enough, see pointerMoveEvent())
    std::string m_dragPressKey;
    std::shared_ptr<CZPointerButtonEvent> m_press;
    SkPoint m_pressPos {};
    bool m_selectOnRelease { false }; // Pressed an already selected file: only it selected on release (no drag)

    // Drag & drop (the session and its icon surface are reused)
    std::unique_ptr<MDND> m_dnd;
    std::unique_ptr<FolderItem> m_dndItem;  // What's dragged (one file): a copy of its item
    std::unique_ptr<DragStack> m_dndStack;  // What's dragged (several): their icons stacked, with a count
    std::unique_ptr<DragGather> m_gather;
    std::vector<std::shared_ptr<RImage>> m_dragImages; // Back to front (the grabbed one last)
    std::unordered_set<std::string> m_dragKeys;        // Dimmed meanwhile
    SkIPoint m_grabInIcon {}; // Pointer position within the grabbed icon (at the stack's size)
    std::filesystem::path m_dropTarget; // Folder/disk highlighted as the drop target

    // A rename ended with Enter or Escape: that same key press isn't a shortcut (see renameOwnsKey())
    UInt64 m_renameClosedMs { 0 };
    UInt32 m_renameClosedKey { 0 };

    // Clicking the name of the only file selected renames it, unless a double click follows
    std::string m_pressRenameKey, m_renameCandidate;
    CZTimer m_renameTimer;

    // A click released on a file of the selection selects only it, unless a double click follows
    // (it opens the whole selection, see pointerButtonEvent())
    std::string m_selectOnlyKey;
    CZTimer m_selectOnlyTimer;
    void selectOnlyNow() noexcept;

    std::unique_ptr<ContextMenu> m_menu;

    // Opening animations (see animateOpening()), destroyed once finished
    std::vector<std::unique_ptr<OpenZoom>> m_openZooms;

    /// Its commands (see FolderWindowMenus.cpp). A file chooser's are FilePicker's.
    void makeMenus() noexcept;
};

#endif // FOLDERWINDOW_H
