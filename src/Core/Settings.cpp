#include <Core/Settings.h>
#include <Core/Log.h>
#include <CZ/XDG/XDGINI.h>
#include <tuple>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <charconv>
#include <fstream>
#include <pwd.h>
#include <unistd.h>

namespace fs = std::filesystem;

fs::path Settings::FilePath() noexcept
{
    fs::path dir;

    if (const char *config { getenv("XDG_CONFIG_HOME") }; config && config[0] == '/')
        dir = config;
    else if (const char *home { getenv("HOME") }; home && home[0] == '/')
        dir = fs::path(home) / ".config";
    else if (const passwd *pw { getpwuid(getuid()) }; pw && pw->pw_dir)
        dir = fs::path(pw->pw_dir) / ".config";

    return dir / "cz-desk" / "desk.conf";
}

// Keys are file names: keep only characters that can't confuse the INI parser.
static std::string EncodeKey(const std::string &key) noexcept
{
    static constexpr char hex[] { "0123456789ABCDEF" };
    std::string out;

    for (const unsigned char c : key)
    {
        if (std::isalnum(c) || c == '.' || c == '-' || c == '_')
            out += char(c);
        else
        {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 0xF];
        }
    }

    return out;
}

static std::string DecodeKey(const std::string &key) noexcept
{
    std::string out;

    for (size_t i = 0; i < key.size(); i++)
    {
        if (key[i] == '%' && i + 2 < key.size() && std::isxdigit((unsigned char)key[i + 1]) && std::isxdigit((unsigned char)key[i + 2]))
        {
            out += char(std::strtol(key.substr(i + 1, 2).c_str(), nullptr, 16));
            i += 2;
        }
        else
            out += key[i];
    }

    return out;
}

static bool ParseColor(const std::string &value, SkColor &out) noexcept
{
    std::string hex { value };

    if (!hex.empty() && hex.front() == '#')
        hex.erase(0, 1);

    if (hex.size() != 6 || !std::all_of(hex.begin(), hex.end(), [](unsigned char c){ return std::isxdigit(c); }))
        return false;

    out = 0xFF000000 | SkColor(std::strtoul(hex.c_str(), nullptr, 16));
    return true;
}

/* --------------------------------------- View options --------------------------------------- */

using Group = XDGINI::mapped_type;

static const char *SortName(DeskSortColumn sort) noexcept
{
    switch (sort)
    {
    case DeskSortColumn::Date: return "Date";
    case DeskSortColumn::Size: return "Size";
    case DeskSortColumn::Kind: return "Kind";
    default: return "Name";
    }
}

// Reads the keys of a group which start with a prefix (a folder's: "Icons." and "List.")
struct GroupReader
{
    const Group &group;
    std::string prefix;

    const std::string *find(const char *key) const noexcept
    {
        const auto it { group.find(prefix + key) };
        return it == group.end() ? nullptr : &it->second;
    }

    void read(const char *key, bool &out) const noexcept
    {
        if (const auto *v { find(key) })
            out = *v == "true" || *v == "1";
    }

    void read(const char *key, Int32 &out, Int32 min, Int32 max) const noexcept
    {
        if (const auto *v { find(key) })
            if (Int32 n { 0 }; std::from_chars(v->data(), v->data() + v->size(), n).ec == std::errc())
                out = std::clamp(n, min, max);
    }

    void read(const char *key, DeskSortColumn &out) const noexcept
    {
        if (const auto *v { find(key) })
            for (const auto sort : { DeskSortColumn::Name, DeskSortColumn::Date, DeskSortColumn::Size, DeskSortColumn::Kind })
                if (*v == SortName(sort))
                    out = sort;
    }
};

static void ReadIcons(const GroupReader &r, IconOptions &o, Int32 maxSize) noexcept
{
    r.read("Size", o.iconSize, DESK_ICON_SIZE_MIN, maxSize);
    r.read("GridSpacing", o.gridSpacing, 0, DESK_GRID_SPACING_MAX);
    r.read("TextSize", o.textSize, 8, 24);
    r.read("ItemInfo", o.itemInfo);
    r.read("Preview", o.preview);

    if (const auto *v { r.find("Label") })
        o.labelRight = *v == "Right";
}

static void ReadIconView(const GroupReader &r, IconViewOptions &o) noexcept
{
    ReadIcons(r, o, DESK_WINDOW_ICON_SIZE_MAX);
    r.read("Sort", o.sort);
    r.read("Ascending", o.ascending);

    if (const auto *v { r.find("Background") })
        o.background = *v == "Color" ? IconViewOptions::Background::Color :
                       *v == "Picture" ? IconViewOptions::Background::Picture : IconViewOptions::Background::Default;

    if (const auto *v { r.find("Color") })
        ParseColor(*v, o.color);

    if (const auto *v { r.find("Picture") })
        o.picture = *v;
}

static void ReadListView(const GroupReader &r, ListViewOptions &o) noexcept
{
    if (Int32 size { o.iconSize }; r.find("IconSize"))
    {
        r.read("IconSize", size, DESK_LIST_ICON_SIZE, DESK_LIST_LARGE_ICON_SIZE);
        o.iconSize = size > DESK_LIST_ICON_SIZE ? DESK_LIST_LARGE_ICON_SIZE : DESK_LIST_ICON_SIZE;
    }

    r.read("TextSize", o.textSize, 8, 24);
    r.read("RelativeDates", o.relativeDates);
    r.read("CalculateSizes", o.calculateSizes);
    r.read("Preview", o.preview);
    r.read("Sort", o.sort);
    r.read("Ascending", o.ascending);

    if (const auto *v { r.find("Columns") })
    {
        const std::string columns { "," + *v + "," };
        o.dateColumn = columns.find(",Date,") != std::string::npos;
        o.sizeColumn = columns.find(",Size,") != std::string::npos;
        o.kindColumn = columns.find(",Kind,") != std::string::npos;
    }
}

static void ReadColumnView(const GroupReader &r, ColumnViewOptions &o) noexcept
{
    r.read("TextSize", o.textSize, 8, 24);
    r.read("Icons", o.icons);
    r.read("Preview", o.preview);
    r.read("PreviewColumn", o.previewColumn);
    r.read("Sort", o.sort);
    r.read("Ascending", o.ascending);
}

static void ReadGalleryView(const GroupReader &r, GalleryViewOptions &o) noexcept
{
    r.read("Size", o.thumbnailSize, 16, 256);
    r.read("Preview", o.preview);
    r.read("PreviewPane", o.previewPane);
    r.read("ShowNames", o.names);
    r.read("Sort", o.sort);
    r.read("Ascending", o.ascending);
}

static constexpr std::pair<FolderOptions::View, const char*> ViewNames[] {
    { FolderOptions::View::Icons, "Icons" }, { FolderOptions::View::List, "List" },
    { FolderOptions::View::Columns, "Columns" }, { FolderOptions::View::Gallery, "Gallery" } };

// Any: none of them
static FolderOptions::View ViewNamed(const std::string &name) noexcept
{
    for (const auto &[view, viewName] : ViewNames)
        if (name == viewName)
            return view;

    return FolderOptions::View::Any;
}

static const char *ViewName(FolderOptions::View view) noexcept
{
    for (const auto &[named, name] : ViewNames)
        if (named == view)
            return name;

    return "";
}

static const char *Bool(bool value) noexcept { return value ? "true" : "false"; }

static std::string ColorCode(SkColor color) noexcept
{
    char hex[8];
    std::snprintf(hex, sizeof(hex), "#%06X", unsigned(color & 0xFFFFFF));
    return hex;
}

// All but the size
static void WriteIcons(std::ostream &out, const std::string &p, const IconOptions &o) noexcept
{
    out << p << "GridSpacing=" << o.gridSpacing << '\n'
        << p << "TextSize=" << o.textSize << '\n'
        << p << "Label=" << (o.labelRight ? "Right" : "Bottom") << '\n'
        << p << "ItemInfo=" << Bool(o.itemInfo) << '\n'
        << p << "Preview=" << Bool(o.preview) << '\n';
}

static void WriteIconView(std::ostream &out, const std::string &p, const IconViewOptions &o) noexcept
{
    using Background = IconViewOptions::Background;
    out << p << "Size=" << o.iconSize << '\n';
    WriteIcons(out, p, o);
    out << p << "Sort=" << SortName(o.sort) << '\n'
        << p << "Ascending=" << Bool(o.ascending) << '\n'
        << p << "Background=" << (o.background == Background::Color ? "Color" : o.background == Background::Picture ? "Picture" : "Default") << '\n'
        << p << "Color=" << ColorCode(o.color) << '\n';

    if (!o.picture.empty())
        out << p << "Picture=" << o.picture.string() << '\n';
}

static void WriteListView(std::ostream &out, const std::string &p, const ListViewOptions &o) noexcept
{
    std::string columns;

    for (const auto &[shown, name] : { std::pair { o.dateColumn, "Date" }, std::pair { o.sizeColumn, "Size" }, std::pair { o.kindColumn, "Kind" } })
        if (shown)
            columns += (columns.empty() ? "" : ",") + std::string(name);

    out << p << "IconSize=" << o.iconSize << '\n'
        << p << "TextSize=" << o.textSize << '\n'
        << p << "Columns=" << columns << '\n'
        << p << "RelativeDates=" << Bool(o.relativeDates) << '\n'
        << p << "CalculateSizes=" << Bool(o.calculateSizes) << '\n'
        << p << "Preview=" << Bool(o.preview) << '\n'
        << p << "Sort=" << SortName(o.sort) << '\n'
        << p << "Ascending=" << Bool(o.ascending) << '\n';
}

static void WriteColumnView(std::ostream &out, const ColumnViewOptions &o) noexcept
{
    out << "TextSize=" << o.textSize << '\n'
        << "Icons=" << Bool(o.icons) << '\n'
        << "Preview=" << Bool(o.preview) << '\n'
        << "PreviewColumn=" << Bool(o.previewColumn) << '\n'
        << "Sort=" << SortName(o.sort) << '\n'
        << "Ascending=" << Bool(o.ascending) << '\n';
}

static void WriteGalleryView(std::ostream &out, const std::string &p, const GalleryViewOptions &o) noexcept
{
    out << p << "Size=" << o.thumbnailSize << '\n'
        << p << "Preview=" << Bool(o.preview) << '\n'
        << p << "PreviewPane=" << Bool(o.previewPane) << '\n'
        << p << "ShowNames=" << Bool(o.names) << '\n'
        << p << "Sort=" << SortName(o.sort) << '\n'
        << p << "Ascending=" << Bool(o.ascending) << '\n';
}

const FolderOptions *Settings::folderOptions(const fs::path &dir) const noexcept
{
    const auto it { folders.find(dir.string()) };
    return it == folders.end() ? nullptr : &it->second;
}

FolderOptions::View Settings::alwaysOpenView(const fs::path &dir) const noexcept
{
    if (const auto *own { folderOptions(dir) }; own && own->alwaysOpen != FolderOptions::View::Any)
        return own->alwaysOpen;

    for (fs::path parent { dir }; parent.has_parent_path() && parent.parent_path() != parent;)
    {
        parent = parent.parent_path();

        if (const auto *options { folderOptions(parent) }; options && options->browse && options->alwaysOpen != FolderOptions::View::Any)
            return options->alwaysOpen;
    }

    return FolderOptions::View::Any;
}

std::pair<fs::path, fs::path> Settings::DefaultPictures() noexcept
{
    auto pictures { CZ::AKDesktopBackground::DefaultPictures() };

    if (pictures.first.empty())
        Log(CZWarning, CZLN, "No default picture (cz-desk/Wallpapers/Cuarzo_day.jpg in the XDG data dirs: is Desk installed?)");

    return pictures;
}

void Settings::load() noexcept
{
    *this = Settings();

    const fs::path path { FilePath() };
    std::error_code ec;

    // Until one is chosen (e.g. the first launch): the pictures installed with Desk
    std::tie(picture, nightPicture) = DefaultPictures();

    if (!fs::is_regular_file(path, ec))
    {
        Log(CZInfo, CZLN, "No settings file at {}, using defaults", path.string());
        return;
    }

    auto ini { XDGINI::LoadFile(path) };

    if (!ini)
        return;

    const auto value = [&ini](const char *group, const char *key) -> const std::string * {
        auto g { ini->find(group) };
        if (g == ini->end()) return nullptr;
        auto it { g->second.find(key) };
        return it == g->second.end() ? nullptr : &it->second;
    };

    // A picture chosen: its night one only if it has one
    if (auto v { value("Background", "Picture") })
    {
        picture = *v;
        nightPicture.clear();

        if (auto night { value("Background", "NightPicture") })
            nightPicture = *night;
    }

    if (auto v { value("Background", "Appearance") })
        appearance = *v == "Day" ? Appearance::Day : *v == "Night" ? Appearance::Night : Appearance::Automatic;

    if (auto v { value("Background", "UsePicture") })
        usePicture = !(*v == "false" || *v == "0");

    if (auto v { value("Background", "Fit") })
        fit = *v == "Contain" ? Fit::Contain : *v == "Fill" ? Fit::Fill : Fit::Cover;

    if (auto v { value("Background", "Color") }; v && !ParseColor(*v, color))
        Log(CZWarning, CZLN, "Invalid background color '{}' (expected #RRGGBB)", *v);

    /* View options (see ViewOptions.h) */

    for (const auto &[name, entries] : *ini)
    {
        if (name == "Icons")
            ReadIcons({ entries, "" }, icons, DESK_ICON_SIZE_MAX);
        else if (name == "IconView")
            ReadIconView({ entries, "" }, iconView);
        else if (name == "ListView")
            ReadListView({ entries, "" }, listOptions);
        else if (name == "ColumnView")
            ReadColumnView({ entries, "" }, columnView);
        else if (name == "GalleryView")
            ReadGalleryView({ entries, "" }, galleryView);
    }

    // The folders' own ones
    for (const auto &[name, entries] : *ini)
    {
        static const std::string folder { "Folder " };

        if (!name.starts_with(folder))
            continue;

        FolderOptions options;
        const auto has = [&entries](const char *prefix){
            return std::any_of(entries.begin(), entries.end(), [prefix](const auto &e){ return e.first.starts_with(prefix); }); };

        if (const auto it { entries.find("AlwaysOpen") }; it != entries.end())
            options.alwaysOpen = ViewNamed(it->second);

        GroupReader { entries, "" }.read("Browse", options.browse);

        // What isn't there (edited by hand): as the defaults
        if (has("Icons."))
            ReadIconView({ entries, "Icons." }, options.icons.emplace(iconView));

        if (has("List."))
            ReadListView({ entries, "List." }, options.list.emplace(listOptions));

        if (has("Gallery."))
            ReadGalleryView({ entries, "Gallery." }, options.gallery.emplace(galleryView));

        if (!options.empty())
            folders[DecodeKey(name.substr(folder.size()))] = std::move(options);
    }

    if (auto v { value("Icons", "SortBy") })
        sortBy = *v == "Name" ? SortBy::Name : *v == "Kind" ? SortBy::Kind : *v == "Size" ? SortBy::Size : SortBy::Custom;

    if (auto v { value("Windows", "View") })
        if (view = ViewNamed(*v); view == FolderOptions::View::Any)
            view = FolderOptions::View::Icons; // "Grid"

    if (auto v { value("Windows", "ColumnWidth") })
        if (const int w { std::atoi(v->c_str()) }; w > 0)
            columnWidth = std::clamp(w, DESK_COLUMN_WIDTH_MIN, DESK_COLUMN_WIDTH_MAX);

    if (auto v { value("Windows", "PathBar") })
        pathBar = *v != "false";

    if (auto v { value("Windows", "StatusBar") })
        statusBar = *v != "false";

    if (auto v { value("Windows", "PreviewWidth") })
        if (const int w { std::atoi(v->c_str()) }; w > 0)
            previewWidth = std::clamp(w, DESK_PREVIEW_WIDTH_MIN, DESK_PREVIEW_WIDTH_MAX);

    // Comma separated (empty: every section expanded)
    if (auto v { value("Info", "Collapsed") })
    {
        infoCollapsed.clear();

        for (size_t start { 0 }; start <= v->size();)
        {
            const size_t end { std::min(v->find(',', start), v->size()) };

            if (end > start)
                infoCollapsed.insert(v->substr(start, end - start));

            start = end + 1;
        }
    }

    if (auto v { value("Windows", "NameOffset") })
        if (Int32 offset { 0 }; std::from_chars(v->data(), v->data() + v->size(), offset).ec == std::errc())
            listNameOffset = std::clamp(offset, -100000, 100000);

    for (const auto &[key, width] : { std::pair { "DateWidth", &listColumns.date },
                                      std::pair { "SizeWidth", &listColumns.size },
                                      std::pair { "KindWidth", &listColumns.kind } })
        if (auto v { value("Windows", key) })
            if (const int w { std::atoi(v->c_str()) }; w > 0)
                *width = std::clamp(w, DESK_LIST_COLUMN_MIN, 4000);

    // Numbered in order (the keys are sorted as text: "10" before "2")
    if (auto g { ini->find("Favorites") }; g != ini->end())
    {
        std::vector<std::pair<int, fs::path>> numbered;

        for (const auto &[key, dir] : g->second)
            if (int n { 0 }; std::from_chars(key.data(), key.data() + key.size(), n).ec == std::errc() && !dir.empty())
                numbered.emplace_back(n, dir);

        std::sort(numbered.begin(), numbered.end(), [](const auto &a, const auto &b){ return a.first < b.first; });
        favorites.emplace();

        for (auto &[n, dir] : numbered)
            favorites->emplace_back(std::move(dir));
    }

    if (auto g { ini->find("Positions") }; g != ini->end())
    {
        for (const auto &[key, cell] : g->second)
        {
            int col, row;

            if (std::sscanf(cell.c_str(), "%d,%d", &col, &row) == 2 && col >= 0 && row >= 0)
                positions[DecodeKey(key)] = SkIPoint::Make(col, row);
        }
    }
}

void Settings::save() noexcept
{
    const fs::path path { FilePath() };
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);

    // Write to a temporary file first so a crash can't leave a truncated settings file.
    const fs::path tmp { path.string() + ".tmp" };
    {
        std::ofstream out { tmp, std::ios::trunc };

        if (!out)
        {
            Log(CZError, CZLN, "Failed to write the settings file {}", tmp.string());
            return;
        }

        out << "[Background]\n";
        out << "Picture=" << picture.string() << '\n';
        if (!nightPicture.empty())
            out << "NightPicture=" << nightPicture.string() << '\n';
        out << "Appearance=" << (appearance == Appearance::Day ? "Day" : appearance == Appearance::Night ? "Night" : "Automatic") << '\n';
        out << "UsePicture=" << (usePicture ? "true" : "false") << '\n';
        out << "Fit=" << (fit == Fit::Contain ? "Contain" : fit == Fit::Fill ? "Fill" : "Cover") << '\n';
        out << "Color=" << ColorCode(color) << "\n\n";
        out << "[Icons]\nSize=" << icons.iconSize << '\n';
        out << "SortBy=" << (sortBy == SortBy::Name ? "Name" : sortBy == SortBy::Kind ? "Kind" : sortBy == SortBy::Size ? "Size" : "Custom") << '\n';
        WriteIcons(out, "", icons);
        out << "\n[IconView]\n";
        WriteIconView(out, "", iconView);
        out << "\n[ListView]\n";
        WriteListView(out, "", listOptions);
        out << "\n[ColumnView]\n";
        WriteColumnView(out, columnView);
        out << "\n[GalleryView]\n";
        WriteGalleryView(out, "", galleryView);
        out << '\n';

        for (const auto &[dir, options] : folders)
        {
            if (options.empty())
                continue;

            out << "[Folder " << EncodeKey(dir) << "]\n";

            if (options.alwaysOpen != FolderOptions::View::Any)
                out << "AlwaysOpen=" << ViewName(options.alwaysOpen) << '\n';

            if (options.browse)
                out << "Browse=true\n";

            if (options.icons)
                WriteIconView(out, "Icons.", *options.icons);

            if (options.list)
                WriteListView(out, "List.", *options.list);

            if (options.gallery)
                WriteGalleryView(out, "Gallery.", *options.gallery);

            out << '\n';
        }

        out << "[Windows]\nView=" << (view == FolderOptions::View::Icons ? "Grid" : ViewName(view)) << '\n';
        out << "ColumnWidth=" << columnWidth << '\n';
        out << "PreviewWidth=" << previewWidth << '\n';
        out << "PathBar=" << Bool(pathBar) << '\n';
        out << "StatusBar=" << Bool(statusBar) << '\n';
        if (listNameOffset)
            out << "NameOffset=" << *listNameOffset << '\n';
        out << "DateWidth=" << listColumns.date << '\n';
        out << "SizeWidth=" << listColumns.size << '\n';
        out << "KindWidth=" << listColumns.kind << "\n\n";
        out << "[Info]\nCollapsed=";

        for (auto it { infoCollapsed.begin() }; it != infoCollapsed.end(); it++)
            out << (it == infoCollapsed.begin() ? "" : ",") << *it;

        out << "\n\n";
        if (favorites)
        {
            out << "[Favorites]\n";

            for (size_t i = 0; i < favorites->size(); i++)
                out << i << '=' << (*favorites)[i].string() << '\n';

            out << '\n';
        }

        out << "[Positions]\n";

        for (const auto &[key, cell] : positions)
            out << EncodeKey(key) << '=' << cell.x() << ',' << cell.y() << '\n';
    }

    fs::rename(tmp, path, ec);

    if (ec)
        Log(CZError, CZLN, "Failed to save the settings file {}: {}", path.string(), ec.message());
}

static constexpr const char *StoredPictureStem { "wallpaper" };

bool Settings::IsStoredPicture(const fs::path &path) noexcept
{
    return !path.empty() && path.parent_path() == FilePath().parent_path() && path.stem() == StoredPictureStem;
}

fs::path Settings::StorePicture(const fs::path &source) noexcept
{
    if (source.empty() || IsStoredPicture(source))
        return source;

    const fs::path dir { FilePath().parent_path() };
    std::error_code ec;
    fs::create_directories(dir, ec);

    // Its extension kept: it tells the decoders (and SVG) what it is
    std::string ext { source.extension().string() };
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c){ return char(std::tolower(c)); });
    const fs::path target { dir / (std::string(StoredPictureStem) + ext) };
    const fs::path tmp { dir / (std::string(StoredPictureStem) + ".tmp" + ext) };

    // Aside first, then renamed over the previous one: never half written
    if (!fs::copy_file(source, tmp, fs::copy_options::overwrite_existing, ec))
    {
        Log(CZError, CZLN, "Can't copy the desktop picture {}: {}", source.string(), ec.message());
        fs::remove(tmp, ec);
        return source;
    }

    fs::rename(tmp, target, ec);

    if (ec)
    {
        Log(CZError, CZLN, "Can't store the desktop picture at {}: {}", target.string(), ec.message());
        fs::remove(tmp, ec);
        return source;
    }

    // The previous one (another extension)
    for (const auto &entry : fs::directory_iterator(dir, ec))
        if (entry.path() != target && entry.path().stem() == StoredPictureStem)
            fs::remove(entry.path(), ec);

    Log(CZInfo, CZLN, "Desktop picture {} stored at {}", source.string(), target.string());
    return target;
}
