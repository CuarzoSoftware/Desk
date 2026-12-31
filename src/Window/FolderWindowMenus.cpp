#include <Window/FolderWindow.h>
#include <Window/FilePicker.h>
#include <CZ/Marco/MApp.h>
#include <CZ/XDG/XDGKit.h>
#include <CZ/XDG/XDGDesktopEntry.h>
#include <CZ/XDG/XDGUserDirs.h>
#include <Core/Desk.h>
#include <Core/Archiver.h>
#include <algorithm>
#include <tuple>

namespace fs = std::filesystem;

/*
 * A folder window's commands: its menus in the global menu bar, modeled after Finder's, shown while
 * it's the active window (the desktop's are MenuBar's), and their shortcuts.
 *
 * - File: New Window, New Folder, Open, Open in New Window, Get Info, Find, Expand, Compress, Compress As…,
 *   Rename, Move to Trash, Close Window
 * - Edit: Cut, Copy, Paste (files, see Desk::copyFiles()), Select All (Undo and Redo disabled)
 * - View: as Icons / as List / as Columns / as Gallery, Sort By (Name, Date Modified, Size, Kind), Show Hidden Files,
 *   Show Path Bar, Show Status Bar, Show View Options
 * - Go: Back, Forward, Enclosing Folder, the user folders and Computer
 *
 * A file chooser's only have what the dialog does: File (Open or Save, New Folder, Cancel), Edit
 * (Select All, choosing several files), View and Go. The menu bar shows the name of the app it's for
 * (its dialog, like an Open panel on macOS), and Quit cancels it.
 */

// "Documents", "Pictures"… in the Go menu
static void AddFolder(FolderWindow &w, MCommands::Menu &menu, const char *title, const char *shortcut, const fs::path &dir) noexcept
{
    w.commands.add(title, title, shortcut, [&w, dir]{ w.go(dir); });
    menu.items.emplace_back(title);
}

void FolderWindow::addViewAndGo(std::vector<MCommands::Menu> &menus) noexcept
{
    auto *desk { GetDesk() };

    /* View */

    MCommands::Menu view { "View", {} };

    for (const auto &[id, title, shortcut, shown] : { std::tuple { "icons", "as Icons", "⌃1", View::Icons }, std::tuple { "list", "as List", "⌃2", View::List },
                                                      std::tuple { "columns", "as Columns", "⌃3", View::Columns }, std::tuple { "gallery", "as Gallery", "⌃4", View::Gallery } })
    {
        if (picker() && shown != View::Icons && shown != View::List)
            continue;

        commands.add(id, title, shortcut, [this, shown]{ setView(shown); }, {}, [this, shown]{ return m_view == shown; });
        view.items.emplace_back(id);
    }

    commands.add("hidden", "Show Hidden Files", "⌃H", [this]{ setShowsHidden(!m_showsHidden); }, {}, [this]{ return m_showsHidden; });
    view.items.insert(view.items.end(), { "-", ">Sort By" });

    for (const auto &[title, column] : { std::pair { "Name", SortColumn::Name }, std::pair { "Date Modified", SortColumn::Date },
                                         std::pair { "Size", SortColumn::Size }, std::pair { "Kind", SortColumn::Kind } })
    {
        // Again: reversed (like clicking the list's column title)
        commands.add(title, title, "", [this, column]{ sortBy(column, m_sortColumn == column ? !sortAscending() : true); },
                     {}, [this, column]{ return m_sortColumn == column; });
        view.items.emplace_back(title);
    }

    view.items.insert(view.items.end(), { "<", "-", "hidden" });

    if (!picker())
    {
        // In every window
        for (const auto &[id, title, shortcut, shown] : { std::tuple { "path-bar", "Show Path Bar", "⌃⌥P", &Settings::pathBar },
                                                          std::tuple { "status-bar", "Show Status Bar", "⌃/", &Settings::statusBar } })
        {
            commands.add(id, title, shortcut, [shown]{
                auto *desk { GetDesk() };
                desk->settings.*shown = !(desk->settings.*shown);
                desk->saveSettings();

                for (const auto &window : desk->windows())
                    window->showBars();
            }, {}, [shown]{ return GetDesk()->settings.*shown; });
            view.items.emplace_back(id);
        }

        commands.add("view-options", "Show View Options", "⌃J", [this]{ GetDesk()->toggleViewOptions(this); }, {}, []{ return GetDesk()->showsViewOptions(); });
        view.items.insert(view.items.end(), { "-", "view-options" });
    }

    menus.emplace_back(std::move(view));

    /* Go */

    commands.add("back", "Back", "⌃[", [this]{ goBack(); }, [this]{ return canGoBack(); });
    commands.add("forward", "Forward", "⌃]", [this]{ goForward(); }, [this]{ return canGoForward(); });
    commands.add("up", "Enclosing Folder", "⌃↑", [this]{ goUp(); }, [this]{ return m_dir.has_parent_path() && m_dir.parent_path() != m_dir; });

    MCommands::Menu go { "Go", { "back", "forward", "up", "-" } };
    AddFolder(*this, go, "Documents", "⌃⇧O", XDGUserDirs::Get(XDGUserDirs::Documents));
    AddFolder(*this, go, "Desktop", "⌃⇧D", desk->desktopDir());
    AddFolder(*this, go, "Downloads", "⌃⇧L", XDGUserDirs::Get(XDGUserDirs::Downloads));
    AddFolder(*this, go, "Home", "⌃⇧H", desk->xdgkit->homeDir());
    AddFolder(*this, go, "Computer", "⌃⇧C", "/");

    if (!picker())
    {
        go.items.emplace_back("-");
        AddFolder(*this, go, "Pictures", "", XDGUserDirs::Get(XDGUserDirs::Pictures));
        AddFolder(*this, go, "Music", "", XDGUserDirs::Get(XDGUserDirs::Music));
        AddFolder(*this, go, "Videos", "", XDGUserDirs::Get(XDGUserDirs::Videos));
    }

    menus.emplace_back(std::move(go));
}

void FolderWindow::makeMenus() noexcept
{
    const auto any { [this]{ return !selectedEntries().empty(); } };
    const auto anyFile { [this]{
        const auto entries { selectedEntries() };
        return std::any_of(entries.begin(), entries.end(), [](const DeskEntry *e){ return e->kind == DeskEntry::Kind::File; });
    } };
    const auto folder { [this]{
        const auto entries { selectedEntries() };
        return entries.size() == 1 && entries.front()->isFolder();
    } };
    const auto never { []{ return false; } };

    commands.add("new-window", "New Window", "⌃N", [this]{ GetDesk()->openFolder(this->folder(), true); });
    commands.add("new-folder", "New Folder", "⌃⇧N", [this]{ newFolder(); });
    commands.add("open", "Open", "⌃O", [this]{ openSelection(); }, any);
    commands.add("open-new-window", "Open in New Window", "", [this]{ openSelection(true); }, folder);
    commands.add("info", "Get Info", "⌃I", [this]{ infoSelection(); }); // Nothing selected: the folder's
    commands.add("find", "Find", "⌃F", [this]{ focusSearch(); });
    commands.add("rename", "Rename", "F2", [this]{ renameSelection(); }, [this]{
        const auto entries { selectedEntries() };
        return entries.size() == 1 && entries.front()->kind == DeskEntry::Kind::File && !entries.front()->launcher;
    });
    const auto compressible { [this]{ return !Archiver::Compressible(selectedEntries()).empty(); } };
    commands.add("expand", "Expand", "", [this]{ GetDesk()->archiver->expand(Archiver::Expandable(selectedEntries())); },
                 [this]{ return !Archiver::Expandable(selectedEntries()).empty(); });
    commands.add("compress", "Compress", "", [this]{ GetDesk()->archiver->compress(Archiver::Compressible(selectedEntries())); }, compressible);
    commands.add("compress-as", "Compress As…", "", [this]{ GetDesk()->archiver->askCompress(Archiver::Compressible(selectedEntries()), this); }, compressible);
    commands.add("trash", "Move to Trash", "⌃⌫", [this]{ trashSelection(); }, anyFile);
    commands.add("close", "Close Window", "⌃W", [this]{ setMapped(false); }); // Destroyed by Desk

    // Files: see Desk::copyFiles()
    commands.add("undo", "Undo", "⌃Z", {}, never);
    commands.add("redo", "Redo", "⌃⇧Z", {}, never);
    commands.add("cut", "Cut", "⌃X", [this]{ copySelection(true); }, anyFile);
    commands.add("copy", "Copy", "⌃C", [this]{ copySelection(false); }, anyFile);
    commands.add("paste", "Paste", "⌃V", [this]{ paste(); }, []{ return GetDesk()->canPaste(); });
    commands.add("select-all", "Select All", "⌃A", [this]{ selectAll(); });

    std::vector<MCommands::Menu> menus {
        { "File", { "new-window", "new-folder", "-", "open", "open-new-window", "-", "info", "-", "find", "-", "expand", "compress", "compress-as", "-", "rename", "trash", "-", "close" } },
        { "Edit", { "undo", "redo", "-", "cut", "copy", "paste", "select-all" } } };
    addViewAndGo(menus);
    commands.setMenuBar(menus);
}

// The name of the app a file chooser is for, as the menu bar shows it
static std::string AppName(const std::string &appId) noexcept
{
    if (appId.empty() || appId == GetDesk()->marco->appId())
        return "Desk";

    if (auto entry { GetDesk()->xdgkit->desktopEntry(appId) }; entry && !entry->name.empty())
        return entry->name;

    // "org.example.TextEditor": "TextEditor"
    return appId.substr(appId.find_last_of('.') == std::string::npos ? 0 : appId.find_last_of('.') + 1);
}

void FilePicker::makeMenus() noexcept
{
    const bool saving { m_options.kind != Kind::Open };
    commands.setApp(AppName(appId()), [this]{ cancel(); });

    commands.add("accept", m_options.acceptLabel.empty() ? (saving ? "Save" : m_options.directory ? "Select" : "Open") : m_options.acceptLabel,
                 "", [this]{ accept(); });
    commands.add("new-folder", "New Folder", "⌃⇧N", [this]{ newFolder(); });
    commands.add("cancel", "Cancel", "⌃W", [this]{ cancel(); });
    std::vector<MCommands::Menu> menus { { "File", { "accept", "new-folder", "-", "cancel" } } };

    if (m_options.multiple)
    {
        commands.add("select-all", "Select All", "⌃A", [this]{ selectAll(); });
        menus.push_back({ "Edit", { "select-all" } });
    }

    addViewAndGo(menus);
    commands.setMenuBar(menus);
}
