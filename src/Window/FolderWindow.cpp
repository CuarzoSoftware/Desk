#include <CZ/Core/CZMouseSettings.h>
#include <Window/FolderWindow.h>
#include <Core/Log.h>
#include <Core/Archiver.h>
#include <Core/FolderScanner.h>
#include <Core/FileSearch.h>
#include <CZ/AK/AKApp.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/Core/CZKeymap.h>
#include <CZ/Core/CZTime.h>
#include <CZ/Core/CZEventSource.h>
#include <CZ/Core/Events/CZPointerButtonEvent.h>
#include <CZ/Core/Events/CZKeyboardKeyEvent.h>
#include <CZ/Core/Events/CZLayoutEvent.h>
#include <CZ/Core/Events/CZWindowStateEvent.h>
#include <CZ/Core/Events/CZPointerMoveEvent.h>
#include <CZ/Core/CZEase.h>
#include <CZ/XDG/XDGUri.h>
#include <CZ/Marco/MDNDOffer.h>
#include <CZ/Ream/RImage.h>
#include <CZ/XDG/XDGDesktopEntry.h>
#include <linux/input-event-codes.h>
#include <sys/inotify.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <strings.h>
#include <tuple>

namespace fs = std::filesystem;

FolderWindow::FolderWindow(const fs::path &dir, Mode mode) noexcept : m_mode(mode)
{
    setColor(CZAdaptiveColor(0)); // Transparent: the sidebar shows the background blur
    layout().setFlexDirection(YGFlexDirectionRow);
    layout().setWidth(DESK_WINDOW_WIDTH);
    layout().setHeight(DESK_WINDOW_HEIGHT);
    setMinSize(SkISize::Make(Int32(sidebar.minWidth()) + DESK_WINDOW_MIN_CONTENT_WIDTH, DESK_WINDOW_MIN_HEIGHT));
    setKeyboardFocusable(true); // Takes the keyboard when clicked (see pointerButtonEvent())

    sidebar.onFolderClicked.subscribe(this, [this](const fs::path &folder){ go(folder); });
    content.back.onClick.subscribe(this, [this](const auto &){ goBack(); });
    content.forward.onClick.subscribe(this, [this](const auto &){ goForward(); });

    m_rescanTimer.setCallback([this](CZTimer*){ rescanChanged(); });
    m_syncTimer.setCallback([this](CZTimer*){ syncSelection(); });
    m_barsTimer.setCallback([this](CZTimer*){ updateBars(); });
    showBars();
    m_childTimer.setCallback([this](CZTimer*){
        if (Column *child { content.columns.child() }; child && child->stale)
        {
            child->stale = false;
            child->entries.clear();
            child->list.setItemCount(0);
        }
    });
    m_staleTimer.setCallback([this](CZTimer*){ clearStale(); });
    m_bandScrollTimer.setCallback([this](CZTimer*){ bandAutoScroll(); });
    content.selectionBox.setWindowColors();

    // The search field (a file chooser has its own, see FilePicker)
    m_searchTimer.setCallback([this](CZTimer*){ searchFor(content.searchField.text()); });

    if (picker())
    {
        content.searchField.setVisible(false);
        content.viewSwitch.setBasic();
    }
    else
    {
        // Typing: searched once it pauses. Cleared: the folder's files right away
        content.searchField.onTextChanged.subscribe(this, [this](const std::string &text){
            if (text.empty())
                searchFor({});
            else
                m_searchTimer.start(DESK_SEARCH_DELAY_MS);
        });

        // Enter: now
        content.searchField.onSubmit.subscribe(this, [this](const std::string &text){ searchFor(text); });
    }

    // Files dragged over the window (from it, other windows, the desktop or other apps). Not
    // into a file chooser
    if (!picker())
    {
        onDNDEnter.subscribe(this, [this](MDNDOffer &offer, const SkPoint &pos){ dragOver(offer, pos); });
        onDNDMotion.subscribe(this, [this](MDNDOffer &offer, const SkPoint &pos){ dragOver(offer, pos); });
        onDNDDrop.subscribe(this, [this](MDNDOffer &offer, const SkPoint &pos){ dropped(offer, pos); });
        onDNDLeave.subscribe(this, [this](MDNDOffer &){ clearDropFeedback(); });
    }

    m_selectOnlyTimer.setCallback([this](CZTimer*){ selectOnlyNow(); });

    // A slow second click on a name (see pointerButtonEvent())
    m_renameTimer.setCallback([this](CZTimer*){
        const std::string key { std::move(m_renameCandidate) };
        m_renameCandidate.clear();

        if (m_selected.size() == 1 && m_selected.contains(key))
            renameSelection();
    });

    // Renamed: selected again once the folder is read
    for (RenameField *field : { &content.gridRenameField, &content.listRenameField })
    {
        field->onRenamed = [this](const std::string &key){
            const fs::path from { std::exchange(m_renamingPath, {}) };

            // A match (in some folder): its entry replaced, still shown (like Finder)
            if (searching() && !from.empty())
            {
                const auto index { indexOf(from.string()) };

                if (!index)
                    return;

                std::error_code ec;
                const fs::path to { from.parent_path() / key };
                const fs::directory_entry file { to, ec };
                DeskEntry entry { Desk::EntryFor(*GetDesk()->xdgkit, file) };
                entry.key = to.string();
                m_selected.erase(from.string());
                m_entries[*index] = std::move(entry);
                sortEntries();
                view().reloadItems();
                selectOnly(indexOf(to.string()));
                return;
            }

            m_selectWhenLoaded = key;
            rescan();
        };

        // Enter and Escape: the key press reaches the window too (after the field closed), see renameOwnsKey()
        field->editor.onSubmit.subscribe(this, [this]{ m_renameClosedMs = CZTime::Ms(); m_renameClosedKey = KEY_ENTER; });
        field->editor.onCancel.subscribe(this, [this]{ m_renameClosedMs = CZTime::Ms(); m_renameClosedKey = KEY_ESC; });
    }

    // Scrolled: the name being edited and the rubber band follow
    for (AKGridView *v : { &content.grid, static_cast<AKGridView*>(&content.list), &content.gallery.strip })
        v->onOffsetChanged.subscribe(this, [this]{
            placeRename();

            if (m_bandActive)
                updateBand();
        });

    // The column titles follow the list horizontally
    content.list.setKeyboardScrolling(false); // The arrow keys move the selection
    content.grid.setKeyboardScrolling(false);
    content.list.onOffsetChanged.subscribe(this, [this]{
        content.listHeader.layout().setPosition(YGEdgeLeft, content.list.offsetX());
    });

    // The icons and the gallery's thumbnails: cells bound to the files in view
    for (AKGridView *v : { &content.grid, &content.gallery.strip })
    {
        v->makeCell = [this]{ return std::make_unique<FolderItem>(itemOptions()); };
        v->bindCell = [this](AKNode &cell, size_t index){
            auto &item { static_cast<FolderItem&>(cell) };
            item.setOptions(itemOptions());
            item.setEntry(m_entries[index]);
            item.setSelected(isSelected(index));

            // Dragged (see startDrag()) or a drop target
            const std::string &key { m_entries[index].key };
            item.setDimmed(m_dragKeys.contains(key));
            item.setDropTarget(m_entries[index].path == m_dropTarget);

            // Its name being edited: the field is over it (see renameSelection())
            const auto &field { content.gridRenameField };
            item.label.setOpacity(field.active() && field.key() == key ? 0.f : 1.f);
        };
    }

    // The rows: cells bound to the files in view
    content.list.makeCell = []{ return std::make_unique<FolderListRow>(); };
    content.list.bindCell = [this](AKNode &cell, size_t index){
        auto &row { static_cast<FolderListRow&>(cell) };
        row.setOptions(m_list);
        row.setColumns(m_columns);
        row.setEntry(m_entries[index]);
        row.setSelected(isSelected(index));
        row.setDimmed(m_dragKeys.contains(m_entries[index].key));
        row.setDropTarget(m_entries[index].path == m_dropTarget);
    };

    // The columns' rows
    content.columns.entriesOf = [this](const Column &column) -> const std::vector<DeskEntry>& {
        return isActive(column) ? m_entries : column.entries;
    };
    content.columns.bindRow = [this](const Column &column, FolderListRow &row, size_t index){
        const bool active { isActive(column) };
        const DeskEntry &entry { (active ? m_entries : column.entries)[index] };
        row.setEntry(entry);
        row.setArrow(entry.isFolder());
        row.setEmphasized(active);
        row.setSelected((active ? m_selected : column.selected).contains(entry.key));
        row.setDimmed(m_dragKeys.contains(entry.key) && active);
        row.setDropTarget(entry.path == m_dropTarget);
    };
    content.columns.onOffsetChanged.subscribe(this, [this]{ placeRename(); });
    content.columns.onResized.subscribe(this, [this]{ placeRename(); });
    content.columns.onAllResized.subscribe(this, [](Int32 width){
        GetDesk()->settings.columnWidth = width;
        GetDesk()->saveSettings();
    });

    content.viewSwitch.onSelected.subscribe(this, [this](size_t index){ setView(ViewPopUp::ViewAt(index)); });
    content.emptyTrash.onClick.subscribe(this, [this](const auto &){ askEmptyTrash(); });

    auto *desk { GetDesk() };

    // The list's columns: resized from the header of any window, shown by all (the name's as a
    // share of each window's width, see layoutNameColumn())
    m_columns = desk->settings.listColumns;
    applyColumns();
    content.listHeader.onColumnsResized.subscribe(this, [this](const DeskListColumns &columns, bool done){
        auto *desk { GetDesk() };
        m_columns = columns;

        // The name keeps this width, then follows the window's width (see layoutNameColumn())
        if (const SkScalar viewport { listViewportWidth() }; viewport > 0.f)
            desk->settings.listNameOffset = columns.name - Int32(std::lround(viewport));

        desk->settings.listColumns = columns;
        applyColumns();
        desk->onListColumnsChanged.notify();

        if (done)
            desk->saveSettings();
    });
    desk->onListColumnsChanged.subscribe(this, [this]{
        const auto &shared { GetDesk()->settings.listColumns };
        m_columns.date = shared.date;
        m_columns.size = shared.size;
        m_columns.kind = shared.kind;
        layoutNameColumn();
        applyColumns();
    });

    // How the files are shown: the view chosen last (a folder may have its own), with the options
    // of the folder. A file chooser's are always the original ones (and only icons or a list)
    m_windowView = desk->settings.view;

    if (picker())
        m_windowView = m_windowView == View::Icons || m_windowView == View::Gallery ? View::Icons : View::List;

    applyIcons(m_icons, true);
    applyList(m_list, true);
    applyColumnView(m_columnOptions, true);
    applyGallery(m_gallery, true);
    showView(m_windowView);
    applySort();
    m_sizesTimer.setCallback([this](CZTimer*){
        if (m_sortColumn != SortColumn::Size || m_stale)
            return;

        sortEntries();
        view().reloadItems();
        placeRename();
    });

    if (!picker())
    {
        desk->onViewOptionsChanged.subscribe(this, [this]{
            if (!m_optionsPending)
                applyViewOptions();
        });
        desk->details->onSizeChanged.subscribe(this, [this](const fs::path &path){ folderSizeChanged(path); });
    }

    // Disks ejected (its folder may be gone)
    desk->onEntriesChanged.subscribe(this, [this]{ leaveIfGone(); });

    m_inotify = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);

    if (m_inotify >= 0)
        // Owned by the source: closed once the CZCore forgot it (later, by fd number), so another
        // window can't get the same number meanwhile and be forgotten instead
        m_inotifySource = CZEventSource::Make(m_inotify, EPOLLIN, CZOwn::Own, [this](int fd, UInt32, CZEventSource*){
            alignas(inotify_event) char buf[4096];

            // Which of the folders shown (see watch())
            for (ssize_t size; (size = read(fd, buf, sizeof(buf))) > 0;)
                for (const char *at { buf }; at < buf + size;)
                {
                    const auto *event { reinterpret_cast<const inotify_event*>(at) };
                    at += sizeof(inotify_event) + event->len;

                    if (const auto it { m_watches.find(event->wd) }; it != m_watches.end())
                    {
                        m_changed.insert(it->second.string());

                        if (event->mask & IN_IGNORED)
                            m_watches.erase(it);
                    }
                }

            if (m_changed.empty())
                return;

            // Bursts (e.g. copying many files) are coalesced
            m_rescanTimer.start(DESK_RESCAN_DELAY_MS);
        });
    else
        Log(CZWarning, CZLN, "inotify unavailable ({}): folder windows won't refresh by themselves", strerror(errno));

    if (!m_inotifySource)
        m_inotify = -1; // Closed by CZEventSource::Make()

    navigate(dir);
    updateNavigation();

    // A file chooser's are made by FilePicker (once its options are known)
    if (!picker())
        makeMenus();
}

FolderWindow::~FolderWindow() noexcept
{
    GetDesk()->details->cancelSizes(this);

    // Closed while active: the desktop's menus come back (unless another window is active)
    GetDesk()->windowDeactivated();

    if (m_dnd && m_dnd->dragging())
        m_dnd->cancel();

    if (m_scanId && GetDesk()->scanner)
        GetDesk()->scanner->cancel(m_scanId);

    m_search.reset();

    m_inotifySource.reset(); // Closes the inotify fd (later, see the constructor)
}

FolderWindow::Content::Content(AKNode *parent) noexcept : AKSolidColor(AKTheme::WindowBackground, parent)
{
    layout().setFlex(1.f);
    layout().setMinWidth(DESK_WINDOW_MIN_CONTENT_WIDTH);
    layout().setHeightPercent(100.f);
    enableChildrenClipping(false); // The separator is drawn just outside its left edge

    toolbar.userCaps.add(UCWindowMove);
    toolbar.layout().setHeight(MSidebar::HeaderHeight);
    toolbar.layout().setFlexShrink(0.f);
    toolbar.layout().setAlignItems(YGAlignCenter);
    toolbar.layout().setPadding(YGEdgeHorizontal, 12.f);
    toolbar.layout().setGap(YGGutterColumn, 2.f);

    title.setFontSize(16.f);
    title.setFontStyle(SkFontStyle(SkFontStyle::kBold_Weight, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant));
    title.setTextColor(AKTheme::Label);
    title.layout().setMargin(YGEdgeLeft, 8.f);
    title.layout().setFlexShrink(1.f);
    title.setTruncates(true); // "Very long folder na…" when the toolbar is narrow
    title.setPassive();

    // At the right (like Finder's): Empty (the trash only), then the view
    toolbarSpacer.setPassive();
    toolbarSpacer.layout().setFlex(1.f);
    emptyTrash.setStyle(AKButton::Style::Destructive);
    emptyTrash.layout().setFlexShrink(0.f);
    emptyTrash.layout().setMargin(YGEdgeRight, 8.f);
    emptyTrash.setVisible(false);

    // Searching: the activity indicator where the field's magnifying glass is, of its size (see
    // FolderWindow::setSearchActive()). Clicks on it reach the field
    searchActivity.insertAfter(&searchField.searchIcon);
    searchActivity.layout().setFlexShrink(0.f);
    searchActivity.setPassive();
    searchActivity.stop();
    searchActivity.setVisible(false);
    searchField.layout().setWidth(180.f);
    searchField.layout().setMinWidth(100.f);
    searchField.layout().setFlexShrink(1.f);
    searchField.layout().setMargin(YGEdgeLeft, 8.f);

    // Cells of the same size, as many per row as fit
    grid.layout().setFlex(1.f);
    grid.setContentPadding(DESK_WINDOW_GRID_PADDING);
    gridBackground.setPassive();
    gridBackground.setVisible(false);
    gridBackground.enableChildrenClipping(true);
    gridBackground.layout().setPositionType(YGPositionTypeAbsolute);
    gridBackground.layout().setPosition(YGEdgeLeft, 0.f);
    gridBackground.layout().setPosition(YGEdgeRight, 0.f);
    gridBackground.layout().setPosition(YGEdgeBottom, 0.f);
    gridBackground.layout().setPosition(YGEdgeTop, MSidebar::HeaderHeight);
    gridPicture.setPassive();
    gridPicture.setSizeMode(AKImageFrame::SizeMode::Cover);
    gridPicture.layout().setWidthPercent(100.f);
    gridPicture.layout().setHeightPercent(100.f);

    // Rows with alternating stripes (opaque, like the grid's), inset from the edges
    list.layout().setFlex(1.f);
    list.setContentPadding(DESK_WINDOW_LIST_INSET);
    list.setRowBackground(AKTheme::WindowBackground);
    list.setRowColors(std::pair { AKTheme::WindowBackground, CZAdaptiveColor(0xFFF4F5F5, 0xFF262626) });

    columns.layout().setFlex(1.f);
    columns.setVisible(false);
    gallery.setVisible(false);

    separator.enableDiminishOpacityOnInactive(true);

    // The toolbar's area, over everything else (added last): its shadow falls on the icons
    toolbarShadow.setHeaderSize(MSidebar::HeaderHeight);
    toolbarShadow.setStrength(0.6f); // Subtle, like Finder's
}

/* --------------------------------------- Navigation --------------------------------------- */

fs::path FolderWindow::Normalized(const fs::path &dir) noexcept
{
    std::error_code ec;
    fs::path normal { fs::weakly_canonical(dir, ec) };

    if (ec)
        normal = dir.lexically_normal();

    // No trailing separator ("/home/user/" → "/home/user"), except for the root
    if (normal.has_relative_path() && normal.filename().empty())
        normal = normal.parent_path();

    return normal;
}

void FolderWindow::select(const std::string &name) noexcept
{
    if (name.empty())
        return;

    activateChild(); // In the folder shown

    if (const auto index { indexOf(name) })
        selectOnly(index);
    else if (m_scanId)
        m_selectWhenLoaded = name; // Still reading the folder
}

const fs::path &FolderWindow::folder() const noexcept
{
    const Column *child { m_view == View::Columns && !m_stale ? content.columns.child() : nullptr };
    return child ? child->dir : m_dir;
}

void FolderWindow::go(const fs::path &requested, bool inside) noexcept
{
    const fs::path dir { Normalized(requested) };

    if (dir == folder())
        return;

    std::error_code ec;

    if (!fs::is_directory(dir, ec))
    {
        // E.g. a favorite that was deleted meanwhile
        sidebar.setCurrentFolder(folder());
        return;
    }

    m_backStack.push_back(place());
    m_forwardStack.clear();
    navigate(dir, {}, inside ? m_columnRoot : fs::path {});
    updateNavigation();
}

void FolderWindow::goBack() noexcept
{
    if (m_backStack.empty())
        return;

    const Place to { m_backStack.back() }, from { place() };
    m_backStack.pop_back();
    m_forwardStack.push_back(from);

    // The folder we come from selected (like Finder)
    navigate(to.dir, from.dir.parent_path() == to.dir ? from.dir.filename().string() : std::string {}, to.root);
    updateNavigation();
}

void FolderWindow::goForward() noexcept
{
    if (m_forwardStack.empty())
        return;

    const Place to { m_forwardStack.back() };
    m_forwardStack.pop_back();
    m_backStack.push_back(place());
    navigate(to.dir, {}, to.root);
    updateNavigation();
}

void FolderWindow::goUp() noexcept
{
    // The previous column, if there's one
    if (m_view == View::Columns && !m_stale && content.columns.active() > 0)
    {
        activateColumn(content.columns.active() - 1);
        return;
    }

    if (!m_dir.has_parent_path() || m_dir.parent_path() == m_dir)
        return;

    const std::string from { m_dir.filename().string() };
    m_backStack.push_back(place());
    m_forwardStack.clear();
    navigate(m_dir.parent_path(), from, m_columnRoot);
    updateNavigation();
}

// Whether @p dir is @p root or it's inside of it
static bool IsInside(const fs::path &dir, const fs::path &root) noexcept
{
    return !root.empty() && std::mismatch(root.begin(), root.end(), dir.begin(), dir.end()).first == root.end();
}

void FolderWindow::navigate(const fs::path &requested, const std::string &select, const fs::path &root) noexcept
{
    const fs::path dir { Normalized(requested) };
    content.gridRenameField.cancel();
    content.listRenameField.cancel();
    endBand();
    stopSearch(); // Within the folder shown
    m_renameTimer.stop();
    m_renameCandidate.clear();

    // As columns, it may stay before the new one's
    if (m_view == View::Columns && !m_stale)
        content.columns.activeColumn().entries = m_entries;

    m_dir = dir;
    m_columnRoot = IsInside(dir, root) ? root : dir;
    m_lastClickMs = 0;
    content.emptyTrash.setVisible(!picker() && showsTrash());
    content.emptyTrash.setEnabled(false); // Until it's read (see showEntries())
    sidebar.setCurrentFolder(dir);

    // A new folder: the previous one's files stay in view until it's read (see m_stale), unselected
    forgetSelection();
    m_selectWhenLoaded = select;
    m_renameWhenLoaded = m_selectFirstWhenLoaded = false;
    m_galleryIndex = 0;

    // The columns are the previous one's too
    if (!m_entries.empty() || m_view == View::Columns)
    {
        m_stale = true;
        m_staleTimer.start(DESK_STALE_VIEW_MS);
    }

    m_syncedDir = dir;
    updateTitle();

    // Its own options, once the previous one's files aren't shown anymore
    if (!picker())
    {
        GetDesk()->details->cancelSizes(this);
        m_optionsPending = true;
    }

    watch();
    rescan();
}

void FolderWindow::clearStale() noexcept
{
    m_staleTimer.stop();

    if (!m_stale)
        return;

    m_stale = false;
    m_entries.clear();
    m_indexByKey.clear();
    view().setItemCount(0);
    view().setOffset(0.f, 0.f);

    if (m_view == View::Columns)
        ensureColumns(true);

    restoreColumns();

    if (m_optionsPending)
        applyViewOptions();
}

void FolderWindow::updateTitle() noexcept
{
    const std::string name { GetDesk()->displayName(folder()) };
    const std::string title { searching() ? "Searching \u201C" + name + "\u201D" : name };
    setTitle(title);
    content.title.setText(title);
}

void FolderWindow::forgetSelection() noexcept
{
    for (const auto &[i, cell] : view().visibleCells())
        setCellSelected(*cell, false);

    m_selected.clear();
    m_lastSelectedKey.clear();
    m_anchorKey.clear();
}

void FolderWindow::updateNavigation() noexcept
{
    content.back.setEnabled(!m_backStack.empty());
    content.forward.setEnabled(!m_forwardStack.empty());
    stateChanged();
}

void FolderWindow::watch() noexcept
{
    if (m_inotify < 0)
        return;

    std::unordered_set<std::string> dirs { m_dir.string() };

    for (const auto &column : content.columns.columns())
        dirs.insert(column->dir.string());

    std::erase_if(m_watches, [&](const auto &watch){
        if (dirs.erase(watch.second.string()) > 0)
            return false;

        inotify_rm_watch(m_inotify, watch.first);
        return true;
    });

    for (const std::string &dir : dirs)
    {
        if (dir.empty())
            continue;

        const Int32 watch { inotify_add_watch(m_inotify, dir.c_str(),
            IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE | IN_ATTRIB | IN_DELETE_SELF | IN_MOVE_SELF) };

        if (watch < 0)
            Log(CZWarning, CZLN, "Can't watch {}: {}", dir, strerror(errno));
        else
            m_watches[watch] = dir;
    }
}

void FolderWindow::rescanChanged() noexcept
{
    const auto changed { std::exchange(m_changed, {}) };

    if (leaveIfGone())
        return;

    for (const auto &column : content.columns.columns())
        if (!isActive(*column) && changed.contains(column->dir.string()))
            scanColumn(*column);

    // None: asked for by the window itself (e.g. after moving files to the trash)
    if (changed.empty() || changed.contains(m_dir.string()))
        rescan();
}

bool FolderWindow::leaveIfGone() noexcept
{
    std::error_code ec;

    if (fs::is_directory(m_dir, ec))
        return false;

    fs::path dir { m_dir };

    while (dir.has_parent_path() && dir.parent_path() != dir && !fs::is_directory(dir, ec))
        dir = dir.parent_path();

    if (!fs::is_directory(dir, ec))
        dir = GetDesk()->xdgkit->homeDir();

    Log(CZInfo, CZLN, "{} is gone: showing {}", m_dir.string(), dir.string());

    // Its history may point to it too: forgotten
    m_backStack.clear();
    m_forwardStack.clear();
    navigate(dir, {}, m_columnRoot);
    updateNavigation();
    return true;
}

void FolderWindow::rescan() noexcept
{
    m_changed.erase(m_dir.string());

    if (m_changed.empty())
        m_rescanTimer.stop();

    if (leaveIfGone())
        return;

    // The matches of a search are shown instead (in other folders too: not read again)
    if (searching())
    {
        pruneMatches();
        return;
    }

    // Read in the background (big or slow folders never block the window)
    auto &scanner { *GetDesk()->scanner };

    if (m_scanId)
        scanner.cancel(m_scanId);

    m_scanStartMs = CZTime::Ms();
    const fs::path dir { m_dir };

    m_scanId = scanner.scan(m_dir, m_showsHidden, [this, dir](std::vector<DeskEntry> &&entries){
        m_scanId = 0;

        if (dir == m_dir)
            showEntries(std::move(entries));
    });
}

void FolderWindow::refilter() noexcept
{
    if (picker() && !m_stale && !m_scanId)
        showEntries(std::vector<DeskEntry>(m_read));
}

void FolderWindow::showEntries(std::vector<DeskEntry> &&entries) noexcept
{
    stateChanged();
    content.emptyTrash.setEnabled(!entries.empty());

    // A file chooser shows some of them (see showsEntry())
    if (picker())
    {
        m_read = entries;
        std::erase_if(entries, [this](const DeskEntry &e){ return !showsEntry(e); });
    }

    Log(CZDebug, CZLN, "{}: {} files read in {} ms", m_dir.string(), entries.size(), CZTime::Ms() - m_scanStartMs);

    // Another folder: replaces the previous one's files at once, from the top
    if (m_stale)
    {
        m_stale = false;
        m_staleTimer.stop();
        view().setOffset(0.f, 0.f);

        if (m_view == View::Columns)
            ensureColumns(true);
    }

    restoreColumns();

    // Shown as it wants (the previous one's files gone first: nothing of them is laid out again)
    if (m_optionsPending)
    {
        m_entries.clear();
        m_indexByKey.clear();
        view().setItemCount(0);
        applyViewOptions();
    }

    m_entries = std::move(entries);
    updateFolderSizes();
    sortEntries();

    // The files still there stay selected
    std::erase_if(m_selected, [this](const std::string &key){ return !m_indexByKey.contains(key); });

    // Only the cells in view are (re)bound
    view().setItemCount(m_entries.size());

    if (!m_selectWhenLoaded.empty())
    {
        const std::string name { std::move(m_selectWhenLoaded) };
        m_selectWhenLoaded.clear();
        selectOnly(indexOf(name));

        // A new folder: its name ready to be typed
        if (std::exchange(m_renameWhenLoaded, false) && indexOf(name))
            renameSelection();
    }

    if (std::exchange(m_selectFirstWhenLoaded, false) && m_selected.empty() && !m_entries.empty())
        selectOnly(0);

    // The file being renamed may have moved (or be gone)
    placeRename();
}

/* ---------------------------------------- Searching ---------------------------------------- */

void FolderWindow::searchFor(const std::string &text) noexcept
{
    m_searchTimer.stop();

    if (picker())
        return;

    // Spaces around it don't count
    const size_t first { text.find_first_not_of(" \t") };
    const std::string query { first == std::string::npos ? std::string {} : text.substr(first, text.find_last_not_of(" \t") - first + 1) };

    if (query == m_searchQuery)
        return;

    const bool wasSearching { searching() };

    // From the columns: the last one's folder, as a list
    if (m_view == View::Columns && !query.empty())
    {
        activateChild();
        showView(View::List);
        applySort();
        m_columnsAfterSearch = true;
    }

    m_search.reset();
    content.gridRenameField.cancel();
    content.listRenameField.cancel();
    endBand();
    m_renameTimer.stop();
    m_renameCandidate.clear();
    m_lastClickMs = 0;
    m_selectWhenLoaded.clear();
    forgetSelection();

    m_searchQuery = query;
    updateTitle();
    stateChanged();

    // The files shown stay in view until the first matches (or the folder's files) come (see m_stale)
    if (!m_entries.empty())
    {
        m_stale = true;
        m_staleTimer.start(DESK_STALE_VIEW_MS);
    }

    // Cleared: the folder's files again
    if (query.empty())
    {
        setSearchActive(false);

        if (wasSearching)
            rescan();

        return;
    }

    // The folder's files are no longer needed
    if (m_scanId)
    {
        GetDesk()->scanner->cancel(m_scanId);
        m_scanId = 0;
    }

    m_rescanTimer.stop();
    setSearchActive(true);
    m_searchStartMs = CZTime::Ms();
    m_search = std::make_unique<FileSearch>(m_dir, query, m_showsHidden, [this](std::vector<DeskEntry> &&matches, bool finished){
        showMatches(std::move(matches), finished);
    });
}

void FolderWindow::showMatches(std::vector<DeskEntry> &&matches, bool finished) noexcept
{
    stateChanged();

    // The first ones: replace the files shown before, from the top (the view emptied before it
    // scrolls: scrolling binds the cells in view, which would index the cleared files)
    clearStale();

    m_entries.insert(m_entries.end(), std::make_move_iterator(matches.begin()), std::make_move_iterator(matches.end()));
    sortEntries();
    view().setItemCount(m_entries.size());
    placeRename();

    if (finished)
    {
        setSearchActive(false);
        Log(CZDebug, CZLN, "Searching \"{}\" in {}: {} files found in {} ms", m_searchQuery, m_dir.string(), m_entries.size(), CZTime::Ms() - m_searchStartMs);
    }
}

void FolderWindow::pruneMatches() noexcept
{
    if (m_stale)
        return;

    const size_t count { m_entries.size() };

    std::erase_if(m_entries, [](const DeskEntry &entry){
        std::error_code ec;
        return !fs::exists(fs::symlink_status(entry.path, ec));
    });

    if (m_entries.size() == count)
        return;

    stateChanged();
    sortEntries();
    std::erase_if(m_selected, [this](const std::string &key){ return !m_indexByKey.contains(key); });
    view().setItemCount(m_entries.size());
    placeRename();
}

void FolderWindow::stopSearch() noexcept
{
    m_searchTimer.stop();
    m_search.reset();
    setSearchActive(false);

    if (!searching() && content.searchField.text().empty())
        return;

    m_searchQuery.clear();
    content.searchField.clear(); // Not searching anymore: nothing else happens (see searchFor())
    updateTitle();
    stateChanged();
}

void FolderWindow::setSearchActive(bool active) noexcept
{
    content.searchField.searchIcon.setVisible(!active);
    content.searchActivity.setVisible(active);

    if (active)
        content.searchActivity.start();
    else
        content.searchActivity.stop();
}

void FolderWindow::focusSearch() noexcept
{
    if (picker())
        return;

    content.searchField.editor.setKeyboardFocus(true);
    content.searchField.editor.selectAll();
}

/* ---------------------------------------- Selection ---------------------------------------- */

std::vector<const DeskEntry*> FolderWindow::selectedEntries() const noexcept
{
    std::vector<const DeskEntry*> entries;

    for (const auto &entry : m_entries)
        if (m_selected.contains(entry.key))
            entries.emplace_back(&entry);

    return entries;
}

void FolderWindow::setSelected(size_t index, bool selected) noexcept
{
    stateChanged();

    const std::string &key { m_entries[index].key };

    if (selected)
        m_selected.insert(key);
    else
        m_selected.erase(key);

    // Its icon, if in view
    if (AKNode *cell { view().cell(index) })
        setCellSelected(*cell, selected);
}

void FolderWindow::selectOnly(std::optional<size_t> index) noexcept
{
    stateChanged();

    for (const auto &[i, cell] : view().visibleCells())
        setCellSelected(*cell, index && i == *index);

    m_selected.clear();

    if (index && *index < m_entries.size())
    {
        m_selected.insert(m_entries[*index].key);
        m_lastSelectedKey = m_entries[*index].key;
        m_anchorKey = m_entries[*index].key;
        view().scrollToItem(*index);
    }
}

void FolderWindow::clearSelection() noexcept
{
    selectOnly(std::nullopt);
}

void FolderWindow::selectRange(size_t index) noexcept
{
    stateChanged();

    if (index >= m_entries.size())
        return;

    if (!allowsMultipleSelection())
    {
        selectOnly(index);
        return;
    }

    // The anchor stays: another Shift+click changes the range from it
    const size_t anchor { indexOf(m_anchorKey).value_or(index) };
    const size_t first { std::min(anchor, index) }, last { std::max(anchor, index) };

    m_selected.clear();

    for (size_t i = first; i <= last; i++)
        m_selected.insert(m_entries[i].key);

    for (const auto &[i, cell] : view().visibleCells())
        setCellSelected(*cell, isSelected(i));

    m_lastSelectedKey = m_entries[index].key;

    if (m_anchorKey.empty())
        m_anchorKey = m_lastSelectedKey;
}

void FolderWindow::selectAll() noexcept
{
    stateChanged();

    if (m_stale || !allowsMultipleSelection())
        return;

    for (const auto &entry : m_entries)
        m_selected.insert(entry.key);

    for (const auto &[i, cell] : view().visibleCells())
        setCellSelected(*cell, true);
}

std::optional<size_t> FolderWindow::indexAt(const SkPoint &pos) const noexcept
{
    // The previous folder's files (see m_stale)
    if (m_stale)
        return std::nullopt;

    const auto index { view().indexAt(pos) };

    // Lists: the whole row. The gallery's thumbnails too
    if (!index || m_view != View::Icons)
        return index;

    // Icons: over the icon or the text of its name (not the rest of its cell)
    const AKNode *cell { view().cell(*index) };

    if (!cell || !static_cast<const FolderItem*>(cell)->contains(pos))
        return std::nullopt;

    return index;
}

std::optional<size_t> FolderWindow::indexOf(const std::string &key) const noexcept
{
    const auto it { m_indexByKey.find(key) };
    return it == m_indexByKey.end() ? std::nullopt : std::optional<size_t>(it->second);
}

void FolderWindow::moveSelection(Int32 dx, Int32 dy) noexcept
{
    if (m_entries.empty() || m_stale || (m_view == View::Gallery && dx == 0))
        return;

    const Int64 count { Int64(m_entries.size()) };
    const auto last { indexOf(m_lastSelectedKey) };
    Int64 index;

    // Nothing selected yet: the first one (or the last one going backwards)
    if (!last || !isSelected(*last))
        index = (dx < 0 || dy < 0) ? count - 1 : 0;
    else
        index = std::clamp(Int64(*last) + dx + dy * Int64(view().columns()), Int64(0), count - 1);

    selectOnly(size_t(index));
}

void FolderWindow::setCellSelected(AKNode &cell, bool selected) noexcept
{
    if (rows())
        static_cast<FolderListRow&>(cell).setSelected(selected);
    else
        static_cast<FolderItem&>(cell).setSelected(selected);
}

/* ---------------------------------------- Views ---------------------------------------- */

const AKGridView &FolderWindow::view() const noexcept
{
    switch (m_view)
    {
    case View::List: return content.list;
    case View::Columns: return content.columns.activeColumn().list;
    case View::Gallery: return content.gallery.strip;
    default: return content.grid;
    }
}

void FolderWindow::setView(View chosen) noexcept
{
    // Chosen: this window's from now on, and the next ones' (a file chooser has less of them)
    m_windowView = chosen;
    auto &settings { GetDesk()->settings };

    if (settings.view != chosen && (!picker() || settings.view == View::Icons || settings.view == View::List))
    {
        settings.view = chosen;
        GetDesk()->saveSettings();
    }

    // The matches of a search aren't shown as columns: once it ends
    m_columnsAfterSearch = searching() && chosen == View::Columns;
    const View view { m_columnsAfterSearch ? View::List : chosen };
    content.viewSwitch.setView(view);

    if (view == m_view)
        return;

    showView(view);
    applySort();
    updateFolderSizes();
    onViewChanged.notify();
}

void FolderWindow::showView(View view) noexcept
{
    stateChanged();

    const bool changed { m_view != view };

    if (changed)
    {
        endRename();
        endBand();
        content.listHeader.endResize();

        // The folder shown is the last column's
        activateChild();
    }

    const size_t count { m_entries.size() };
    const bool list { view == View::List };

    // The other view lets its cells go
    this->view().setItemCount(0);
    m_view = view;
    content.viewSwitch.setView(view);

    if (view == View::Columns)
    {
        ensureColumns(false);
        content.listRenameField.setTextOptions(m_columnOptions.textSize);
    }
    else
    {
        content.columns.showPreview(nullptr, false);
        content.columns.truncate(0);
        content.listRenameField.setTextOptions(m_list.textSize);
    }

    if (view != View::Gallery)
        content.gallery.showEntry(nullptr);

    content.gridRenameField.setTextOptions(itemOptions().textSize, itemOptions().labelRight);
    content.grid.setVisible(view == View::Icons);
    content.list.setVisible(list);
    content.columns.setVisible(view == View::Columns);
    content.gallery.setVisible(view == View::Gallery);
    content.listHeaderClip.setVisible(list);
    content.gridBackground.setVisible(view == View::Icons && m_icons.background != IconViewOptions::Background::Default);
    this->view().setItemCount(count);

    if (list)
        layoutNameColumn();

    // The shadows follow the view shown (below the list's titles in the list). Always there over the
    // columns and the gallery
    content.toolbarShadow.setHeaderSize(MSidebar::HeaderHeight + (list ? DESK_LIST_HEADER_HEIGHT : 0));
    content.toolbarShadow.showWhileScrolled(view == View::Icons || list ? &this->view() : nullptr);

    watch();
    stateChanged(); // What follows the selection (see syncSelection())

    // The selection in view
    if (const auto selected { indexOf(m_lastSelectedKey) }; selected && isSelected(*selected))
        this->view().scrollToItem(*selected);
}

/* ----------------------------------- Columns and gallery ----------------------------------- */

void FolderWindow::stateChanged() noexcept
{
    if (m_view == View::Columns || m_view == View::Gallery)
        m_syncTimer.start(0);

    m_barsTimer.start(0);
}

void FolderWindow::showBars() noexcept
{
    const auto &settings { GetDesk()->settings };
    content.pathBar.setVisible(!picker() && settings.pathBar);
    content.statusBar.setVisible(!picker() && settings.statusBar);
    m_barsTimer.start(0);
}

void FolderWindow::updateBars() noexcept
{
    if (picker())
        return;

    // Another folder being read: its items once they're known
    const auto selected { m_stale ? std::vector<const DeskEntry*> {} : selectedEntries() };
    const DeskEntry *entry { selected.size() == 1 ? selected.front() : nullptr };

    // A match of a search: in its own folder
    if (content.pathBar.visible())
        content.pathBar.setPath(searching() && entry ? entry->path.parent_path() : m_dir, entry);

    if (content.statusBar.visible() && !m_stale && !(m_scanId && m_entries.empty()))
        content.statusBar.setInfo(m_entries.size(), selected.size(), m_dir);
}

void FolderWindow::syncSelection() noexcept
{
    m_syncTimer.stop();

    if (m_stale)
        return;

    if (m_view == View::Gallery)
    {
        // Always one selected: the next one if it went away
        if (m_selected.empty() && !m_entries.empty())
            selectOnly(std::min(m_galleryIndex, m_entries.size() - 1));

        auto shown { indexOf(m_lastSelectedKey) };

        if (!shown || !isSelected(*shown))
        {
            const auto entries { selectedEntries() };
            shown = entries.empty() ? std::nullopt : indexOf(entries.front()->key);
        }

        m_galleryIndex = shown.value_or(0);
        content.gallery.showEntry(shown ? &m_entries[*shown] : nullptr);
        m_syncTimer.stop(); // Selected here
        return;
    }

    // Pressed, or being dragged: the columns stay (it may be dropped in them) until it's released
    if (m_view != View::Columns || m_press || (m_dnd && m_dnd->dragging()))
        return;

    auto &columns { content.columns };
    const auto selected { selectedEntries() };
    const DeskEntry *entry { selected.size() == 1 ? selected.front() : nullptr };
    Column *child { columns.child() };

    if (entry && entry->isFolder())
    {
        const fs::path dir { Normalized(entry->path) };
        columns.showPreview(nullptr, false);
        columns.truncate(columns.active() + 2);

        if (!child)
            child = &columns.add(dir);
        else if (child->dir != dir)
        {
            // Another folder: the files of the previous one stay until it's read (like m_stale)
            child->dir = dir;
            child->stale = !child->entries.empty();

            if (child->stale)
                m_childTimer.start(DESK_STALE_VIEW_MS);
        }

        if (!child->selected.empty())
        {
            child->selected.clear();
            child->list.reloadItems();
        }

        if (child->entries.empty() || child->stale)
            scanColumn(*child);
    }
    else
    {
        columns.truncate(columns.active() + 1);
        columns.showPreview(m_columnOptions.previewColumn ? entry : nullptr, m_columnOptions.preview);
    }

    if (folder() == m_syncedDir)
        return;

    // Another folder shown
    m_syncedDir = folder();
    updateTitle();
    sidebar.setCurrentFolder(m_syncedDir);
    watch();
    onViewChanged.notify();
}

void FolderWindow::ensureColumns(bool fresh) noexcept
{
    auto &columns { content.columns };

    // From the first one to the folder's
    std::vector<fs::path> dirs { m_dir };

    while (dirs.back() != m_columnRoot && dirs.back().has_parent_path() && dirs.back().parent_path() != dirs.back())
        dirs.emplace_back(dirs.back().parent_path());

    std::reverse(dirs.begin(), dirs.end());
    size_t same { 0 };

    while (same < dirs.size() && same < columns.columns().size() && columns.columns()[same]->dir == dirs[same])
        same++;

    if (!fresh && same == dirs.size() && columns.active() + 1 == same)
        return;

    columns.showPreview(nullptr, false);
    columns.truncate(same);

    for (size_t i = same; i < dirs.size(); i++)
        columns.add(dirs[i]);

    columns.setActive(dirs.size() - 1);

    for (size_t i = 0; i < dirs.size(); i++)
    {
        Column &column { *columns.columns()[i] };
        column.stale = false;

        if (i + 1 == dirs.size())
        {
            if (column.scanId)
                GetDesk()->scanner->cancel(std::exchange(column.scanId, 0));

            column.list.setItemCount(m_entries.size());
            continue;
        }

        // The next one's folder is what's selected in it
        column.lastSelectedKey = dirs[i + 1].filename().string();
        column.selected = { column.lastSelectedKey };
        column.list.setItemCount(column.entries.size());

        if (column.entries.empty())
            scanColumn(column);
    }

    watch();
}

void FolderWindow::activateChild() noexcept
{
    if (m_view == View::Columns && !m_stale && content.columns.child())
        activateColumn(content.columns.active() + 1);
}

void FolderWindow::activateColumn(size_t index) noexcept
{
    auto &columns { content.columns };

    if (m_stale || index >= columns.columns().size() || index == columns.active())
        return;

    endRename();
    m_renameTimer.stop();
    m_renameCandidate.clear();
    m_selectOnlyTimer.stop();
    m_selectOnlyKey.clear();
    m_selectWhenLoaded.clear();
    m_renameWhenLoaded = m_selectFirstWhenLoaded = false;
    m_lastClickMs = 0;

    Column &from { columns.activeColumn() }, &to { *columns.columns()[index] };
    auto &scanner { *GetDesk()->scanner };
    const bool reading { m_scanId != 0 }, toRead { to.scanId != 0 };

    if (reading)
        scanner.cancel(std::exchange(m_scanId, 0));

    if (toRead)
        scanner.cancel(std::exchange(to.scanId, 0));

    // Still another folder's
    if (std::exchange(to.stale, false))
        to.entries.clear();

    // The model is this one's
    from.entries = std::exchange(m_entries, std::move(to.entries));
    from.selected = std::exchange(m_selected, std::move(to.selected));
    from.lastSelectedKey = std::exchange(m_lastSelectedKey, std::move(to.lastSelectedKey));
    to.entries.clear();
    to.selected.clear();
    to.lastSelectedKey.clear();
    m_anchorKey = m_lastSelectedKey;
    m_dir = to.dir;
    indexEntries();
    columns.setActive(index);

    from.list.setItemCount(from.entries.size());
    to.list.setItemCount(m_entries.size());

    // Browsing the columns stays in them, whatever the folder's view is (see applyViewOptions())
    m_optionsDir = m_dir;
    m_optionsView = GetDesk()->settings.alwaysOpenView(m_dir);
    content.emptyTrash.setVisible(showsTrash());
    content.emptyTrash.setEnabled(!m_entries.empty());
    stateChanged();

    if (reading)
        scanColumn(from);

    if (toRead)
        rescan();
}

void FolderWindow::scanColumn(Column &column) noexcept
{
    auto &scanner { *GetDesk()->scanner };

    if (column.scanId)
        scanner.cancel(column.scanId);

    // Destroyed (or active) meanwhile: cancelled
    column.scanId = scanner.scan(column.dir, m_showsHidden, [this, &column](std::vector<DeskEntry> &&entries){
        column.scanId = 0;
        columnRead(column, std::move(entries));
    });
}

void FolderWindow::columnRead(Column &column, std::vector<DeskEntry> &&entries) noexcept
{
    const bool first { column.entries.empty() };

    if (std::exchange(column.stale, false))
    {
        m_childTimer.stop();
        column.list.setOffset(0.f, 0.f);
    }

    column.entries = std::move(entries);
    sort(column.entries);
    std::erase_if(column.selected, [&](const std::string &key){
        return std::none_of(column.entries.begin(), column.entries.end(), [&](const DeskEntry &e){ return e.key == key; });
    });
    column.list.setItemCount(column.entries.size());

    // The folder of the next column in view
    if (first)
        for (size_t i = 0; i < column.entries.size(); i++)
            if (column.selected.contains(column.entries[i].key))
                column.list.scrollToItem(i);
}

void FolderWindow::restoreColumns() noexcept
{
    if (searching() || !std::exchange(m_columnsAfterSearch, false))
        return;

    // The matches go with their view
    view().setItemCount(0);
    m_entries.clear();
    m_indexByKey.clear();
    showView(View::Columns);
    applySort();
    onViewChanged.notify();
}

/* -------------------------------------- View options -------------------------------------- */

FolderOptions &FolderWindow::ownOptions() noexcept
{
    return GetDesk()->settings.folders[folder().string()];
}

bool FolderWindow::hasOwnOptions() const noexcept
{
    const auto *own { picker() ? nullptr : GetDesk()->settings.folderOptions(m_dir) };
    return own && ((m_view == View::Icons && own->icons) || (m_view == View::List && own->list) || (m_view == View::Gallery && own->gallery));
}

void FolderWindow::applyViewOptions() noexcept
{
    m_optionsPending = false;

    if (picker())
        return;

    const Settings &settings { GetDesk()->settings };
    const auto *own { settings.folderOptions(m_dir) };
    IconViewOptions icons { own && own->icons ? *own->icons : settings.iconView };
    ListViewOptions list { own && own->list ? *own->list : settings.listOptions };
    GalleryViewOptions gallery { own && own->gallery ? *own->gallery : settings.galleryView };

    // Sorted by another column in this window: it goes on in the folders without their own
    if (m_windowSort)
    {
        if (!own || !own->icons)
            std::tie(icons.sort, icons.ascending) = *m_windowSort;

        if (!own || !own->list)
            std::tie(list.sort, list.ascending) = *m_windowSort;

        if (!own || !own->gallery)
            std::tie(gallery.sort, gallery.ascending) = *m_windowSort;
    }

    const View always { settings.alwaysOpenView(m_dir) };
    const View view { always == View::Any ? m_windowView : always };

    applyIcons(icons);
    applyList(list);
    applyColumnView(settings.columnView);
    applyGallery(gallery);

    // A view chosen for another folder ends with it; one chosen by hand here stays until then
    if (view != m_view && !searching() && (m_dir != m_optionsDir || always != m_optionsView))
        showView(view);

    m_optionsDir = m_dir;
    m_optionsView = always;
    applySort();
    updateFolderSizes();
    onViewChanged.notify();
}

void FolderWindow::applyIcons(const IconViewOptions &options, bool force) noexcept
{
    using Background = IconViewOptions::Background;

    if (options == m_icons && !force)
        return;

    const IconViewOptions old { m_icons };
    m_icons = options;

    auto &grid { content.grid };
    const auto shown { m_view != View::Icons || m_stale ? std::nullopt : indexOf(m_lastSelectedKey) };
    grid.setCellSize(SkSize::Make(m_icons.gridCell()));

    if (force || old.columnGap() != m_icons.columnGap() || old.rowGap() != m_icons.rowGap())
        grid.setSpacing(m_icons.columnGap(), m_icons.rowGap());

    // Behind the icons. The window's or a color: opaque rows, faster to draw
    const bool colored { m_icons.background == Background::Color };
    content.gridBackground.setColor(colored ? CZAdaptiveColor(m_icons.color | 0xFF000000) : AKTheme::WindowBackground);
    content.gridBackground.setVisible(m_view == View::Icons && m_icons.background != Background::Default);
    m_pictureRequest.reset();

    // Loaded in the background: the current one, if any, stays meanwhile
    if (m_icons.background == Background::Picture)
        m_pictureRequest = GetDesk()->assets.picture(m_icons.picture, DESK_WINDOW_PICTURE_SIZE, Settings::Fit::Cover,
            [this](std::shared_ptr<RImage> image, ABError){ showGridPicture(std::move(image)); });

    if (!m_pictureRequest || m_pictureRequest->image() || !m_pictureRequest->pending())
        showGridPicture(m_pictureRequest ? m_pictureRequest->image() : nullptr);

    if (m_view == View::Icons)
        content.gridRenameField.setTextOptions(m_icons.textSize, m_icons.labelRight);

    grid.reloadItems();
    placeRename();

    if (shown && isSelected(*shown))
        grid.scrollToItem(*shown);
}

void FolderWindow::showGridPicture(std::shared_ptr<RImage> picture) noexcept
{
    const bool colored { m_icons.background == IconViewOptions::Background::Color };
    content.gridPicture.setVisible(picture != nullptr);

    if (picture)
        content.grid.setRowBackground(std::nullopt);
    else
        content.grid.setRowBackground(colored ? CZAdaptiveColor(m_icons.color | 0xFF000000) : AKTheme::WindowBackground);

    content.gridPicture.setImage(std::move(picture));
}

void FolderWindow::applyList(const ListViewOptions &options, bool force) noexcept
{
    if (options == m_list && !force)
        return;

    m_list = options;
    m_columns.showDate = options.dateColumn;
    m_columns.showSize = options.sizeColumn;
    m_columns.showKind = options.kindColumn;
    content.list.setRowHeight(options.rowHeight());

    if (m_view != View::Columns)
        content.listRenameField.setTextOptions(options.textSize);

    layoutNameColumn();
    applyColumns();
    content.list.reloadItems();
    placeRename();
}

void FolderWindow::applyColumnView(const ColumnViewOptions &options, bool force) noexcept
{
    if (options == m_columnOptions && !force)
        return;

    m_columnOptions = options;
    content.columns.setOptions(options);

    if (m_view == View::Columns)
        content.listRenameField.setTextOptions(options.textSize);

    placeRename();
    stateChanged(); // Its preview
}

void FolderWindow::applyGallery(const GalleryViewOptions &options, bool force) noexcept
{
    if (options == m_gallery && !force)
        return;

    m_gallery = options;
    m_thumbnails = options.thumbnails();
    content.gallery.setOptions(options);
    content.gallery.strip.reloadItems();
    placeRename();
    stateChanged();
}

void FolderWindow::setColumnOptions(const ColumnViewOptions &options, bool save) noexcept
{
    GetDesk()->settings.columnView = options;
    GetDesk()->viewOptionsChanged(save);
}

void FolderWindow::setGalleryOptions(const GalleryViewOptions &options, bool save) noexcept
{
    ownOptions().gallery = options;
    GetDesk()->viewOptionsChanged(save);
}

void FolderWindow::setIconOptions(const IconViewOptions &options, bool save) noexcept
{
    ownOptions().icons = options;
    GetDesk()->viewOptionsChanged(save); // Applied here too (see applyViewOptions())
}

void FolderWindow::setListOptions(const ListViewOptions &options, bool save) noexcept
{
    ownOptions().list = options;
    GetDesk()->viewOptionsChanged(save);
}

void FolderWindow::setAlwaysOpen(FolderOptions::View view, bool browse) noexcept
{
    auto &own { ownOptions() };
    own.alwaysOpen = view;
    own.browse = browse && view != FolderOptions::View::Any;

    if (own.empty())
        GetDesk()->settings.folders.erase(folder().string());

    GetDesk()->viewOptionsChanged();
}

void FolderWindow::useOptionsAsDefaults() noexcept
{
    auto &settings { GetDesk()->settings };

    if (m_view == View::Icons)
        settings.iconView = m_icons;
    else if (m_view == View::List)
        settings.listOptions = m_list;
    else if (m_view == View::Gallery)
        settings.galleryView = m_gallery;

    // Its own aren't needed anymore
    if (const auto it { settings.folders.find(m_dir.string()) }; it != settings.folders.end())
    {
        if (m_view == View::Icons)
            it->second.icons.reset();
        else if (m_view == View::List)
            it->second.list.reset();
        else if (m_view == View::Gallery)
            it->second.gallery.reset();

        if (it->second.empty())
            settings.folders.erase(it);
    }

    m_windowSort.reset();
    GetDesk()->viewOptionsChanged();
}

void FolderWindow::updateFolderSizes() noexcept
{
    const bool wanted { m_view == View::List && m_list.calculateSizes };

    if (picker())
        return;

    if (!wanted)
        GetDesk()->details->cancelSizes(this);

    bool changed { false };

    for (DeskEntry &entry : m_entries)
    {
        if (entry.kind != DeskEntry::Kind::File || !entry.isFolder())
            continue;

        const auto size { wanted ? GetDesk()->details->folderSize(entry.path, this) : std::nullopt };
        changed |= entry.sized != size.has_value() || entry.size != size.value_or(0);
        entry.sized = size.has_value();
        entry.size = size.value_or(0);
    }

    if (!changed)
        return;

    view().reloadItems();
    m_sizesTimer.start(0);
}

void FolderWindow::folderSizeChanged(const fs::path &dir) noexcept
{
    if (m_view != View::List || !m_list.calculateSizes || m_stale)
        return;

    // Searching, files are known by their paths (see FileSearch)
    const auto index { indexOf(searching() ? dir.string() : dir.filename().string()) };

    if (!index || m_entries[*index].path != dir)
        return;

    DeskEntry &entry { m_entries[*index] };
    const auto size { GetDesk()->details->folderSize(dir, this) };

    if (!size)
        return;

    entry.sized = true;
    entry.size = *size;
    view().reloadItem(*index);

    if (m_sortColumn == SortColumn::Size && !m_sizesTimer.running())
        m_sizesTimer.start(200);
}

void FolderWindow::sortBy(SortColumn column, bool ascending) noexcept
{
    // The columns' is every folder's
    if (m_view == View::Columns)
    {
        ColumnViewOptions options { m_columnOptions };
        options.sort = column;
        options.ascending = ascending;
        setColumnOptions(options);
        return;
    }

    // A folder with its own options: one of them. Else this window's (see applyViewOptions())
    if (hasOwnOptions())
    {
        auto &own { ownOptions() };

        if (m_view == View::List)
            std::tie(own.list->sort, own.list->ascending) = std::pair { column, ascending };
        else if (m_view == View::Gallery)
            std::tie(own.gallery->sort, own.gallery->ascending) = std::pair { column, ascending };
        else
            std::tie(own.icons->sort, own.icons->ascending) = std::pair { column, ascending };

        GetDesk()->viewOptionsChanged();
        return;
    }

    m_windowSort = { column, ascending };
    std::tie(m_icons.sort, m_icons.ascending) = *m_windowSort;
    std::tie(m_list.sort, m_list.ascending) = *m_windowSort;
    std::tie(m_gallery.sort, m_gallery.ascending) = *m_windowSort;
    applySort();
    onViewChanged.notify();
}

void FolderWindow::applySort() noexcept
{
    SortColumn column { m_icons.sort };
    bool ascending { m_icons.ascending };

    if (m_view == View::List)
        std::tie(column, ascending) = std::pair { m_list.sort, m_list.ascending };
    else if (m_view == View::Columns)
        std::tie(column, ascending) = std::pair { m_columnOptions.sort, m_columnOptions.ascending };
    else if (m_view == View::Gallery)
        std::tie(column, ascending) = std::pair { m_gallery.sort, m_gallery.ascending };

    if (column == m_sortColumn && ascending == m_sortAscending)
    {
        content.listHeader.setSort(column, ascending);
        return;
    }

    stateChanged();
    m_sortColumn = column;
    m_sortAscending = ascending;
    content.listHeader.setSort(column, ascending);
    sortEntries();
    view().reloadItems();
    placeRename();

    for (const auto &other : content.columns.columns())
        if (!isActive(*other))
        {
            sort(other->entries);
            other->list.reloadItems();
        }

    if (const auto selected { indexOf(m_lastSelectedKey) }; selected && isSelected(*selected))
        view().scrollToItem(*selected);
}

void FolderWindow::sortEntries() noexcept
{
    sort(m_entries);
    indexEntries();
}

void FolderWindow::indexEntries() noexcept
{
    m_indexByKey.clear();

    for (size_t i = 0; i < m_entries.size(); i++)
        m_indexByKey[m_entries[i].key] = i;
}

void FolderWindow::sort(std::vector<DeskEntry> &entries) const noexcept
{
    const auto byName = [](const DeskEntry &a, const DeskEntry &b) {
        return strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
    };

    // Searching: the matches of the folder first, then those of its subfolders, level by level
    // (their keys are their paths, see FileSearch)
    const bool byDepth { searching() };
    const auto depth = [](const DeskEntry &e) { return std::count(e.key.begin(), e.key.end(), '/'); };

    // Ties by name (always ascending, like Finder)
    std::stable_sort(entries.begin(), entries.end(), [&](const DeskEntry &a, const DeskEntry &b) {
        if (byDepth)
            if (const auto da { depth(a) }, db { depth(b) }; da != db)
                return da < db;

        int order { 0 };

        switch (m_sortColumn)
        {
        case SortColumn::Name: break;
        case SortColumn::Date: order = a.modified < b.modified ? -1 : a.modified > b.modified ? 1 : 0; break;
        case SortColumn::Size: order = a.size < b.size ? -1 : a.size > b.size ? 1 : 0; break;
        case SortColumn::Kind: order = strcasecmp(a.kindName.c_str(), b.kindName.c_str()); break;
        }

        if (m_sortColumn == SortColumn::Name)
            order = strcasecmp(a.name.c_str(), b.name.c_str());

        if (order != 0)
            return m_sortAscending ? order < 0 : order > 0;

        return byName(a, b);
    });
}

/* ----------------------------------------- Actions ----------------------------------------- */

void FolderWindow::selectOnlyNow() noexcept
{
    m_selectOnlyTimer.stop();

    if (m_selectOnlyKey.empty())
        return;

    if (const auto index { indexOf(m_selectOnlyKey) })
        selectOnly(index);

    m_selectOnlyKey.clear();
}

void FolderWindow::openSelection(bool newWindow) noexcept
{
    const auto entries { selectedEntries() };

    if (entries.empty())
        return;

    // A single folder: shown here (like Finder)
    if (entries.size() == 1 && !newWindow)
    {
        const DeskEntry *e { entries.front() };

        if (e->isFolder())
        {
            // As columns: it's in the next one
            if (m_view == View::Columns)
                syncSelection();

            if (m_view == View::Columns && content.columns.child())
                activateChild();
            else
                go(e->path, true);

            return;
        }
    }

    animateOpening();

    // The entries are owned by the items: copied (opening may rescan)
    std::vector<DeskEntry> copies;

    for (const DeskEntry *e : entries)
        copies.emplace_back(*e);

    std::vector<const DeskEntry*> pointers;

    for (const auto &e : copies)
        pointers.emplace_back(&e);

    GetDesk()->open(pointers);
}

void FolderWindow::animateOpening() noexcept
{
    // Those of earlier openings that ended
    std::erase_if(m_openZooms, [](const auto &zoom){ return zoom->finished(); });

    const SkRect shown { SkRect::Make(view().worldRect()) };
    size_t animated { 0 };

    for (size_t i = 0; i < m_entries.size() && animated < 6; i++)
    {
        const DeskEntry &e { m_entries[i] };

        // Folders and disks open in a window (this one or their own) instead
        if (!isSelected(i) || e.isFolder())
            continue;

        // Only those in view: from where their icon node is drawn (surface coordinates, like the
        // subsurface's position)
        const AKNode *cell { view().cell(i) };

        if (!cell)
            continue;

        const SkRect icon { SkRect::Make(rows() ? static_cast<const FolderListRow*>(cell)->icon.worldRect()
                                                    : static_cast<const FolderItem*>(cell)->icon.worldRect()) };

        if (icon.isEmpty() || !SkRect::Intersects(icon, shown))
            continue;

        if (auto image { iconImage(i) })
        {
            m_openZooms.emplace_back(std::make_unique<OpenZoom>(*this, image, icon));
            animated++;
        }
    }
}

void FolderWindow::copySelection(bool cut) noexcept
{
    std::vector<fs::path> files;

    for (const DeskEntry *e : selectedEntries())
        if (e->kind == DeskEntry::Kind::File)
            files.emplace_back(e->path);

    GetDesk()->copyFiles(files, cut);
    stateChanged();
}

void FolderWindow::paste() noexcept
{
    if (!m_stale)
        GetDesk()->pasteInto(folder());
}

bool FolderWindow::showsTrash() const noexcept
{
    return m_dir == Normalized(Desk::TrashDir());
}

void FolderWindow::askEmptyTrash() noexcept
{
    m_dialog = std::make_unique<MDialog>("Are you sure you want to permanently erase the items in the Trash?",
                                         "You can't undo this action.");
    m_dialog->setIcon("delete", AKTheme::SystemGray);
    m_dialog->addButton("Cancel", MDialog::Role::Cancel);
    m_dialog->addButton("Empty Trash", MDialog::Role::Default, [this]{
        GetDesk()->emptyTrash();
        m_rescanTimer.start(DESK_RESCAN_DELAY_MS);
        return true;
    });
    m_dialog->open(*this);
}

void FolderWindow::trashSelection() noexcept
{
    const auto entries { selectedEntries() };

    if (entries.empty())
        return;

    GetDesk()->trash(entries);
    m_rescanTimer.start(DESK_RESCAN_DELAY_MS);
}

void FolderWindow::newFolder() noexcept
{
    activateChild(); // In the folder shown

    const std::string name { GetDesk()->newFolder(m_dir) };

    if (name.empty())
        return;

    // Shown in the folder, not among the matches of a search
    if (searching())
        content.searchField.clear();

    // Selected once it's read, its name edited
    m_selectWhenLoaded = name;
    m_renameWhenLoaded = true;
    rescan();
}

void FolderWindow::setShowsHidden(bool shows) noexcept
{
    stateChanged();

    if (m_showsHidden == shows)
        return;

    m_showsHidden = shows;

    // Searching: again, with or without them
    if (searching())
    {
        const std::string query { std::exchange(m_searchQuery, {}) };
        searchFor(query);
        return;
    }

    for (const auto &column : content.columns.columns())
        if (!isActive(*column))
            scanColumn(*column);

    rescan();
}

/* ----------------------------------------- Renaming ----------------------------------------- */

bool FolderWindow::renameOwnsKey(const CZKeyboardKeyEvent &e) noexcept
{
    if (renameField().active())
        return true;

    if (m_renameClosedMs == 0 || CZTime::Ms() - m_renameClosedMs >= 200)
        return false;

    const UInt32 code { e.code == KEY_KPENTER ? UInt32(KEY_ENTER) : e.code };

    // Its press (the release is ignored by the shortcuts anyway): once
    if (code == m_renameClosedKey && e.isPressed)
    {
        m_renameClosedMs = 0;
        return true;
    }

    return false;
}

void FolderWindow::renameSelection() noexcept
{
    m_renameTimer.stop();
    m_renameCandidate.clear();

    if (m_stale || m_selected.size() != 1)
        return;

    const auto index { indexOf(*m_selected.begin()) };

    if (!index)
        return;

    // A match: its key is its path, the new one its file name (see the fields' onRenamed)
    m_renamingPath = searching() ? m_entries[*index].path : fs::path {};

    // Fully in view first (now or once laid out: the field follows, see placeRename())
    view().scrollToItem(*index);

    if (rows())
    {
        content.listRenameField.begin(m_entries[*index], nameBox(*index));
        return;
    }

    // The label hidden meanwhile (see the grid's bindCell)
    content.gridRenameField.begin(m_entries[*index], nameBox(*index), [this, key = m_entries[*index].key](bool){
        if (const auto i { indexOf(key) })
            view().reloadItem(*i);
    });
}

SkIPoint FolderWindow::viewOrigin() const noexcept
{
    const SkIPoint origin { content.worldRect().topLeft() };

    if (m_view != View::Columns)
        return view().worldRect().topLeft() - origin;

    // The columns before the active one, scrolled
    const auto &columns { content.columns };
    SkIPoint pos { columns.worldRect().topLeft() - origin };
    pos.fX += Int32(columns.offsetX());

    for (size_t i = 0; i < columns.active(); i++)
        pos.fX += columns.columns()[i]->width;

    return pos;
}

SkIRect FolderWindow::nameBox(size_t index) const noexcept
{
    const SkIPoint origin { viewOrigin() };
    const SkRect cell { view().cellRect(index).makeOffset(origin.x() + view().offsetX(), origin.y() + view().offsetY()) };

    // Icons: the label's box, below or next to the icon's (see FolderItem)
    if (!rows())
    {
        const IconViewOptions &options { itemOptions() };
        const Int32 lineHeight { IconOptions::LineHeight(options.textSize) };
        const SkISize size { options.gridCell() };

        // The gallery's thumbnails without names: right above them
        if (!options.label)
        {
            const Int32 width { 200 };
            return SkIRect::MakeXYWH(std::max(4, Int32(cell.centerX()) - width / 2), origin.y() - lineHeight - 4, width, lineHeight + 2);
        }

        const AKNode *item { view().cell(index) };
        const Int32 height { item ? static_cast<const FolderItem*>(item)->label.size().height() : lineHeight + 2 };
        const SkIPoint label { options.labelOrigin(size, height) };
        return SkIRect::MakeXYWH(Int32(cell.x()) + label.x(), Int32(cell.y()) + label.y() - 1, options.labelWidth(size), lineHeight + 2);
    }

    // The row: after the icon, as wide as the name column (see FolderListRow), the field's padding around the text
    const ListViewOptions &options { rowOptions() };
    const Int32 column { m_view == View::Columns ? ColumnsView::RowColumns(content.columns.activeColumn()).name : m_columns.name };
    const Int32 icon { options.iconSize > 0 ? options.iconSize + DESK_LIST_GAP : 0 };

    return SkIRect::MakeXYWH(Int32(cell.x()) + DESK_LIST_PADDING + icon - 4, Int32(cell.y()) + 1, std::max(40, column - icon + 8), Int32(cell.height()) - 2);
}

void FolderWindow::placeRename() noexcept
{
    auto &field { renameField() };

    if (!field.active())
        return;

    const auto index { indexOf(field.key()) };

    if (!index)
    {
        field.cancel();
        return;
    }

    // Scrolled out of view: ended, as if clicked elsewhere
    const SkIRect box { nameBox(*index) };
    const SkIRect shown { view().worldRect().makeOffset(-content.worldRect().topLeft()) };
    const bool over { rows() || itemOptions().label };

    if (over && view().layout().calculatedHeight() > 0.f && (box.top() < shown.top() || box.bottom() > shown.bottom()))
    {
        endRename();
        return;
    }

    field.place(box);
}

void FolderWindow::endRename() noexcept
{
    // Both: called when the view changes too
    for (RenameField *field : { &content.gridRenameField, &content.listRenameField })
        if (field->active() && !field->commit())
            field->cancel();
}

/* ------------------------------------- Rubber band ------------------------------------- */

SkPoint FolderWindow::toViewContent(const SkPoint &pos) const noexcept
{
    const SkIRect v { view().worldRect() };
    return SkPoint::Make(pos.x() - v.x() - view().offsetX(), pos.y() - v.y() - view().offsetY());
}

void FolderWindow::updateBand() noexcept
{
    // In the view's content: scrolling keeps its start where it was
    const SkPoint end { toViewContent(AKApp::Get()->pointer().pos()) };
    const SkRect band { SkRect::MakeLTRB(
        std::min(end.x(), m_bandStart.x()), std::min(end.y(), m_bandStart.y()),
        std::max(end.x(), m_bandStart.x()), std::max(end.y(), m_bandStart.y())) };

    // The files it touches: their icon or name (in the list, their row)
    std::unordered_set<std::string> selected { m_bandBase };
    const SkISize gridCell { m_icons.gridCell() };
    const SkIPoint iconOrigin { m_icons.iconOrigin(gridCell) };
    const SkSize iconBox { SkSize::Make(m_icons.iconBox(), m_icons.iconBox()) };

    for (size_t i = 0; i < m_entries.size(); i++)
    {
        const SkRect cell { view().cellRect(i) };

        if (!SkRect::Intersects(cell, band))
            continue;

        bool hit { m_view != View::Icons };

        if (!hit)
        {
            const SkRect icon { SkRect::MakeXYWH(cell.x() + iconOrigin.x(), cell.y() + iconOrigin.y(), iconBox.width(), iconBox.height()) };

            // The name's text if in view (else its whole label, close enough)
            const auto *node { static_cast<const FolderItem*>(view().cell(i)) };
            const Int32 height { node ? node->label.size().height() : m_icons.labelHeight() };
            const SkIPoint label { m_icons.labelOrigin(gridCell, height) };
            const SkRect text { node ? node->label.textBounds() : SkRect::MakeWH(m_icons.labelWidth(gridCell), height) };
            const SkRect name { text.makeOffset(cell.x() + label.x(), cell.y() + label.y()) };

            hit = SkRect::Intersects(icon, band) || SkRect::Intersects(name, band);
        }

        if (hit)
            selected.insert(m_entries[i].key);
    }

    m_selected = std::move(selected);

    for (const auto &[i, cell] : view().visibleCells())
        setCellSelected(*cell, isSelected(i));

    // Shown over the files (content node coordinates), within the view
    const SkIRect v { view().worldRect().makeOffset(-content.worldRect().topLeft()) };
    SkIRect shown { band.makeOffset(v.x() + view().offsetX(), v.y() + view().offsetY()).round() };

    if (!shown.intersect(v))
        shown.setEmpty();

    content.selectionBox.setRect(shown);

    // Near an edge: scrolls (see bandAutoScroll())
    if (!m_bandScrollTimer.running() && bandScrollSpeed() != 0.f)
    {
        m_bandScrollMs = CZTime::Ms();
        m_bandScrollRest = 0.f;
        m_bandScrollTimer.start(16);
    }
}

SkScalar FolderWindow::bandScrollSpeed() const noexcept
{
    const SkScalar y { AKApp::Get()->pointer().pos().y() };
    const SkIRect v { view().worldRect() };
    SkScalar into { 0.f }; // How far into the edge zone (past the edge included), up negative

    if (y < v.top() + DESK_AUTOSCROLL_EDGE)
        into = y - (v.top() + DESK_AUTOSCROLL_EDGE);
    else if (y > v.bottom() - DESK_AUTOSCROLL_EDGE)
        into = y - (v.bottom() - DESK_AUTOSCROLL_EDGE);

    return std::clamp(into * DESK_AUTOSCROLL_SPEED, -DESK_AUTOSCROLL_MAX, DESK_AUTOSCROLL_MAX);
}

void FolderWindow::bandAutoScroll() noexcept
{
    const SkScalar speed { bandScrollSpeed() };

    if (!m_bandActive || speed == 0.f)
        return; // Stopped (started again by updateBand())

    // As far as the time since the last tick allows (whole points, the rest kept)
    const UInt64 now { CZTime::Ms() };
    const SkScalar delta { speed * SkScalar(now - m_bandScrollMs) / 1000.f + m_bandScrollRest };
    m_bandScrollMs = now;
    const Int32 points { Int32(delta) };
    m_bandScrollRest = delta - SkScalar(points);

    // Clamped to the content: at the top or bottom nothing changes (the band is updated by
    // onOffsetChanged when it does)
    if (points != 0)
        view().setOffsetY(Int32(view().offsetY()) - points);

    m_bandScrollTimer.start(16);
}

void FolderWindow::endBand() noexcept
{
    m_bandPossible = false;

    if (!m_bandActive)
        return;

    m_bandActive = false;
    m_bandBase.clear();
    m_bandScrollTimer.stop();
    content.selectionBox.setRect(SkIRect::MakeEmpty());

    if (scene().pointerGrab() == this)
        scene().setPointerGrab(nullptr);

    // The arrow keys continue from one of them
    for (const auto &entry : m_entries)
        if (m_selected.contains(entry.key))
        {
            m_lastSelectedKey = entry.key;
            break;
        }
}

/* ---------------------------------------- Drag & drop ---------------------------------------- */

SkRect FolderWindow::iconRect(size_t index) const noexcept
{
    const SkRect cell { view().cellRect(index) };
    const SkIPoint v { viewOrigin() };
    const SkScalar x { v.x() + view().offsetX() + cell.x() }, y { v.y() + view().offsetY() + cell.y() };

    // The list's at the row's start, centered vertically
    if (rows())
    {
        const Int32 size { rowOptions().iconSize };
        return SkRect::MakeXYWH(x + DESK_LIST_PADDING, y + (cell.height() - size) / 2.f, size, size);
    }

    // The grid's: see FolderItem
    const IconViewOptions &options { itemOptions() };
    const SkIPoint icon { options.iconOrigin(options.gridCell()) };
    return SkRect::MakeXYWH(x + icon.x() + DESK_ICON_PADDING, y + icon.y() + DESK_ICON_PADDING, options.iconSize, options.iconSize);
}

std::shared_ptr<RImage> FolderWindow::iconImage(size_t index) const noexcept
{
    if (!rows())
        if (const AKNode *cell { view().cell(index) })
            if (auto image { static_cast<const FolderItem*>(cell)->icon.image() })
                return image;

    return GetDesk()->assets.icon(m_entries[index]);
}

void FolderWindow::startDrag(size_t grabbed) noexcept
{
    if (m_dnd && m_dnd->dragging())
        return;

    if (!m_dnd)
    {
        m_dnd = std::make_unique<MDND>();
        m_dnd->onFinished.subscribe(this, [this]{ endDrag(); });
        m_dnd->onCancelled.subscribe(this, [this]{ endDrag(); });

        // Other apps (file managers, editors...) get the files as URIs
        m_dnd->onSend = [](const std::string &mimeType, Int32 fd){
            if (mimeType != "text/uri-list")
                return;

            const std::string uris { XDGUri::List(GetDesk()->dragFiles()) };
            [[maybe_unused]] const auto written { write(fd, uris.data(), uris.size()) };
        };
    }

    // The selection, in view order (the grabbed one in front)
    std::vector<size_t> dragged;

    for (size_t i = 0; i < m_entries.size(); i++)
        if (isSelected(i))
            dragged.emplace_back(i);

    if (dragged.empty() || !isSelected(grabbed))
        return;

    // Rows (and the gallery's file) are dragged as icons (over the desktop and other windows: without
    // this one's background)
    const bool icons { m_view == View::Icons };
    IconViewOptions options { icons ? m_icons : IconViewOptions {} };
    options.background = IconViewOptions::Background::Default;
    options.itemInfo = false; // Only the name

    m_dndItem.reset();
    m_dndStack.reset();
    m_gather.reset();
    std::vector<DragGather::Flight> flights; // Surface coordinates until the drag starts

    // Icons: where the grabbed icon was pressed. The list (its rows are wider than the drag icon):
    // the drag icon's top-left corner, a bit inside
    if (!icons)
        m_grabInIcon = { DESK_LIST_DRAG_HOTSPOT, DESK_LIST_DRAG_HOTSPOT };
    else
    {
        const SkPoint press { m_pressPos.x() - content.worldRect().x(), m_pressPos.y() - content.worldRect().y() };
        const SkRect grabIcon { iconRect(grabbed) };
        m_grabInIcon = {
            std::clamp(Int32(press.x() - grabIcon.x()), 0, options.iconSize),
            std::clamp(Int32(press.y() - grabIcon.y()), 0, options.iconSize) };
    }

    if (dragged.size() == 1)
    {
        // Like Finder: the icon and its highlighted name, under the pointer where it was grabbed
        m_dndItem = std::make_unique<FolderItem>(options, m_entries[grabbed], m_dnd.get());
        m_dndItem->layout().setPosition(YGEdgeLeft, 0.f);
        m_dndItem->layout().setPosition(YGEdgeTop, 0.f);
        m_dndItem->icon.setImmediate(!icons); // Not drawn at this size yet: shown right away
        m_dndItem->label.setSelected(true);
        m_dndItem->icon.setOpacity(0.85f);
        m_dndItem->label.setOpacity(0.85f);

        const SkISize cell { options.gridCell() };
        const SkIPoint icon { options.iconOrigin(cell) };
        m_dnd->layout().setWidth(cell.width());
        m_dnd->layout().setHeight(cell.height());
        m_dnd->setHotspot(SkIPoint::Make(icon.x() + DESK_ICON_PADDING + m_grabInIcon.x(),
                                         icon.y() + DESK_ICON_PADDING + m_grabInIcon.y()));
    }
    else
    {
        // Several: the drag starts with the grabbed icon alone while the others in view fly to the
        // pointer (DragGather), then it becomes the whole stack with a count (gatherFinished())
        // The grabbed one in front and the others behind it, the farther the deeper. Those the
        // user sees fly (not those scrolled out of view, however many are dragged); if they're
        // fewer than the stack's layers (DESK_DRAG_STACK_MAX), the nearest hidden ones fill the
        // layers behind them (without flying). The count says how many.
        const SkIRect shown { view().worldRect().makeOffset(-content.worldRect().topLeft()) };
        const auto distance = [grabbed](size_t i){ return i > grabbed ? i - grabbed : grabbed - i; };
        std::vector<size_t> seen, hidden;

        for (size_t i : dragged)
            if (i != grabbed)
                (view().cell(i) && SkRect::Intersects(iconRect(i), SkRect::Make(shown)) ? seen : hidden).emplace_back(i);

        const auto nearest = [&](size_t a, size_t b){ return distance(a) < distance(b); };
        std::sort(seen.begin(), seen.end(), nearest);
        const size_t filling { std::min(hidden.size(), seen.size() < DESK_DRAG_STACK_MAX - 1 ? DESK_DRAG_STACK_MAX - 1 - seen.size() : size_t(0)) };
        std::partial_sort(hidden.begin(), hidden.begin() + filling, hidden.end(), nearest);
        hidden.resize(filling);

        // Back to front: the hidden ones deepest, then those seen (the farthest first)
        std::vector<size_t> stack(hidden.rbegin(), hidden.rend());
        stack.insert(stack.end(), seen.rbegin(), seen.rend());
        m_dragImages.clear();

        for (size_t idx = 0; idx < stack.size(); idx++)
        {
            const size_t i { stack[idx] };
            auto image { iconImage(i) };

            // Never shown yet (it's being loaded): the drag doesn't wait for it
            if (!image)
                continue;

            m_dragImages.emplace_back(std::move(image));

            if (idx < hidden.size())
                continue; // Hidden: in the stack once it's complete

            const Int32 depth { DragStack::LayerDepth(idx, stack.size() + 1) };
            flights.push_back({ m_dragImages.back(), iconRect(i).makeOffset(content.worldRect().x(), content.worldRect().y()), depth });
        }

        m_dragImages.emplace_back(iconImage(grabbed)); // In front
        m_dndStack = std::make_unique<DragStack>(options.iconSize, m_dnd.get());
        setDragImage({ m_dragImages.back() }, 1);
    }

    if (!m_press || !m_dnd->start(*this, *m_press, { DESK_FILES_MIME_TYPE, "text/uri-list" },
                                  CZBitset<MDNDOffer::Action>(MDNDOffer::Copy | MDNDOffer::Move)))
        return;

    // Dimmed meanwhile; their files offered to the targets (disks can't be moved into folders)
    std::vector<fs::path> files;

    for (size_t i : dragged)
    {
        m_dragKeys.insert(m_entries[i].key);

        if (m_entries[i].kind == DeskEntry::Kind::File)
            files.emplace_back(m_entries[i].path);
    }

    GetDesk()->setDragFiles(std::move(files));
    view().reloadItems();

    // The flights relative to the drag icon (under the pointer, at its hotspot)
    if (!flights.empty() && m_dndStack)
    {
        const SkPoint pointer { AKApp::Get()->pointer().pos() };
        const SkPoint icon { pointer.x() - m_dnd->hotspot().x(), pointer.y() - m_dnd->hotspot().y() };

        for (auto &flight : flights)
            flight.from.offset(-icon.x(), -icon.y());

        m_gather = std::make_unique<DragGather>(*m_dnd, SkPoint::Make(m_dndStack->frontOrigin().x(), m_dndStack->frontOrigin().y()),
            options.iconSize, Assets::WindowShadow, std::move(flights), [this]{ gatherFinished(); });
    }
    else if (m_dndStack)
        gatherFinished(); // None in view to fly: the whole stack right away
}

void FolderWindow::setDragImage(const std::vector<std::shared_ptr<RImage>> &images, UInt32 count) noexcept
{
    if (!m_dnd || !m_dndStack)
        return;

    m_dndStack->setItems(images, count);
    const SkISize size { m_dndStack->nodeSize() };
    const SkIPoint front { m_dndStack->frontOrigin() };
    m_dnd->layout().setWidth(size.width());
    m_dnd->layout().setHeight(size.height());
    m_dnd->setHotspot(SkIPoint::Make(front.x() + m_grabInIcon.x(), front.y() + m_grabInIcon.y()));
}

void FolderWindow::gatherFinished() noexcept
{
    // The flyers just landed (hidden): the stack takes their place

    if (m_dnd && m_dnd->dragging() && m_dndStack)
        setDragImage(m_dragImages, UInt32(m_dragKeys.size()));
}

void FolderWindow::endDrag() noexcept
{
    setDropTarget({});
    m_gather.reset();
    stateChanged(); // See syncSelection()

    if (m_dragKeys.empty())
        return;

    m_dragKeys.clear();
    GetDesk()->setDragFiles({});
    view().reloadItems();
}

bool FolderWindow::dragsFrom(MDNDOffer &offer, const fs::path &dir) const noexcept
{
    const auto &files { GetDesk()->dragFiles() };

    if (files.empty() || !(offer.hasMimeType(DESK_FILES_MIME_TYPE) || offer.hasMimeType(DESK_ITEMS_MIME_TYPE)))
        return false;

    return std::all_of(files.begin(), files.end(), [&dir](const fs::path &file){ return Normalized(file.parent_path()) == dir; });
}

const fs::path *FolderWindow::dropFolderAt(const SkPoint &pos) const noexcept
{
    if (const fs::path *folder { content.pathBar.folderAt(pos) })
        return folder;

    if (m_stale || searching())
        return nullptr;

    if (m_view == View::Columns)
    {
        const auto column { content.columns.columnAt(pos) };
        return column ? &content.columns.columns()[*column]->dir : nullptr;
    }

    const AKNode &files { m_view == View::Gallery ? static_cast<const AKNode&>(content.gallery) : view() };
    return SkRect::Make(files.worldRect()).contains(pos.x(), pos.y()) ? &m_dir : nullptr;
}

const DeskEntry *FolderWindow::dropTargetAt(MDNDOffer &offer, const SkPoint &pos) const noexcept
{
    const DeskEntry *target { nullptr };

    if (m_view == View::Columns)
    {
        const auto over { m_stale ? std::nullopt : content.columns.columnAt(pos) };
        const Column *column { over ? content.columns.columns()[*over].get() : nullptr };

        if (const auto index { column && !column->stale ? column->list.indexAt(pos) : std::nullopt })
            target = &(isActive(*column) ? m_entries : column->entries)[*index];
    }
    else if (const auto index { indexAt(pos) })
        target = &m_entries[*index];

    if (!target || !target->isFolder())
        return nullptr;

    // Not into one of the folders dragged
    if (offer.hasMimeType(DESK_FILES_MIME_TYPE) || offer.hasMimeType(DESK_ITEMS_MIME_TYPE))
    {
        const auto &files { GetDesk()->dragFiles() };

        if (std::find(files.begin(), files.end(), target->path) != files.end())
            return nullptr;
    }

    return target;
}

void FolderWindow::setDropTarget(const fs::path &path) noexcept
{
    content.pathBar.setDropTarget({}); // Shown by dragOver() after this

    if (path == m_dropTarget)
        return;

    const fs::path prev { std::exchange(m_dropTarget, path) };

    const auto update = [&](AKGridView &view, const std::vector<DeskEntry> &entries){
        for (const auto &[i, cell] : view.visibleCells())
            if (i < entries.size() && (entries[i].path == prev || entries[i].path == m_dropTarget))
                view.reloadItem(i);
    };

    update(view(), m_entries);

    for (const auto &column : content.columns.columns())
        if (!isActive(*column))
            update(column->list, column->entries);
}

void FolderWindow::clearDropFeedback() noexcept
{
    setDropTarget({});
    sidebar.showInsertionLine(std::nullopt);
    sidebar.setDropTarget(std::nullopt);
}

bool FolderWindow::reorderingFavorite(MDNDOffer &offer) const noexcept
{
    return offer.hasMimeType(DESK_FAVORITE_MIME_TYPE) && !FolderSidebar::DraggedFavorite().empty();
}

void FolderWindow::dragOver(MDNDOffer &offer, const SkPoint &pos) noexcept
{
    auto *desk { GetDesk() };

    // A favorite being reordered: over the favorites, where the line shows
    if (reorderingFavorite(offer))
    {
        clearDropFeedback();

        if (!SkRect::Make(sidebar.list.worldRect()).contains(pos.x(), pos.y()))
        {
            offer.accept("");
            return;
        }

        sidebar.showInsertionLine(sidebar.favoritesIndexAt(pos));
        offer.accept(DESK_FAVORITE_MIME_TYPE);
        offer.setActions(MDNDOffer::Move, MDNDOffer::Move);
        return;
    }

    if (!desk->offersFiles(offer))
    {
        clearDropFeedback();
        offer.accept("");
        return;
    }

    const bool own { !desk->dragFiles().empty() && (offer.hasMimeType(DESK_ITEMS_MIME_TYPE) || offer.hasMimeType(DESK_FILES_MIME_TYPE)) };

    // Over a favorite: into its folder (moved), the row highlighted
    if (const auto favorite { sidebar.favoriteAt(pos) })
    {
        setDropTarget({});
        sidebar.showInsertionLine(std::nullopt);
        sidebar.setDropTarget(favorite);
        desk->acceptFiles(offer, false);
        return;
    }

    sidebar.setDropTarget(std::nullopt);

    // Elsewhere over the favorites: a single folder is added at the end (the line at the bottom).
    // Desk's own drags are known; other apps' files are checked once dropped.
    if (sidebar.overFavorites(pos))
    {
        setDropTarget({});
        std::error_code ec;
        const auto &files { desk->dragFiles() };

        if (own ? files.size() != 1 || !fs::is_directory(files.front(), ec) : desk->foreignFilesType(offer) != "text/uri-list")
        {
            sidebar.showInsertionLine(std::nullopt);
            offer.accept("");
            return;
        }

        sidebar.showInsertionLine(sidebar.favorites.items().size());
        desk->acceptFiles(offer, true);
        offer.setActions(MDNDOffer::Copy, MDNDOffer::Copy);
        return;
    }

    sidebar.showInsertionLine(std::nullopt);

    // Over a folder or disk: into it (moved, copied to disks)
    if (const DeskEntry *target { dropTargetAt(offer, pos) })
    {
        setDropTarget(target->path);
        desk->acceptFiles(offer, target->kind == DeskEntry::Kind::Volume);
        return;
    }

    setDropTarget({});

    // Elsewhere over the files: into the folder shown (files already here stay), or a folder of the
    // path bar. Not over the rest of the sidebar or the toolbar, nor among the matches of a search
    // (from other folders)
    const fs::path *dir { dropFolderAt(pos) };
    const bool accepts { dir && !dragsFrom(offer, *dir) };
    const fs::path *inPath { accepts ? content.pathBar.folderAt(pos) : nullptr };
    content.pathBar.setDropTarget(inPath ? *inPath : fs::path {});

    if (!accepts)
    {
        offer.accept("");
        return;
    }

    desk->acceptFiles(offer, false);
}

void FolderWindow::dropped(MDNDOffer &offer, const SkPoint &pos) noexcept
{
    clearDropFeedback();
    auto *desk { GetDesk() };

    // A favorite reordered: to where the line was
    if (reorderingFavorite(offer))
    {
        if (!SkRect::Make(sidebar.list.worldRect()).contains(pos.x(), pos.y()))
            return;

        const fs::path favorite { FolderSidebar::DraggedFavorite() };
        const size_t index { sidebar.favoritesIndexAt(pos) };

        if (const Int32 fd { offer.receive(DESK_FAVORITE_MIME_TYPE) }; fd >= 0)
            close(fd);

        offer.finish();
        desk->placeFavorites({ favorite }, index);
        return;
    }

    if (!desk->offersFiles(offer))
        return;

    // Into a favorite's folder
    if (const auto favorite { sidebar.favoriteAt(pos) })
    {
        desk->dropInto(*favorite, false, offer);
        return;
    }

    // A new favorite, at the end: a single folder (several files, or a file, are ignored)
    if (sidebar.overFavorites(pos))
    {
        if (const std::string foreign { desk->foreignFilesType(offer) }; !foreign.empty() && foreign != "text/uri-list")
            return;

        const auto files { desk->receiveDrop(offer) };
        std::error_code ec;

        if (files.size() == 1 && fs::is_directory(files.front(), ec))
            desk->placeFavorites(files, sidebar.favorites.items().size());

        return;
    }

    if (const DeskEntry *target { dropTargetAt(offer, pos) })
    {
        const DeskEntry entry { *target };
        desk->dropInto(entry.path, entry.kind == DeskEntry::Kind::Volume, offer);
        return;
    }

    if (const fs::path *dir { dropFolderAt(pos) }; dir && !dragsFrom(offer, *dir))
        desk->dropInto(fs::path(*dir), false, offer);
}

/* ------------------------------------------ Input ------------------------------------------ */

void FolderWindow::pointerMoveEvent(const CZPointerMoveEvent &e)
{
    MToplevel::pointerMoveEvent(e);

    if (!picker())
        sidebar.favoriteMoved();

    if (m_bandActive)
    {
        updateBand();
        return;
    }

    // A file pressed and moved far enough: dragged (the whole selection)
    if (!m_dragPressKey.empty() && m_press && SkPoint::Distance(AKApp::Get()->pointer().pos(), m_pressPos) >= DESK_DRAG_THRESHOLD)
    {
        const auto grabbed { indexOf(m_dragPressKey) };
        m_dragPressKey.clear();
        m_selectOnRelease = false;
        m_pressRenameKey.clear();
        m_lastClickMs = 0;

        if (grabbed)
            startDrag(*grabbed);

        m_press.reset();
        return;
    }

    if (!m_bandPossible || SkPoint::Distance(AKApp::Get()->pointer().pos(), m_bandPressPos) < DESK_DRAG_THRESHOLD)
        return;

    // Dragged far enough: a rubber band (adding to the selection with Ctrl/Shift)
    m_bandPossible = false;
    m_bandActive = true;
    m_selectOnRelease = false;
    m_pressRenameKey.clear();
    m_lastClickMs = 0;
    m_bandBase.clear();

    if (CZKeymap::CtrlHeld() || CZKeymap::ShiftHeld())
        m_bandBase = m_selected;

    scene().setPointerGrab(this);
    updateBand();
}

void FolderWindow::windowStateEvent(const CZWindowStateEvent &e)
{
    MToplevel::windowStateEvent(e);

    if (!e.changes.has(CZWinActivated))
        return;

    // Active: its menus in the menu bar (see MCommands). Inactive: the desktop's, unless another window is active
    if (!e.newState.has(CZWinActivated))
        GetDesk()->windowDeactivated();
    else if (!picker())
        GetDesk()->viewOptionsFollow(this);
}

void FolderWindow::layoutEvent(const CZLayoutEvent &e)
{
    MToplevel::layoutEvent(e);

    // The name column keeps its share of the width (see layoutNameColumn())
    if (e.changes.has(CZLayoutChangeSize))
    {
        layoutNameColumn();
        placeRename();
    }
}

/* -------------------------------------- List columns -------------------------------------- */

void FolderWindow::applyColumns() noexcept
{
    content.listHeader.setColumns(m_columns);

    // Wider than the window: scrolled horizontally
    content.list.setMinContentWidth(FolderListHeader::ContentWidth(m_columns, DESK_WINDOW_LIST_INSET));

    for (const auto &[index, cell] : content.list.visibleCells())
        static_cast<FolderListRow*>(cell)->setColumns(m_columns);

    placeRename();
}

SkScalar FolderWindow::listViewportWidth() const noexcept
{
    // Hidden (the grid shown) it's not laid out: it's as wide as the content node
    const SkScalar list { content.list.visible() ? content.list.layout().calculatedWidth() : 0.f };
    return list > 0.f ? list : std::max(0.f, content.layout().calculatedWidth());
}

void FolderWindow::layoutNameColumn() noexcept
{
    const SkScalar viewport { listViewportWidth() };

    if (viewport <= 0.f)
        return;

    // As wide as chosen plus what the window grew since (minus what it shrank). Never chosen: the
    // room the other columns leave
    const auto &offset { GetDesk()->settings.listNameOffset };
    DeskListColumns others { m_columns };
    others.name = 0;
    const SkScalar width { offset ? viewport + SkScalar(*offset) : viewport - FolderListHeader::ContentWidth(others, DESK_WINDOW_LIST_INSET) };
    const Int32 name { std::max(DESK_LIST_NAME_MIN, Int32(std::lround(width))) };

    if (name == m_columns.name)
        return;

    m_columns.name = name;
    applyColumns();
}

void FolderWindow::pointerButtonEvent(const CZPointerButtonEvent &e)
{
    MToplevel::pointerButtonEvent(e);

    // A favorite pressed (or released): maybe dragged to reorder it (see FolderSidebar::favoriteMoved())
    if (!picker())
        sidebar.favoritePressed(e);

    const SkPoint pos { AKApp::Get()->pointer().pos() };

    // Clicks in the name being edited are its own
    if (renameField().active() && SkRect::Make(renameField().worldRect()).contains(pos.x(), pos.y()))
        return;

    if (!e.pressed)
    {
        m_bandPossible = false;

        if (m_bandActive && e.button == BTN_LEFT)
        {
            endBand();
            m_pressRenameKey.clear();
            return;
        }

        // Not dragged: a click on a file of the selection selects only it
        if (e.button == BTN_LEFT)
        {
            // Later: a double click opens the whole selection instead
            if (m_selectOnRelease && !m_dragPressKey.empty())
            {
                m_selectOnlyKey = m_dragPressKey;
                m_selectOnlyTimer.start(CZMouseSettings::DoubleClickMs());
            }

            m_selectOnRelease = false;
            m_dragPressKey.clear();
            m_press.reset();
            stateChanged(); // See syncSelection()
        }

        // Not a double click (yet): the name clicked is renamed if no other click follows soon
        if (e.button == BTN_LEFT && !m_pressRenameKey.empty())
        {
            m_renameCandidate = std::move(m_pressRenameKey);
            m_renameTimer.start(CZMouseSettings::DoubleClickMs());
        }

        m_pressRenameKey.clear();
        return;
    }

    m_renameTimer.stop();
    m_renameCandidate.clear();
    m_pressRenameKey.clear();
    m_bandPossible = false;
    m_dragPressKey.clear();
    m_press.reset();
    m_selectOnRelease = false;

    // Elsewhere: the name being edited is done (renamed if possible)
    endRename();

    // A favorite of the sidebar right clicked: its menu (like Finder's)
    if (e.button == BTN_RIGHT && !picker())
        if (const auto favorite { sidebar.favoriteAt(pos) })
        {
            openFavoriteMenu(*favorite, e);
            return;
        }

    // The path bar: a folder is opened with a click, the file selected with a double click
    if (const DeskEntry *over { content.pathBar.entryAt(pos) })
    {
        const DeskEntry entry { *over };

        if (e.button == BTN_RIGHT)
            openPathMenu(entry, e);
        else if (e.button == BTN_LEFT && content.pathBar.pressed(entry))
        {
            if (entry.isFolder())
                go(entry.path);
            else
                openSelection();
        }

        return;
    }

    // A column title of the list: sorted by it (again: reversed)
    if (e.button == BTN_LEFT && content.listHeaderClip.visible())
        if (const auto column { content.listHeader.columnAt(pos) })
        {
            sortBy(*column, *column == m_sortColumn ? !m_sortAscending : true);
            return;
        }

    // The file shown large, next to the columns or by the gallery: like its row or its thumbnail
    const bool onPreview { !m_stale && ((m_view == View::Columns && content.columns.preview.visible() && content.columns.preview.imageContains(pos)) ||
                                        (m_view == View::Gallery && m_galleryIndex < m_entries.size() && content.gallery.image.imageContains(pos))) };
    bool switched { false };

    if (m_view == View::Columns && !onPreview)
    {
        if (e.button == BTN_RIGHT)
            if (const auto divider { content.columns.dividerAtPointer() })
            {
                openDividerMenu(*divider, e);
                return;
            }

        const auto column { m_stale ? std::nullopt : content.columns.columnAt(pos) };

        // Its folder isn't read yet
        if (!column || content.columns.columns()[*column]->stale)
            return;

        // Another column: the active one now
        if (*column != content.columns.active())
        {
            activateColumn(*column);
            switched = true;
        }
    }

    // Over the files: the window's keys from now on
    if (!onPreview && !SkRect::Make(view().worldRect()).contains(pos.x(), pos.y()))
        return;

    // The view's scroll bars are dragged by themselves (no selection change, no rubber band)
    if (view().verticalBar().hasPointerFocus() || view().horizontalBar().hasPointerFocus())
        return;

    setKeyboardFocus(true);
    const auto target { !onPreview ? indexAt(pos) : m_view == View::Gallery ? std::optional<size_t>(m_galleryIndex) :
                        m_selected.empty() ? std::nullopt : indexOf(*m_selected.begin()) };

    if (e.button == BTN_RIGHT)
    {
        if (target)
        {
            if (!isSelected(*target))
                selectOnly(target);

            // In a file chooser: only renaming (see openItemsMenu())
            openItemsMenu(e);
        }
        else
        {
            // The gallery always shows one
            if (m_view != View::Gallery)
                clearSelection();

            openFolderMenu(e);
        }
        return;
    }

    if (e.button != BTN_LEFT)
        return;

    // Icons: away from them (and their names), a rubber band may start (see pointerMoveEvent()).
    // Not in the list: its rows are dragged from anywhere.
    if (!target && m_view == View::Icons && allowsMultipleSelection())
    {
        m_bandPossible = true;
        m_bandPressPos = pos;
        m_bandStart = toViewContent(pos);
    }

    if (!target)
    {
        m_lastClickMs = 0;

        if (!CZKeymap::CtrlHeld() && !CZKeymap::ShiftHeld() && m_view != View::Gallery)
            clearSelection();

        return;
    }

    const UInt64 now { CZTime::Ms() };

    const std::string &key { m_entries[*target].key };
    const bool multiple { allowsMultipleSelection() };
    const bool ctrlHeld { multiple && CZKeymap::CtrlHeld() }, shiftHeld { multiple && CZKeymap::ShiftHeld() };

    // The name of the only file selected: renamed on release (see above)
    if (!ctrlHeld && !shiftHeld && !onPreview && !switched && m_selected.size() == 1 && isSelected(*target))
    {
        bool onName { false };

        if (rows())
            onName = nameBox(*target).makeOffset(content.worldRect().topLeft()).contains(Int32(pos.x()), Int32(pos.y()));
        else if (const AKNode *cell { view().cell(*target) })
            onName = static_cast<const FolderItem*>(cell)->nameContains(pos);

        if (onName)
            m_pressRenameKey = key;
    }

    // Double click: open (Ctrl: folders in a new window). On a file of the selection: all of it
    if (m_lastClickKey == key && now - m_lastClickMs <= CZMouseSettings::DoubleClickMs())
    {
        m_pressRenameKey.clear();
        m_lastClickMs = 0;
        m_selectOnlyTimer.stop();
        m_selectOnlyKey.clear();

        if (!isSelected(*target))
            selectOnly(target);

        openSelection(CZKeymap::CtrlHeld());
        return;
    }

    // Another click: the previous one's selection first
    selectOnlyNow();

    m_lastClickMs = now;
    m_lastClickKey = key;

    // Not the icons: Shift selects a range (from the last one clicked), Ctrl adds or removes one
    if (m_view != View::Icons && shiftHeld && !ctrlHeld)
        selectRange(*target);
    else if (ctrlHeld || shiftHeld)
    {
        const bool selected { !isSelected(*target) };
        setSelected(*target, selected);

        if (!selected)
            return; // Nothing to drag

        m_lastSelectedKey = key;
        m_anchorKey = key;
    }
    else if (!isSelected(*target))
        selectOnly(target);
    else
        m_selectOnRelease = true; // Maybe a drag of the whole selection

    // Files aren't dragged out of a file chooser
    if (picker())
    {
        m_selectOnRelease = false;
        return;
    }

    // Maybe the start of a drag (see pointerMoveEvent())
    m_dragPressKey = key;
    m_press = std::static_pointer_cast<CZPointerButtonEvent>(e.copy());
    m_pressPos = pos;
}

void FolderWindow::keyboardKeyEvent(const CZKeyboardKeyEvent &e)
{
    MToplevel::keyboardKeyEvent(e);

    // Typing a name (see RenameField), or the key that just closed it
    if (!e.isPressed || renameOwnsKey(e))
        return;

    // Typing a search: the field's keys (Escape clears it, Enter searches now). Down: to the files
    if (content.searchField.editor.hasKeyboardFocus())
    {
        if (e.code == KEY_DOWN && !m_entries.empty())
        {
            setKeyboardFocus(true);
            moveSelection(0, 1);
        }

        return;
    }

    // A text of the preview being selected: its keys. Any other: the files' again
    for (PreviewPane *pane : { &content.columns.preview, &content.gallery.pane })
        if (pane->textFocused())
        {
            if (pane->textOwnsKey(e))
                return;

            setKeyboardFocus(true);
        }

    // The menus' shortcuts (those held open a single info window)
    if (e.isRepeat && commands.match(e) == "info")
        return;

    if (commands.handleKey(e))
        return;

    // Other keys (like Finder's)
    const bool ctrl { CZKeymap::CtrlHeld() }, shift { CZKeymap::ShiftHeld() }, alt { CZKeymap::AltHeld() };

    if (ctrl && shift)
        return;

    switch (e.code)
    {
    case KEY_ENTER:
    case KEY_KPENTER:
        if (!e.isRepeat)
            openSelection(ctrl);
        break;
    case KEY_DOWN:
        if (ctrl)
            openSelection();
        else
            moveSelection(0, 1);
        break;
    case KEY_UP:
        if (alt)
            goUp();
        else if (!ctrl)
            moveSelection(0, -1);
        break;
    case KEY_LEFT:
        if (alt)
            goBack();
        else if (m_view == View::Columns)
        {
            if (!m_stale && content.columns.active() > 0)
                activateColumn(content.columns.active() - 1);
        }
        else
            moveSelection(-1, 0);
        break;
    case KEY_RIGHT:
        if (alt)
            goForward();
        else if (m_view == View::Columns)
        {
            // The folder selected (just now, maybe): its column, from the first file
            syncSelection();

            if (m_stale || !content.columns.child())
                break;

            activateChild();
            m_selectFirstWhenLoaded = m_scanId != 0;

            if (!m_scanId && !m_entries.empty())
                selectOnly(0);
        }
        else
            moveSelection(1, 0);
        break;
    case KEY_BACKSPACE:
        if (!ctrl)
            goUp();
        break;
    case KEY_DELETE:
        if (!picker())
            trashSelection();
        break;
    case KEY_ESC:
        if (m_view != View::Gallery)
            clearSelection();
        break;
    // In a file chooser, whose menus don't have them
    case KEY_F2:
        if (picker())
            renameSelection();
        break;
    case KEY_O:
        if (picker() && ctrl)
            openSelection();
        break;
    case KEY_F:
        if (picker() && ctrl)
            focusSearch();
        break;
    default:
        break;
    }
}

/* ------------------------------------------ Menus ------------------------------------------ */

void FolderWindow::infoSelection() noexcept
{
    if (const auto entries { selectedEntries() }; !entries.empty())
        GetDesk()->showInfo(entries);
    else
        GetDesk()->showInfo(folder());
}

void FolderWindow::openItemsMenu(const CZPointerButtonEvent &event) noexcept
{
    if (!m_menu)
        m_menu = std::make_unique<ContextMenu>();

    const SkPoint pos { AKApp::Get()->pointer().pos() };
    const auto entries { selectedEntries() };

    if (entries.empty())
        return;

    // Copied: the items may be gone when an action runs
    std::vector<DeskEntry> copies;

    for (const DeskEntry *e : entries)
        copies.emplace_back(*e);

    // A file chooser: nothing to do with files but choosing them, and renaming them
    if (picker())
    {
        if (entries.size() != 1 || entries.front()->kind != DeskEntry::Kind::File || entries.front()->launcher)
            return;

        m_menu->open(*this, SkIPoint::Make(Int32(pos.x()), Int32(pos.y())), event, [this](ContextMenu &menu){
            menu.addAction("Rename", [this]{ renameSelection(); });
        });
        return;
    }

    m_menu->open(*this, SkIPoint::Make(Int32(pos.x()), Int32(pos.y())), event, [this, copies](ContextMenu &menu){
        auto *desk { GetDesk() };
        const bool single { copies.size() == 1 };
        const DeskEntry &first { copies.front() };
        const bool folder { first.isFolder() };

        menu.addAction("Open", [this]{ openSelection(); });

        if (single && folder)
        {
            menu.addAction("Open in New Window", [this]{ openSelection(true); });
            menu.addAction("Launch Terminal from Here", [dir = first.path]{ GetDesk()->openTerminal(dir); });
        }

        menu.addAction("Get Info", [this]{ infoSelection(); });

        // Other apps that can open it (the default one is "Open").
        if (single && !folder && !first.launcher)
        {
            auto apps { desk->appsFor(first) };
            size_t shown { 0 };

            for (size_t i = 1; i < apps.size() && shown < 4; i++)
            {
                if (apps[i]->noDisplay)
                    continue;

                menu.addAction("Open With " + apps[i]->name, [entry = first, app = apps[i]]{
                    GetDesk()->openWith(entry, app);
                });
                shown++;
            }
        }

        if (single && !folder && (Assets::HasThumbnail(first.mimeType) || first.mimeType == "image/svg+xml"))
        {
            menu.addDivider();
            menu.addAction("Set Desktop Picture", [path = first.path]{ GetDesk()->setPicture(path); });
        }

        std::vector<const DeskEntry*> all;

        for (const DeskEntry &e : copies)
            all.emplace_back(&e);

        Archiver::AddMenuItems(menu, all, this);

        // The clipboard (see Desk::copyFiles())
        if (std::any_of(copies.begin(), copies.end(), [](const DeskEntry &e){ return e.kind == DeskEntry::Kind::File; }))
        {
            menu.addDivider();
            menu.addAction("Cut", [this]{ copySelection(true); });
            menu.addAction("Copy", [this]{ copySelection(false); });
        }

        // In place (see renameSelection())
        if (single && first.kind == DeskEntry::Kind::File && !first.launcher)
        {
            menu.addDivider();
            menu.addAction("Rename", [this]{ renameSelection(); });
        }

        menu.addDivider();
        menu.addAction("Move to Trash", [this]{ trashSelection(); });
    });
}

void FolderWindow::openDividerMenu(size_t column, const CZPointerButtonEvent &event) noexcept
{
    if (!m_menu)
        m_menu = std::make_unique<ContextMenu>();

    const SkPoint pos { AKApp::Get()->pointer().pos() };

    m_menu->open(*this, SkIPoint::Make(Int32(pos.x()), Int32(pos.y())), event, [this, column](ContextMenu &menu){
        menu.addAction("Right Size This Column", [this, column]{ content.columns.rightSize(column); });
        menu.addAction("Right Size All Columns Individually", [this]{ content.columns.rightSizeAll(); });
        menu.addAction("Right Size All Columns Equally", [this]{ content.columns.rightSizeEqually(); });
    });
}

void FolderWindow::openFavoriteMenu(const fs::path &folder, const CZPointerButtonEvent &event) noexcept
{
    if (!m_menu)
        m_menu = std::make_unique<ContextMenu>();

    const SkPoint pos { AKApp::Get()->pointer().pos() };

    m_menu->open(*this, SkIPoint::Make(Int32(pos.x()), Int32(pos.y())), event, [folder](ContextMenu &menu){
        menu.addAction("Open in New Window", [folder]{ GetDesk()->openFolder(folder, true); });
        menu.addDivider();
        menu.addAction("Remove from Sidebar", [folder]{ GetDesk()->removeFavorite(folder); });
    });
}

void FolderWindow::openPathMenu(const DeskEntry &entry, const CZPointerButtonEvent &event) noexcept
{
    if (!m_menu)
        m_menu = std::make_unique<ContextMenu>();

    const SkPoint pos { AKApp::Get()->pointer().pos() };

    m_menu->open(*this, SkIPoint::Make(Int32(pos.x()), Int32(pos.y())), event, [this, entry](ContextMenu &menu){
        const fs::path path { entry.path };

        if (entry.isFolder())
        {
            menu.addAction("Open", [this, path]{ go(path); });
            menu.addAction("Open in New Window", [path]{ GetDesk()->openFolder(path, true); });
            menu.addDivider();
            menu.addAction("Get Info", [path]{ GetDesk()->showInfo(path); });
            menu.addAction("Launch Terminal from Here", [path]{ GetDesk()->openTerminal(path); });
        }
        else
        {
            menu.addAction("Open", [this]{ openSelection(); });
            menu.addDivider();
            menu.addAction("Get Info", [path]{ GetDesk()->showInfo(path); });
        }
    });
}

void FolderWindow::openFolderMenu(const CZPointerButtonEvent &event) noexcept
{
    if (!m_menu)
        m_menu = std::make_unique<ContextMenu>();

    const SkPoint pos { AKApp::Get()->pointer().pos() };

    m_menu->open(*this, SkIPoint::Make(Int32(pos.x()), Int32(pos.y())), event, [this](ContextMenu &menu){
        menu.addAction("New Folder", [this]{ newFolder(); });

        if (picker())
        {
            menu.addAction("Show Hidden Files", [this]{ setShowsHidden(!m_showsHidden); }).setChecked(m_showsHidden);
            return;
        }

        menu.addAction("Get Info", [dir = m_dir]{ GetDesk()->showInfo(dir); });
        menu.addAction("Paste", [this]{ paste(); }, GetDesk()->canPaste());
        menu.addDivider();
        menu.addAction("Show Hidden Files", [this]{ setShowsHidden(!m_showsHidden); }).setChecked(m_showsHidden);
        menu.addAction("Open in New Window", [dir = m_dir]{ GetDesk()->openFolder(dir, true); });
        menu.addAction("Launch Terminal from Here", [dir = m_dir]{ GetDesk()->openTerminal(dir); });
        menu.addDivider();
        menu.addAction("Show View Options", [this]{ GetDesk()->toggleViewOptions(this); }).setChecked(GetDesk()->showsViewOptions());
    });
}
