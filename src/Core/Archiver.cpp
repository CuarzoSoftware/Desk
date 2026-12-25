#include <Core/Archiver.h>
#include <Core/Desk.h>
#include <Core/FileJobs.h>
#include <Core/TemporaryFiles.h>
#include <Surfaces/ContextMenu.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/AK/Nodes/AKTextInput.h>
#include <CZ/Marco/Nodes/MPopUpButton.h>
#include <CZ/Marco/Roles/MDialog.h>
#include <algorithm>
#include <unistd.h>
#include <unordered_set>

namespace fs = std::filesystem;

static constexpr SkScalar CompressWidth { 400.f }; // At least

// The ones offered in Compress As…
static constexpr std::pair<ArchiveLevel, const char*> Levels[]
{
    { ArchiveLevel::Fastest,  "Fastest" },
    { ArchiveLevel::Normal,   "Normal" },
    { ArchiveLevel::Smallest, "Smallest File" }
};

Archiver::Archiver() noexcept
{
    TemporaryFiles::DeleteLeftovers();
}

Archiver::~Archiver() = default;

bool Archiver::IsArchive(const std::string &mimeType) noexcept
{
    // Those in the desktop entry (data/org.cuarzo.ArchiveUtility.desktop)
    static const std::unordered_set<std::string> types {
        "application/zip", "application/x-7z-compressed", "application/vnd.rar", "application/x-rar",
        "application/x-tar", "application/x-ustar", "application/x-compressed-tar", "application/x-bzip-compressed-tar",
        "application/x-bzip2-compressed-tar", "application/x-xz-compressed-tar", "application/x-zstd-compressed-tar",
        "application/x-lz4-compressed-tar", "application/x-lzma-compressed-tar", "application/x-lzip-compressed-tar",
        "application/x-tarz", "application/gzip", "application/x-bzip", "application/x-bzip2", "application/x-xz",
        "application/zstd", "application/x-lz4", "application/x-lzma", "application/x-lzip", "application/x-compress",
        "application/x-lha", "application/vnd.ms-cab-compressed", "application/x-cpio", "application/x-cpio-compressed",
        "application/x-xar"
    };

    return types.contains(mimeType);
}

std::vector<fs::path> Archiver::Compressible(const std::vector<const DeskEntry*> &entries) noexcept
{
    std::vector<fs::path> files;

    for (const DeskEntry *e : entries)
        if (e->kind == DeskEntry::Kind::File)
            files.emplace_back(e->path);

    // In the trash they're all in it
    return !files.empty() && Desk::InTrash(files.front()) ? std::vector<fs::path> {} : files;
}

std::vector<fs::path> Archiver::Expandable(const std::vector<const DeskEntry*> &entries) noexcept
{
    std::vector<fs::path> files;

    for (const DeskEntry *e : entries)
    {
        if (e->kind != DeskEntry::Kind::File || e->launcher || !IsArchive(e->mimeType))
            return {};

        files.emplace_back(e->path);
    }

    return files;
}

void Archiver::AddMenuItems(ContextMenu &menu, const std::vector<const DeskEntry*> &entries, MToplevel *parent) noexcept
{
    const auto archives { Expandable(entries) }, files { Compressible(entries) };

    if (archives.empty() && files.empty())
        return;

    menu.addDivider();

    if (!archives.empty())
        menu.addAction("Expand", [archives]{ GetDesk()->archiver->expand(archives); });

    if (files.empty())
        return;

    // Long names would make the menu as wide
    std::string name { files.front().filename().string() };

    if (files.size() == 1 && name.size() > 40)
    {
        size_t end { 36 };

        while (end > 0 && (UInt8(name[end]) & 0xC0) == 0x80) // Not in the middle of a character
            end--;

        name = name.substr(0, end) + "…";
    }

    menu.addAction(files.size() == 1 ? "Compress “" + name + "”" : "Compress " + std::to_string(files.size()) + " Items",
                   [files]{ GetDesk()->archiver->compress(files); });
    menu.addAction("Compress As…", [files, parent { CZWeak<MToplevel>(parent) }]{ GetDesk()->archiver->askCompress(files, parent.get()); });
}

/* ------------------------------------------- Jobs ------------------------------------------- */

// Where what's made from @p file goes: its folder, or else the desktop (e.g. it's in a read only
// disk, or in the trash)
static fs::path FolderFor(const fs::path &file) noexcept
{
    const fs::path dir { file.parent_path() };
    return Desk::InTrash(file) || access(dir.c_str(), W_OK | X_OK) != 0 ? GetDesk()->desktopDir() : dir;
}

// "Photos.zip" for a folder or file named so (without its extension: "notes.zip"), like Finder
static std::string ArchiveName(const std::vector<fs::path> &files) noexcept
{
    if (files.size() != 1)
        return "Archive";

    std::error_code ec;
    const fs::path &file { files.front() };
    const std::string stem { fs::is_directory(file, ec) ? std::string() : file.stem().string() };
    return stem.empty() ? file.filename().string() : stem;
}

void Archiver::expand(const std::vector<fs::path> &files) noexcept
{
    for (const auto &file : files)
    {
        const fs::path dir { FolderFor(file) };
        add(ArchiveJob::Expand(file, dir), dir != file.parent_path());
    }
}

void Archiver::compress(const std::vector<fs::path> &files) noexcept
{
    if (files.empty())
        return;

    const fs::path dir { FolderFor(files.front()) };
    add(ArchiveJob::Compress(files, dir, ArchiveName(files), ArchiveFormat::Zip, ArchiveLevel::Normal), dir != files.front().parent_path());
}

void Archiver::add(std::unique_ptr<ArchiveJob> job, bool elsewhere) noexcept
{
    // Not where it's expected: shown there
    std::function<void()> show;

    if (elsewhere)
        show = [raw = job.get()]{ GetDesk()->openFolder(raw->result().parent_path(), false, raw->result().filename().string()); };

    GetDesk()->jobs->add(std::move(job), std::move(show));
}

/* ----------------------------------------- Dialog ----------------------------------------- */

void Archiver::askCompress(const std::vector<fs::path> &files, MToplevel *parent) noexcept
{
    if (files.empty())
        return;

    m_compressDialog = std::make_unique<MDialog>(files.size() == 1 ? "Compress “" + files.front().filename().string() + "”"
                                                                   : "Compress " + std::to_string(files.size()) + " Items");
    MDialog &dialog { *m_compressDialog };
    dialog.layout().setWidth(CompressWidth);
    dialog.setIcon("folder_zip", AKTheme::SystemGray);

    // [Name:][field]
    const auto row = [&dialog](const char *label) -> AKContainer & {
        auto &box { dialog.own(std::make_unique<AKContainer>(YGFlexDirectionRow, false, &dialog.content)) };
        box.layout().setAlignItems(YGAlignCenter);
        box.layout().setGap(YGGutterColumn, 8.f);
        auto &text { dialog.own(std::make_unique<AKText>(label, &box)) };
        text.setFontSize(13.f);
        text.setTextColor(AKTheme::Label);
        text.layout().setWidth(88.f);
        text.layout().setFlexShrink(0.f);
        return box;
    };

    std::vector<std::string> formats, levels;

    for (const auto &info : ArchiveFormats)
        formats.emplace_back(std::string(info.name) + "  " + info.extension);

    for (const auto &level : Levels)
        levels.emplace_back(level.second);

    auto &name { dialog.own(std::make_unique<AKTextInput>("Name", &row("Name:"))) };
    auto &format { dialog.own(std::make_unique<MPopUpButton>(formats, &row("Format:"))) };
    auto &level { dialog.own(std::make_unique<MPopUpButton>(levels, &row("Compression:"))) };
    name.setText(ArchiveName(files));
    level.setSelectedIndex(1);

    for (MPopUpButton *popUp : { &format, &level })
    {
        popUp->layout().setJustifyContent(YGJustifySpaceBetween);
        popUp->setBordered(true);
    }

    for (AKNode *control : { static_cast<AKNode*>(&name), static_cast<AKNode*>(&format), static_cast<AKNode*>(&level) })
    {
        // As wide as the dialog lets them, not as their text
        control->layout().setWidth(120.f);
        control->layout().setMinWidth(0.f);
        control->layout().setFlexGrow(1.f);
    }

    name.onSubmit.subscribe(&name, [&dialog](const std::string &){ dialog.accept(); });
    name.onCancel.subscribe(&name, [&dialog]{ dialog.reject(); });

    dialog.addButton("Cancel", MDialog::Role::Cancel);
    dialog.addButton("Compress", MDialog::Role::Default, [this, files, &name, &format, &level]{
        const std::string &text { name.text() };

        if (text.empty() || text == "." || text == ".." || text.find('/') != std::string::npos)
            return false;

        const fs::path dir { FolderFor(files.front()) };
        add(ArchiveJob::Compress(files, dir, text, ArchiveFormats[std::min(format.selectedIndex(), std::size(ArchiveFormats) - 1)].format,
                                 Levels[std::min(level.selectedIndex(), std::size(Levels) - 1)].first), dir != files.front().parent_path());
        return true;
    });

    if (parent)
        dialog.open(*parent);
    else
        dialog.open();

    dialog.activate();
    name.focus();
    name.editor.selectAll();
}
