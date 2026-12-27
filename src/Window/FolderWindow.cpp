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

    m_rescanTimer.setCallback([this](CZTimer*){ rescan(); });
    m_staleTimer.setCallback([this](CZTimer*){ clearStale(); });
    m_bandScrollTimer.setCallback([this](CZTimer*){ bandAutoScroll(); });
    content.selectionBox.setWindowColors();

    // The search field (a file chooser has its own, see FilePicker)
    m_searchTimer.setCallback([this](CZTimer*){ searchFor(content.searchField.text()); });

    if (picker())
        content.searchField.setVisible(false);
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
    for (AKGridView *v : { static_cast<AKGridView*>(&content.grid), static_cast<AKGridView*>(&content.list) })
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

    // The icons: cells bound to the files in view
    content.grid.makeCell = [this]{ return std::make_unique<FolderItem>(m_icons); };
    content.grid.bindCell = [this](AKNode &cell, size_t index){
        auto &item { static_cast<FolderItem&>(cell) };
        item.setOptions(m_icons);
        item.setEntry(m_entries[index]);
        item.setSelected(isSelected(index));

        // Dragged (see startDrag()) or a drop target
        const std::string &key { m_entries[index].key };
        item.setDimmed(m_dragKeys.contains(key));
        item.setDropTarget(key == m_dropTargetKey);

        // Its name being edited: the field is over it (see renameSelection())
        const auto &field { content.gridRenameField };
        item.label.setOpacity(field.active() && field.key() == key ? 0.f : 1.f);
    };

    // The rows: cells bound to the files in view
    content.list.makeCell = []{ return std::make_unique<FolderListRow>(); };
    content.list.bindCell = [this](AKNode &cell, size_t index){
        auto &row { static_cast<FolderListRow&>(cell) };
        row.setOptions(m_list);
        row.setColumns(m_columns);
        row.setEntry(m_entries[index]);
        row.setSelected(isSelected(index));
        row.setDimmed(m_dragKeys.contains(m_entries[index].key));
        row.setDropTarget(m_entries[index].key == m_dropTargetKey);
    };

    content.viewSwitch.onSelected.subscribe(this, [this](size_t index){ setListView(index == 1); });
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
    // of the folder. A file chooser's are always the original ones
    m_windowListView = m_listView = desk->settings.listView;
    applyIcons(m_icons, true);
    applyList(m_list, true);
    showView(m_listView);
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

            while (read(fd, buf, sizeof(buf)) > 0) {}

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

    // At the right (like Finder's): Empty (the trash only), then Grid or List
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

    if (const auto index { indexOf(name) })
        selectOnly(index);
    else if (m_scanId)
        m_selectWhenLoaded = name; // Still reading the folder
}

void FolderWindow::go(const fs::path &requested) noexcept
{
    const fs::path dir { Normalized(requested) };

    if (dir == m_dir)
        return;

    std::error_code ec;

    if (!fs::is_directory(dir, ec))
    {
        // E.g. a favorite that was deleted meanwhile
        sidebar.setCurrentFolder(m_dir);
        return;
    }

    m_backStack.push_back(m_dir);
    m_forwardStack.clear();
    navigate(dir);
    updateNavigation();
}

void FolderWindow::goBack() noexcept
{
    if (m_backStack.empty())
        return;

    const fs::path dir { m_backStack.back() };
    m_backStack.pop_back();
    m_forwardStack.push_back(m_dir);

    // The folder we come from selected (like Finder)
    navigate(dir, m_dir.parent_path() == dir ? m_dir.filename().string() : std::string {});
    updateNavigation();
}

void FolderWindow::goForward() noexcept
{
    if (m_forwardStack.empty())
        return;

    const fs::path dir { m_forwardStack.back() };
    m_forwardStack.pop_back();
    m_backStack.push_back(m_dir);
    navigate(dir);
    updateNavigation();
}

void FolderWindow::goUp() noexcept
{
    if (!m_dir.has_parent_path() || m_dir.parent_path() == m_dir)
        return;

    const std::string from { m_dir.filename().string() };
    m_backStack.push_back(m_dir);
    m_forwardStack.clear();
    navigate(m_dir.parent_path(), from);
    updateNavigation();
}

void FolderWindow::navigate(const fs::path &requested, const std::string &select) noexcept
{
    const fs::path dir { Normalized(requested) };
    content.gridRenameField.cancel();
    content.listRenameField.cancel();
    endBand();
    stopSearch(); // Within the folder shown
    m_renameTimer.stop();
    m_renameCandidate.clear();
    m_dir = dir;
    m_lastClickMs = 0;

    updateTitle();
    content.emptyTrash.setVisible(!picker() && showsTrash());
    content.emptyTrash.setEnabled(false); // Until it's read (see showEntries())
    sidebar.setCurrentFolder(dir);

    // A new folder: the previous one's files stay in view until it's read (see m_stale), unselected
    forgetSelection();
    m_selectWhenLoaded = select;
    m_renameWhenLoaded = false;

    if (!m_entries.empty())
    {
        m_stale = true;
        m_staleTimer.start(DESK_STALE_VIEW_MS);
    }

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

    if (m_optionsPending)
        applyViewOptions();
}

void FolderWindow::updateTitle() noexcept
{
    const std::string name { GetDesk()->displayName(m_dir) };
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

    if (m_watch >= 0)
        inotify_rm_watch(m_inotify, m_watch);

    m_watch = inotify_add_watch(m_inotify, m_dir.c_str(),
        IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE | IN_ATTRIB | IN_DELETE_SELF | IN_MOVE_SELF);

    if (m_watch < 0)
        Log(CZWarning, CZLN, "Can't watch {}: {}", m_dir.string(), strerror(errno));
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
    navigate(dir);
    updateNavigation();
    return true;
}

void FolderWindow::rescan() noexcept
{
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
    }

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

    // Lists: the whole row
    if (!index || m_listView)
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
    if (m_entries.empty() || m_stale)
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
    if (m_listView)
        static_cast<FolderListRow&>(cell).setSelected(selected);
    else
        static_cast<FolderItem&>(cell).setSelected(selected);
}

/* ---------------------------------------- Views ---------------------------------------- */

void FolderWindow::setListView(bool list) noexcept
{
    // Chosen: this window's from now on, and the next ones'
    m_windowListView = list;

    if (list == m_listView)
        return;

    showView(list);
    applySort();
    updateFolderSizes();
    GetDesk()->settings.listView = list;
    GetDesk()->saveSettings();
    onViewChanged.notify();
}

void FolderWindow::showView(bool list) noexcept
{
    stateChanged();

    const bool changed { m_listView != list };
    const size_t count { m_entries.size() };

    if (changed)
    {
        endRename();
        endBand();
        content.listHeader.endResize();
    }

    // The other view lets its cells go
    view().setItemCount(0);
    m_listView = list;
    content.viewSwitch.setListView(list);

    content.grid.setVisible(!list);
    content.list.setVisible(list);
    content.listHeaderClip.setVisible(list);
    content.gridBackground.setVisible(!list && m_icons.background != IconViewOptions::Background::Default);
    view().setItemCount(count);

    if (list)
        layoutNameColumn();

    // The shadows follow the view shown (below the list's titles in the list)
    content.toolbarShadow.setHeaderSize(MSidebar::HeaderHeight + (list ? DESK_LIST_HEADER_HEIGHT : 0));
    content.toolbarShadow.showWhileScrolled(&view());

    // The selection in view
    if (const auto selected { indexOf(m_lastSelectedKey) }; selected && isSelected(*selected))
        view().scrollToItem(*selected);
}

/* -------------------------------------- View options -------------------------------------- */

FolderOptions &FolderWindow::ownOptions() noexcept
{
    return GetDesk()->settings.folders[m_dir.string()];
}

bool FolderWindow::hasOwnOptions() const noexcept
{
    const auto *own { picker() ? nullptr : GetDesk()->settings.folderOptions(m_dir) };
    return own && (m_listView ? own->list.has_value() : own->icons.has_value());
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

    // Sorted by another column in this window: it goes on in the folders without their own
    if (m_windowSort)
    {
        if (!own || !own->icons)
            std::tie(icons.sort, icons.ascending) = *m_windowSort;

        if (!own || !own->list)
            std::tie(list.sort, list.ascending) = *m_windowSort;
    }

    const auto always { settings.alwaysOpenView(m_dir) };
    const bool listView { always == FolderOptions::View::Any ? m_windowListView : always == FolderOptions::View::List };

    applyIcons(icons);
    applyList(list);

    // A view chosen for another folder ends with it; one chosen by hand here stays until then
    if (listView != m_listView && (m_dir != m_optionsDir || always != m_optionsView))
        showView(listView);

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
    const auto shown { m_listView || m_stale ? std::nullopt : indexOf(m_lastSelectedKey) };
    grid.setCellSize(SkSize::Make(m_icons.gridCell()));

    if (force || old.columnGap() != m_icons.columnGap() || old.rowGap() != m_icons.rowGap())
        grid.setSpacing(m_icons.columnGap(), m_icons.rowGap());

    // Behind the icons. The window's or a color: opaque rows, faster to draw
    const bool colored { m_icons.background == Background::Color };
    content.gridBackground.setColor(colored ? CZAdaptiveColor(m_icons.color | 0xFF000000) : AKTheme::WindowBackground);
    content.gridBackground.setVisible(!m_listView && m_icons.background != Background::Default);
    m_pictureRequest.reset();

    // Loaded in the background: the current one, if any, stays meanwhile
    if (m_icons.background == Background::Picture)
        m_pictureRequest = GetDesk()->assets.picture(m_icons.picture, DESK_WINDOW_PICTURE_SIZE, Settings::Fit::Cover,
            [this](std::shared_ptr<RImage> image, ABError){ showGridPicture(std::move(image)); });

    if (!m_pictureRequest || m_pictureRequest->image() || !m_pictureRequest->pending())
        showGridPicture(m_pictureRequest ? m_pictureRequest->image() : nullptr);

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
    content.listRenameField.setTextOptions(options.textSize);
    layoutNameColumn();
    applyColumns();
    content.list.reloadItems();
    placeRename();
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
        GetDesk()->settings.folders.erase(m_dir.string());

    GetDesk()->viewOptionsChanged();
}

void FolderWindow::useOptionsAsDefaults() noexcept
{
    auto &settings { GetDesk()->settings };

    if (m_listView)
        settings.listOptions = m_list;
    else
        settings.iconView = m_icons;

    // Its own aren't needed anymore
    if (const auto it { settings.folders.find(m_dir.string()) }; it != settings.folders.end())
    {
        if (m_listView)
            it->second.list.reset();
        else
            it->second.icons.reset();

        if (it->second.empty())
            settings.folders.erase(it);
    }

    m_windowSort.reset();
    GetDesk()->viewOptionsChanged();
}

void FolderWindow::updateFolderSizes() noexcept
{
    const bool wanted { m_listView && m_list.calculateSizes };

    if (picker())
        return;

    if (!wanted)
        GetDesk()->details->cancelSizes(this);

    bool changed { false };

    for (DeskEntry &entry : m_entries)
    {
        if (entry.kind != DeskEntry::Kind::File || entry.launcher || entry.mimeType != "inode/directory")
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
    if (!m_listView || !m_list.calculateSizes || m_stale)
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
    // A folder with its own options: one of them. Else this window's (see applyViewOptions())
    if (hasOwnOptions())
    {
        auto &own { ownOptions() };

        if (m_listView)
            std::tie(own.list->sort, own.list->ascending) = std::pair { column, ascending };
        else
            std::tie(own.icons->sort, own.icons->ascending) = std::pair { column, ascending };

        GetDesk()->viewOptionsChanged();
        return;
    }

    m_windowSort = { column, ascending };
    std::tie(m_icons.sort, m_icons.ascending) = *m_windowSort;
    std::tie(m_list.sort, m_list.ascending) = *m_windowSort;
    applySort();
    onViewChanged.notify();
}

void FolderWindow::applySort() noexcept
{
    const SortColumn column { m_listView ? m_list.sort : m_icons.sort };
    const bool ascending { m_listView ? m_list.ascending : m_icons.ascending };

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

    if (const auto selected { indexOf(m_lastSelectedKey) }; selected && isSelected(*selected))
        view().scrollToItem(*selected);
}

void FolderWindow::sortEntries() noexcept
{
    const auto byName = [](const DeskEntry &a, const DeskEntry &b) {
        return strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
    };

    // Searching: the matches of the folder first, then those of its subfolders, level by level
    // (their keys are their paths, see FileSearch)
    const bool byDepth { searching() };
    const auto depth = [](const DeskEntry &e) { return std::count(e.key.begin(), e.key.end(), '/'); };

    // Ties by name (always ascending, like Finder)
    std::stable_sort(m_entries.begin(), m_entries.end(), [&](const DeskEntry &a, const DeskEntry &b) {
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

    m_indexByKey.clear();

    for (size_t i = 0; i < m_entries.size(); i++)
        m_indexByKey[m_entries[i].key] = i;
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

        if (e->kind == DeskEntry::Kind::Volume || (!e->launcher && e->mimeType == "inode/directory"))
        {
            go(e->path);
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
        if (!isSelected(i) || e.kind == DeskEntry::Kind::Volume || (!e.launcher && e.mimeType == "inode/directory"))
            continue;

        // Only those in view: from where their icon node is drawn (surface coordinates, like the
        // subsurface's position)
        const AKNode *cell { view().cell(i) };

        if (!cell)
            continue;

        const SkRect icon { SkRect::Make(m_listView ? static_cast<const FolderListRow*>(cell)->icon.worldRect()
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
        GetDesk()->pasteInto(m_dir);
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
    if (m_listView)
    {
        content.listRenameField.begin(m_entries[*index], nameBox(*index));
        return;
    }

    // The label hidden meanwhile (see the grid's bindCell)
    content.gridRenameField.begin(m_entries[*index], nameBox(*index), [this, key = m_entries[*index].key](bool){
        if (const auto i { indexOf(key) })
            content.grid.reloadItem(*i);
    });
}

SkIRect FolderWindow::nameBox(size_t index) const noexcept
{
    // Icons: the label's box, below or next to the icon's (see FolderItem)
    if (!m_listView)
    {
        const SkRect cell { content.grid.cellRect(index) };
        const SkIRect grid { content.grid.worldRect().makeOffset(-content.worldRect().topLeft()) };
        const Int32 lineHeight { IconOptions::LineHeight(m_icons.textSize) };
        const AKNode *item { content.grid.cell(index) };
        const Int32 height { item ? static_cast<const FolderItem*>(item)->label.size().height() : lineHeight + 2 };
        const SkISize size { m_icons.gridCell() };
        const SkIPoint label { m_icons.labelOrigin(size, height) };
        return SkIRect::MakeXYWH(Int32(grid.x() + content.grid.offsetX() + cell.x()) + label.x(),
                                 Int32(grid.y() + content.grid.offsetY() + cell.y()) + label.y() - 1,
                                 m_icons.labelWidth(size), lineHeight + 2);
    }

    // The row (content coordinates): its cell in the list, scrolled
    const SkRect cell { content.list.cellRect(index) };
    const SkIRect list { content.list.worldRect().makeOffset(-content.worldRect().topLeft()) };
    const SkScalar x { list.x() + content.list.offsetX() + cell.x() };
    const SkScalar y { list.y() + content.list.offsetY() + cell.y() };

    // After the icon, as wide as the name column (see FolderListRow), the field's padding around the text
    const SkScalar nameX { x + DESK_LIST_PADDING + m_list.iconSize + DESK_LIST_GAP };
    const SkScalar nameWidth { SkScalar(m_columns.name - m_list.iconSize - DESK_LIST_GAP) };

    return SkIRect::MakeXYWH(Int32(nameX) - 4, Int32(y) + 1, std::max(40, Int32(nameWidth) + 8), Int32(cell.height()) - 2);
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

    if (view().layout().calculatedHeight() > 0.f && (box.top() < shown.top() || box.bottom() > shown.bottom()))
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

        bool hit { m_listView };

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
    const SkIRect v { view().worldRect().makeOffset(-content.worldRect().topLeft()) };
    const SkScalar x { v.x() + view().offsetX() + cell.x() }, y { v.y() + view().offsetY() + cell.y() };

    // The list's at the row's start, centered vertically
    if (m_listView)
        return SkRect::MakeXYWH(x + DESK_LIST_PADDING, y + (cell.height() - m_list.iconSize) / 2.f, m_list.iconSize, m_list.iconSize);

    // The grid's: see FolderItem
    const SkIPoint icon { m_icons.iconOrigin(m_icons.gridCell()) };
    return SkRect::MakeXYWH(x + icon.x() + DESK_ICON_PADDING, y + icon.y() + DESK_ICON_PADDING, m_icons.iconSize, m_icons.iconSize);
}

std::shared_ptr<RImage> FolderWindow::iconImage(size_t index) const noexcept
{
    if (!m_listView)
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

            const std::string uris { Desk::URIList(GetDesk()->dragFiles()) };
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

    // Rows are dragged as icons (over the desktop and other windows: without this one's background)
    IconViewOptions options { m_listView ? IconViewOptions {} : m_icons };
    options.background = IconViewOptions::Background::Default;
    options.itemInfo = false; // Only the name

    m_dndItem.reset();
    m_dndStack.reset();
    m_gather.reset();
    std::vector<DragGather::Flight> flights; // Surface coordinates until the drag starts

    // Icons: where the grabbed icon was pressed. The list (its rows are wider than the drag icon):
    // the drag icon's top-left corner, a bit inside
    if (m_listView)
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
        m_dndItem->icon.setImmediate(m_listView); // Not drawn at this size yet: shown right away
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

    if (m_dragKeys.empty())
        return;

    m_dragKeys.clear();
    GetDesk()->setDragFiles({});
    view().reloadItems();
}

bool FolderWindow::dragsFromHere(MDNDOffer &offer) const noexcept
{
    const auto &files { GetDesk()->dragFiles() };

    if (files.empty() || !(offer.hasMimeType(DESK_FILES_MIME_TYPE) || offer.hasMimeType(DESK_ITEMS_MIME_TYPE)))
        return false;

    return std::all_of(files.begin(), files.end(), [this](const fs::path &file){ return Normalized(file.parent_path()) == m_dir; });
}

std::optional<size_t> FolderWindow::dropTargetAt(MDNDOffer &offer, const SkPoint &pos) const noexcept
{
    const auto index { indexAt(pos) };

    if (!index)
        return std::nullopt;

    const DeskEntry &entry { m_entries[*index] };

    if (entry.kind != DeskEntry::Kind::Volume && (entry.launcher || entry.mimeType != "inode/directory"))
        return std::nullopt;

    // Not into one of the folders dragged
    if (offer.hasMimeType(DESK_FILES_MIME_TYPE) || offer.hasMimeType(DESK_ITEMS_MIME_TYPE))
    {
        const auto &files { GetDesk()->dragFiles() };

        if (std::find(files.begin(), files.end(), entry.path) != files.end())
            return std::nullopt;
    }

    return index;
}

void FolderWindow::setDropTarget(const std::string &key) noexcept
{
    if (key == m_dropTargetKey)
        return;

    const std::string prev { std::exchange(m_dropTargetKey, key) };

    for (const std::string *k : { &prev, &key })
        if (const auto index { indexOf(*k) })
            view().reloadItem(*index);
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
    const char *mime { !own ? "text/uri-list" : offer.hasMimeType(DESK_ITEMS_MIME_TYPE) ? DESK_ITEMS_MIME_TYPE : DESK_FILES_MIME_TYPE };

    // Over a favorite: into its folder (moved), the row highlighted
    if (const auto favorite { sidebar.favoriteAt(pos) })
    {
        setDropTarget({});
        sidebar.showInsertionLine(std::nullopt);
        sidebar.setDropTarget(favorite);
        offer.accept(mime);
        offer.setActions(CZBitset<MDNDOffer::Action>(MDNDOffer::Copy | MDNDOffer::Move), MDNDOffer::Move);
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

        if (own && (files.size() != 1 || !fs::is_directory(files.front(), ec)))
        {
            sidebar.showInsertionLine(std::nullopt);
            offer.accept("");
            return;
        }

        sidebar.showInsertionLine(sidebar.favorites.items().size());
        offer.accept(mime);
        offer.setActions(MDNDOffer::Copy, MDNDOffer::Copy);
        return;
    }

    sidebar.showInsertionLine(std::nullopt);

    // Over a folder or disk: into it (moved, copied to disks)
    if (const auto target { dropTargetAt(offer, pos) })
    {
        setDropTarget(m_entries[*target].key);
        offer.accept(mime);
        offer.setActions(CZBitset<MDNDOffer::Action>(MDNDOffer::Copy | MDNDOffer::Move),
                         m_entries[*target].kind == DeskEntry::Kind::Volume ? MDNDOffer::Copy : MDNDOffer::Move);
        return;
    }

    setDropTarget({});

    // Elsewhere over the files: into the folder shown (files already here stay). Not over the
    // rest of the sidebar or the toolbar, nor among the matches of a search (from other folders)
    if (m_stale || searching() || dragsFromHere(offer) || !SkRect::Make(view().worldRect()).contains(pos.x(), pos.y()))
    {
        offer.accept("");
        return;
    }

    offer.accept(mime);
    offer.setActions(CZBitset<MDNDOffer::Action>(MDNDOffer::Copy | MDNDOffer::Move), MDNDOffer::Move);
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
        const auto files { desk->receiveDrop(offer) };
        std::error_code ec;

        if (files.size() == 1 && fs::is_directory(files.front(), ec))
            desk->placeFavorites(files, sidebar.favorites.items().size());

        return;
    }

    if (const auto target { dropTargetAt(offer, pos) })
    {
        const DeskEntry entry { m_entries[*target] };
        desk->dropInto(entry.path, entry.kind == DeskEntry::Kind::Volume, offer);
        return;
    }

    if (!m_stale && !searching() && !dragsFromHere(offer) && SkRect::Make(view().worldRect()).contains(pos.x(), pos.y()))
        desk->dropInto(m_dir, false, offer);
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

    // A column title of the list: sorted by it (again: reversed)
    if (e.button == BTN_LEFT)
        if (const auto column { content.listHeader.columnAt(pos) })
        {
            sortBy(*column, *column == m_sortColumn ? !m_sortAscending : true);
            return;
        }

    // Over the files: the window's keys from now on
    if (!SkRect::Make(view().worldRect()).contains(pos.x(), pos.y()))
        return;

    // The view's scroll bars are dragged by themselves (no selection change, no rubber band)
    if (view().verticalBar().hasPointerFocus() || view().horizontalBar().hasPointerFocus())
        return;

    setKeyboardFocus(true);
    const auto target { indexAt(pos) };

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
            clearSelection();
            openFolderMenu(e);
        }
        return;
    }

    if (e.button != BTN_LEFT)
        return;

    // Icons: away from them (and their names), a rubber band may start (see pointerMoveEvent()).
    // Not in the list: its rows are dragged from anywhere.
    if (!target && !m_listView && allowsMultipleSelection())
    {
        m_bandPossible = true;
        m_bandPressPos = pos;
        m_bandStart = toViewContent(pos);
    }

    if (!target)
    {
        m_lastClickMs = 0;

        if (!CZKeymap::CtrlHeld() && !CZKeymap::ShiftHeld())
            clearSelection();

        return;
    }

    const UInt64 now { CZTime::Ms() };

    const std::string &key { m_entries[*target].key };
    const bool multiple { allowsMultipleSelection() };
    const bool ctrlHeld { multiple && CZKeymap::CtrlHeld() }, shiftHeld { multiple && CZKeymap::ShiftHeld() };

    // The name of the only file selected: renamed on release (see above)
    if (!ctrlHeld && !shiftHeld && m_selected.size() == 1 && isSelected(*target))
    {
        bool onName { false };

        if (m_listView)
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

    // The list: Shift selects a range (from the last row clicked), Ctrl adds or removes a row
    if (m_listView && shiftHeld && !ctrlHeld)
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
        else
            moveSelection(-1, 0);
        break;
    case KEY_RIGHT:
        if (alt)
            goForward();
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
        GetDesk()->showInfo(m_dir);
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
        const bool folder { first.kind == DeskEntry::Kind::Volume || (!first.launcher && first.mimeType == "inode/directory") };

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
