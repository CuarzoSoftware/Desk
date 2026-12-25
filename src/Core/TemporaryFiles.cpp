#include <Core/TemporaryFiles.h>
#include <Core/Types.h>
#include <Core/Log.h>
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <random>
#include <sys/stat.h>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

fs::path TemporaryFiles::NewPath(const fs::path &dir, const char *prefix) noexcept
{
    static constexpr char Characters[] { "abcdefghijklmnopqrstuvwxyz0123456789" };
    std::random_device random;
    struct stat st {};

    while (true)
    {
        std::string name { prefix };

        for (int i = 0; i < 8; i++)
            name += Characters[random() % (sizeof(Characters) - 1)];

        if (lstat((dir / name).c_str(), &st) != 0)
            return dir / name;
    }
}

bool TemporaryFiles::DeleteTree(const fs::path &path) noexcept
{
    std::error_code ec;
    bool ok { true };

    if (fs::is_directory(fs::symlink_status(path, ec)))
    {
        // They couldn't be moved nor emptied if they're read only
        chmod(path.c_str(), 0700);
        std::vector<fs::path> children;

        for (fs::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec))
            children.emplace_back(it->path());

        for (const auto &child : children)
            ok = DeleteTree(child) && ok;
    }

    if (::remove(path.c_str()) == 0 || errno == ENOENT)
        return ok;

    Log(CZWarning, CZLN, "Can't delete {}: {}", path.string(), strerror(errno));
    return false;
}

static fs::path LinksDir() noexcept
{
    if (const char *state { getenv("XDG_STATE_HOME") }; state && state[0] == '/')
        return fs::path(state) / "cz-desk/archives";

    const char *home { getenv("HOME") };
    return home && home[0] == '/' ? fs::path(home) / ".local/state/cz-desk/archives" : fs::path();
}

TemporaryFiles::Link::Link(const fs::path &file) noexcept
{
    std::error_code ec;
    const fs::path dir { LinksDir() };

    if (dir.empty())
        return;

    fs::create_directories(dir, ec);
    m_link = dir / file.filename();
    fs::create_symlink(fs::absolute(file, ec), m_link, ec);
}

TemporaryFiles::Link::~Link()
{
    std::error_code ec;

    if (!m_link.empty())
        fs::remove(m_link, ec);
}

void TemporaryFiles::DeleteLeftovers() noexcept
{
    std::vector<fs::path> links;
    std::error_code ec;

    for (fs::directory_iterator it(LinksDir(), ec), end; !ec && it != end; it.increment(ec))
        links.emplace_back(it->path());

    if (links.empty())
        return;

    std::thread([links]{
        for (const auto &link : links)
        {
            std::error_code ec;
            const fs::path file { fs::read_symlink(link, ec) };
            const std::string name { file.filename().string() };
            const auto prefixes = { ExpandPrefix, CompressPrefix, CopyPrefix, ReplacedPrefix };

            // Only what a job makes
            if (ec || !file.is_absolute() || std::none_of(prefixes.begin(), prefixes.end(), [&name](const char *p){ return name.starts_with(p); }))
                continue;

            // Its disk may not be mounted now: the next time
            if (!fs::exists(file.parent_path(), ec))
                continue;

            Log(CZInfo, CZLN, "Deleting {}, left by a job that didn't end", file.string());
            DeleteTree(file);
            fs::remove(link, ec);
        }
    }).detach();
}
