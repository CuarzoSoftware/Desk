#include <Core/Transfers.h>
#include <Core/CopyJob.h>
#include <Core/Desk.h>
#include <Core/FileJobs.h>
#include <Core/Log.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/AK/Nodes/AKCheckBox.h>
#include <CZ/Marco/Roles/MDialog.h>
#include <algorithm>
#include <sys/stat.h>

namespace fs = std::filesystem;

Transfers::Transfers() noexcept
{
    m_timer.setCallback([this](CZTimer*){ update(); });
}

Transfers::~Transfers() = default;

static bool Exists(const fs::path &path) noexcept
{
    struct stat st {};
    return lstat(path.c_str(), &st) == 0;
}

// Whether @p path is @p dir or is in it
static bool IsIn(const fs::path &path, const fs::path &dir) noexcept
{
    const fs::path rel { path.lexically_relative(dir) };
    return !rel.empty() && *rel.begin() != "..";
}

// "Notes 2.txt": the first one with that name that's neither there nor in @p taken
static fs::path FreeName(const fs::path &path, bool isDir, const std::unordered_set<std::string> &taken) noexcept
{
    const std::string base { isDir ? path.filename().string() : path.stem().string() }, ext { isDir ? std::string() : path.extension().string() };

    for (int n { 2 };; n++)
    {
        const fs::path free { path.parent_path() / (base + " " + std::to_string(n) + ext) };

        if (!Exists(free) && !taken.contains(free.filename().string()))
            return free;
    }
}

// Long names without their middle, so they don't fill the dialog
static std::string ShortName(const std::string &name) noexcept
{
    static constexpr size_t Max { 60 }, Side { 28 };

    if (name.size() <= Max)
        return name;

    const auto isContinuation = [&name](size_t i){ return (static_cast<unsigned char>(name[i]) & 0xC0) == 0x80; };
    size_t left { Side }, right { name.size() - Side };

    while (left > 0 && isContinuation(left))
        left--;

    while (right < name.size() && isContinuation(right))
        right++;

    return name.substr(0, left) + "…" + name.substr(right);
}

void Transfers::add(const std::vector<fs::path> &files, const fs::path &dir, bool copy) noexcept
{
    std::error_code ec;
    const auto target { fs::weakly_canonical(dir, ec) };
    struct stat targetStat {};

    if (ec || !fs::is_directory(target, ec) || stat(target.c_str(), &targetStat) != 0)
        return;

    Request request;
    request.dir = target;

    for (const auto &file : files)
    {
        // The file itself (a symlink is moved as such, not what it points to), in a real folder.
        const auto abs { fs::absolute(file, ec).lexically_normal() };

        if (ec || abs.filename().empty())
            continue;

        const auto src { fs::weakly_canonical(abs.parent_path(), ec) / abs.filename() };
        struct stat srcStat {};

        if (ec || lstat(src.c_str(), &srcStat) != 0)
            continue;

        // Not into itself (or a folder inside it).
        if (IsIn(target, src))
            continue;

        const bool isDir { S_ISDIR(srcStat.st_mode) };

        // Copied where it already is: a copy next to it with another name ("Notes copy.txt", like Finder)
        if (copy && src.parent_path() == target)
        {
            const std::string base { isDir ? src.filename().string() : src.stem().string() }, ext { isDir ? std::string() : src.extension().string() };
            fs::path to { target / (base + " copy" + ext) };

            if (Exists(to))
                to = FreeName(to, isDir, {});

            request.items.push_back({ src, to, false, isDir });
            continue;
        }

        // Like Finder: moving to another disk copies. Not moved if it's already there
        const bool move { !copy && srcStat.st_dev == targetStat.st_dev };

        if (!move || src.parent_path() != target)
            request.items.push_back({ src, target / src.filename(), move, isDir });
    }

    if (request.items.empty())
        return;

    m_requests.emplace_back(std::move(request));
    update();
}

void Transfers::update() noexcept
{
    if (m_dialog && m_dialog->mapped())
        return;

    m_dialog.reset();

    while (!m_requests.empty() && resolve(m_requests.front()))
    {
        start(m_requests.front());
        m_requests.pop_front();
    }
}

bool Transfers::resolve(Request &request) noexcept
{
    for (; request.next < request.items.size(); request.next++)
    {
        Item &item { request.items[request.next] };
        struct stat existing {};

        // Two of the items have the same name (they come from different folders)
        if (request.taken.contains(item.to.filename().string()))
            apply(request, item, Answer::KeepBoth);
        else if (lstat(item.to.c_str(), &existing) != 0)
            request.taken.insert(item.to.filename().string());
        else
        {
            const bool existingDir { S_ISDIR(existing.st_mode) };
            const auto &answer { existingDir ? request.forFolders : request.forFiles };

            // It can't be deleted if any of them is in it. Nor merged if only one is a folder
            const bool canReplace { std::none_of(request.items.begin(), request.items.end(), [&item](const Item &other){ return IsIn(other.from, item.to); }) };

            if (!answer || (*answer == Answer::Replace && !canReplace) || (*answer == Answer::Merge && (!item.isDir || !canReplace)))
            {
                ask(request, item, existingDir);
                return false;
            }

            apply(request, item, *answer);
        }
    }

    return true;
}

void Transfers::apply(Request &request, Item &item, Answer answer) noexcept
{
    item.plain = false;
    item.replace = answer == Answer::Replace;
    item.skip = answer == Answer::Skip;

    if (answer == Answer::KeepBoth)
        item.to = FreeName(item.to, item.isDir, request.taken);

    if (!item.skip)
        request.taken.insert(item.to.filename().string());
}

void Transfers::ask(Request &request, Item &item, bool existingDir) noexcept
{
    const bool canReplace { std::none_of(request.items.begin(), request.items.end(), [&item](const Item &other){ return IsIn(other.from, item.to); }) };
    const bool canMerge { canReplace && existingDir && item.isDir };
    const std::string name { "“" + ShortName(item.to.filename().string()) + "”" }, doing { item.move ? "moving" : "copying" };
    std::string title, message;

    if (canReplace)
    {
        // Files: which one is newer
        struct stat from {}, to {};
        std::string there { "An item" }, one { "the one" };

        if (!existingDir && !item.isDir && lstat(item.from.c_str(), &from) == 0 && lstat(item.to.c_str(), &to) == 0 &&
            from.st_mtim.tv_sec != to.st_mtim.tv_sec)
        {
            const bool newer { from.st_mtim.tv_sec > to.st_mtim.tv_sec };
            there = newer ? "An older item" : "A newer item";
            one = newer ? "the newer one" : "the older one";
        }

        title = there + " named " + name + " already exists in this location. Do you want to replace it with " + one + " you’re " + doing + "?";
    }
    else
        title = "An item named " + name + " already exists in this location. It can’t be replaced because what you’re " + doing + " is in it.";

    if (canMerge)
        message = "Merging adds what the folder doesn’t have, and keeps the files already in it. Replacing it deletes everything in it.";
    else if (canReplace && existingDir)
        message = "It’s a folder: replacing it deletes everything in it.";

    m_dialog = std::make_unique<MDialog>(title, message);
    m_dialog->layout().setWidth(DialogWidth);
    m_dialog->setIcon(existingDir ? "folder" : "file_copy", AKTheme::SystemGray);
    m_dialog->setTitle(item.move ? "Move" : "Copy");

    // Others to ask about
    size_t left { 0 };

    for (size_t i = request.next + 1; i < request.items.size(); i++)
        left += Exists(request.items[i].to);

    AKCheckBox *all { nullptr };

    if (left > 0)
        all = &m_dialog->own(std::make_unique<AKCheckBox>("Apply to All", false, &m_dialog->content));

    const auto answer = [this, all, existingDir](Answer answer)
    {
        return [this, all, existingDir, answer]{
            Request &request { m_requests.front() };

            // Replacing files isn't permission to delete folders
            if (all && all->checked())
            {
                const bool harmless { answer == Answer::KeepBoth || answer == Answer::Skip };

                if (harmless || existingDir)
                    request.forFolders = answer;

                if (harmless || !existingDir)
                    request.forFiles = answer;
            }

            apply(request, request.items[request.next++], answer);
            m_timer.start(0);
            return true;
        };
    };

    using Role = MDialog::Role;
    m_dialog->addButton("Keep Both", canReplace ? Role::Normal : Role::Default, answer(Answer::KeepBoth));

    if (request.items.size() > 1)
        m_dialog->addButton("Skip", Role::Normal, answer(Answer::Skip));

    m_dialog->addButton("Stop", Role::Cancel, [this]{
        m_requests.pop_front();
        m_timer.start(0);
        return true;
    });

    // Return doesn't delete folders
    if (canReplace)
        m_dialog->addButton("Replace", existingDir ? Role::Normal : Role::Default, answer(Answer::Replace));

    if (canMerge)
        m_dialog->addButton("Merge", Role::Default, answer(Answer::Merge));

    m_dialog->open();
    m_dialog->activate();
}

void Transfers::start(const Request &request) noexcept
{
    // mv: without replacing what's there (-n), into the folder (-t). At once, it's in the same disk
    std::vector<std::string> plain { "mv", "-n", "-t", request.dir.string(), "--" };
    const size_t fixed { plain.size() };
    std::vector<CopyJob::Item> moves, copies;

    for (const Item &item : request.items)
    {
        if (item.skip)
            continue;

        if (item.move && item.plain)
            plain.emplace_back(item.from.string());
        else
            (item.move ? moves : copies).push_back({ item.from, item.to, item.replace });
    }

    if (plain.size() > fixed)
    {
        Log(CZInfo, CZLN, "Moving {} item(s) into {}", plain.size() - fixed, request.dir.string());
        Desk::Spawn(plain);
    }

    const std::string path { request.dir.string() }, name { GetDesk()->displayName(request.dir) };
    const bool removable { path.starts_with("/run/media/") || path.starts_with("/media/") };

    for (const auto *items : { &moves, &copies })
        if (!items->empty())
        {
            const bool move { items == &moves };
            Log(CZInfo, CZLN, "{} {} item(s) into {}", move ? "Moving" : "Copying", items->size(), path);
            GetDesk()->jobs->add(std::make_unique<CopyJob>(*items, request.dir, name, removable, move));
        }
}
