#include <Core/MenuBar.h>
#include <Core/Desk.h>
#include <Core/Archiver.h>
#include <Core/Log.h>
#include <Core/Settings.h>
#include <Surfaces/Background.h>
#include <CZ/Marco/MApp.h>
#include <CZ/XDG/XDGDesktopEntry.h>
#include <algorithm>

namespace fs = std::filesystem;

// The background whose icons the menus act on, if any
static Background *Icons() noexcept
{
    return GetDesk()->iconsBackground();
}

static std::vector<const DeskEntry*> Selection() noexcept
{
    auto *bg { Icons() };
    return bg ? bg->selectedEntries() : std::vector<const DeskEntry*> {};
}

static bool AnySelected(DeskEntry::Kind kind) noexcept
{
    const auto entries { Selection() };
    return std::any_of(entries.begin(), entries.end(), [kind](const DeskEntry *e){
        return e->kind == kind && (kind != DeskEntry::Kind::Volume || !e->internal); // The disks that can be ejected
    });
}

// The apps that open the file selected (none if it isn't a single file)
static std::vector<MCommands::Item> OpenWith() noexcept
{
    const auto entries { Selection() };

    if (entries.size() != 1 || entries.front()->kind != DeskEntry::Kind::File || entries.front()->launcher)
        return {};

    std::vector<MCommands::Item> items;
    const auto apps { GetDesk()->appsFor(*entries.front()) };

    for (size_t i = 0; i < apps.size(); i++)
    {
        if (apps[i]->noDisplay)
            continue;

        MCommands::Item &item { items.emplace_back() };
        item.title = i == 0 ? apps[i]->name + " (default)" : apps[i]->name;
        item.icon = apps[i]->icon;
        item.run = [key = entries.front()->key, app = apps[i]]{
            if (const DeskEntry *e { GetDesk()->entry(key) })
                GetDesk()->openWith(*e, app);
        };

        if (i == 0 && apps.size() > 1)
            items.emplace_back();
    }

    return items;
}

MenuBar::MenuBar() noexcept
{
    auto *desk { GetDesk() };
    MCommands &c { commands };
    const auto file { []{ return AnySelected(DeskEntry::Kind::File); } };
    const auto never { []{ return false; } };

    /* File */

    c.add("new-window", "New Window", "⌃N", [desk]{ desk->openFolder(desk->xdgkit->homeDir(), true); });
    c.add("new-folder", "New Folder", "⌃⇧N", []{ if (auto *bg { Icons() }) bg->newFolder(); });
    c.add("open", "Open", "⌃O", []{ if (auto *bg { Icons() }) bg->openSelection(); }, []{ return !Selection().empty(); });
    c.addList("open-with", OpenWith);

    // Nothing selected: the desktop folder's
    c.add("info", "Get Info", "⌃I", [desk]{
        if (const auto entries { Selection() }; !entries.empty())
            desk->showInfo(entries);
        else
            desk->showInfo(desk->desktopDir());
    });
    c.add("expand", "Expand", "", [desk]{ desk->archiver->expand(Archiver::Expandable(Selection())); }, []{ return !Archiver::Expandable(Selection()).empty(); });
    c.add("compress", "Compress", "", [desk]{ desk->archiver->compress(Archiver::Compressible(Selection())); }, file);
    c.add("compress-as", "Compress As…", "", [desk]{ desk->archiver->askCompress(Archiver::Compressible(Selection()), nullptr); }, file);
    c.add("trash", "Move to Trash", "⌃⌫", []{ if (auto *bg { Icons() }) bg->trashSelection(); }, file);
    c.add("eject", "Eject", "⌃E", [desk]{
        for (const DeskEntry *e : Selection())
            desk->eject(*e);
    }, []{ return AnySelected(DeskEntry::Kind::Volume); });
    c.add("set-picture", "Set Desktop Picture", "", [desk]{
        if (const auto entries { Selection() }; entries.size() == 1)
            desk->setPicture(entries.front()->path);
    }, []{
        const auto entries { Selection() };
        return entries.size() == 1 && entries.front()->kind == DeskEntry::Kind::File &&
            (Assets::HasThumbnail(entries.front()->mimeType) || entries.front()->mimeType == "image/svg+xml");
    });

    /* Edit (files: see Desk::copyFiles()) */

    c.add("undo", "Undo", "⌃Z", {}, never);
    c.add("redo", "Redo", "⌃⇧Z", {}, never);
    c.add("cut", "Cut", "⌃X", []{ if (auto *bg { Icons() }) bg->copySelection(true); }, file);
    c.add("copy", "Copy", "⌃C", []{ if (auto *bg { Icons() }) bg->copySelection(false); }, file);
    c.add("paste", "Paste", "⌃V", [desk]{ desk->pasteInto(desk->desktopDir()); }, [desk]{ return desk->canPaste(); });
    c.add("select-all", "Select All", "⌃A", []{ if (auto *bg { Icons() }) bg->selectAll(); });

    /* View */

    MCommands::Menu view { "View", { ">Sort By" } };

    for (const auto &[title, sortBy] : { std::pair { "Name", Settings::SortBy::Name }, std::pair { "Kind", Settings::SortBy::Kind },
                                         std::pair { "Size", Settings::SortBy::Size }, std::pair { "Custom", Settings::SortBy::Custom } })
    {
        const std::string id { std::string("sort-") + title };
        c.add(id, title, "", [desk, sortBy]{ desk->setSortBy(sortBy); }, {}, [desk, sortBy]{ return desk->settings.sortBy == sortBy; });
        view.items.emplace_back(id);
    }

    c.add("clean-up", "Clean Up", "", [desk]{ desk->clearPositions(); }, [desk]{
        return desk->settings.sortBy == Settings::SortBy::Custom && !desk->settings.positions.empty();
    });
    view.items.insert(view.items.end(), { "<", "clean-up", "-", ">Icon Size" });

    for (const Int32 size : DESK_ICON_SIZES)
    {
        const std::string id { "size-" + std::to_string(size) };
        c.add(id, std::to_string(size) + " pt", "", [desk, size]{ desk->setIconSize(size); }, {}, [desk, size]{ return desk->settings.icons.iconSize == size; });
        view.items.emplace_back(id);
    }

    c.add("larger", "Larger Icons", "⌃+", [desk]{ desk->setIconSize(desk->largerIconSize()); },
          [desk]{ return desk->settings.icons.iconSize < DESK_ICON_SIZE_MAX; });
    c.add("smaller", "Smaller Icons", "⌃−", [desk]{ desk->setIconSize(desk->smallerIconSize()); },
          [desk]{ return desk->settings.icons.iconSize > DESK_ICON_SIZE_MIN; });
    c.add("view-options", "Show View Options", "⌃J", [desk]{ desk->toggleViewOptions(nullptr); }, {}, [desk]{ return desk->showsViewOptions(); });
    c.add("show-picture", "Show Desktop Picture", "", [desk]{ desk->setUsePicture(!desk->settings.usePicture); },
          [desk]{ return !desk->settings.picture.empty(); }, [desk]{ return desk->settings.showsPicture(); });
    view.items.insert(view.items.end(), { "<", "larger", "smaller", "-", "view-options", "-", "show-picture" });

    for (const auto &[title, fit] : { std::pair { "Fill Screen", Settings::Fit::Cover }, std::pair { "Fit to Screen", Settings::Fit::Contain },
                                      std::pair { "Stretch to Fill Screen", Settings::Fit::Fill } })
    {
        c.add(title, title, "", [desk, fit]{ desk->setFit(fit); },
              [desk]{ return desk->settings.showsPicture(); }, [desk, fit]{ return desk->settings.fit == fit; });
        view.items.emplace_back(title);
    }

    /* Go */

    MCommands::Menu go { "Go", {} };

    for (const auto &[title, shortcut, path] : {
            std::tuple { "Documents", "⌃⇧O", desk->userDir("DOCUMENTS", "Documents") },
            std::tuple { "Desktop", "⌃⇧D", desk->desktopDir() },
            std::tuple { "Downloads", "⌃⇧L", desk->userDir("DOWNLOAD", "Downloads") },
            std::tuple { "Home", "⌃⇧H", fs::path(desk->xdgkit->homeDir()) },
            std::tuple { "Computer", "⌃⇧C", fs::path("/") },
            std::tuple { "-", "", fs::path() },
            std::tuple { "Pictures", "", desk->userDir("PICTURES", "Pictures") },
            std::tuple { "Music", "", desk->userDir("MUSIC", "Music") },
            std::tuple { "Videos", "", desk->userDir("VIDEOS", "Videos") } })
    {
        if (!path.empty())
            c.add(title, title, shortcut, [desk, path]{ desk->openFolder(path); });

        go.items.emplace_back(title);
    }

    c.add("Trash", "Trash", "", [desk]{ desk->openTrash(); });
    go.items.insert(go.items.end(), { "-", "Trash" });

    desk->marco->setAbout(MAboutWindow::Info {
        .name = "Desk",
        .version = APP_VERSION,
        .description = "The desktop: its background, its icons, and windows to browse and organize your files.",
        .details = {
            { "Developer", "Eduardo Hopperdietzel" },
            { "Contact", "ehopperdietzel@gmail.com", "mailto:ehopperdietzel@gmail.com" },
            { "Source Code", "github.com/CuarzoSoftware/Desk", "https://github.com/CuarzoSoftware/Desk" },
            { "Report a Bug", "Issues on GitHub", "https://github.com/CuarzoSoftware/Desk/issues" },
            { "License", "GNU LGPL 2.1", "https://github.com/CuarzoSoftware/Desk/blob/main/LICENSE" },
            { "Part of", "Cuarzo Desktop", "https://github.com/CuarzoSoftware/Cuarzo" } },
        .copyright = "Copyright © 2026 Eduardo Hopperdietzel",
        .icon = "system-file-manager" });

    // The app menu's Quit doesn't apply: the desktop is always there (like Finder by default)
    desk->marco->setQuitHandler([]{ Log(CZInfo, CZLN, "Ignoring Quit: the desktop keeps running"); });

    c.setMenuBar({
        { "File", { "new-window", "new-folder", "-", "open", ">Open With", "@open-with", "<", "-", "info", "-", "expand", "compress", "compress-as", "-", "trash", "eject", "-", "set-picture" } },
        { "Edit", { "undo", "redo", "-", "cut", "copy", "paste", "select-all" } },
        view, go });
    c.activate();
}
