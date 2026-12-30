#include <Core/AppImage.h>
#include <Core/Log.h>
#include <Core/Thumbnails.h>
#include <CZ/XDG/XDGDesktopEntry.h>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
#include <fstream>
#include <poll.h>
#include <spawn.h>
#include <sstream>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>

extern char **environ;

namespace fs = std::filesystem;
using namespace CZ;

namespace
{
    constexpr size_t MaxLogoSize { 8 * 1024 * 1024 };
    constexpr size_t MaxRuntimeSize { 4 * 1024 * 1024 };
    constexpr std::chrono::seconds MaxTime { 5 };

    struct File
    {
        File(const fs::path &path) noexcept : fd(open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK))
        {
            if (fd >= 0 && (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode)))
            {
                close(fd);
                fd = -1;
            }
        }

        ~File() noexcept { if (fd >= 0) close(fd); }
        File(const File &) = delete;
        File &operator=(const File &) = delete;

        bool read(void *data, size_t size, UInt64 offset) const noexcept
        {
            return fd >= 0 && pread(fd, data, size, off_t(offset)) == ssize_t(size);
        }

        int fd;
        struct stat info {};
    };

    template<class Header>
    UInt64 ElfSize(const File &file) noexcept
    {
        Header header;

        if (!file.read(&header, sizeof(header), 0))
            return 0;

        // Its section headers are the last thing in it
        const UInt64 table { UInt64(header.e_shentsize) * header.e_shnum };
        return header.e_shoff > UInt64(file.info.st_size) ? 0 : header.e_shoff + table;
    }

    // Where the program ends and the SquashFS image starts (0: it isn't an AppImage of type 2)
    UInt64 ImageOffset(const File &file) noexcept
    {
        unsigned char ident[EI_NIDENT];
        char magic[4];

        if (!file.read(ident, sizeof(ident), 0) || memcmp(ident, ELFMAG, SELFMAG) != 0 || memcmp(ident + 8, "AI\x02", 3) != 0)
            return 0;

        const UInt64 offset { ident[EI_CLASS] == ELFCLASS64 ? ElfSize<Elf64_Ehdr>(file) : ElfSize<Elf32_Ehdr>(file) };
        return offset > 0 && file.read(magic, sizeof(magic), offset) && memcmp(magic, "hsqs", 4) == 0 ? offset : 0;
    }

    // What @p args print, empty if they fail
    std::string Output(std::vector<std::string> args) noexcept
    {
        int out[2];

        if (pipe2(out, O_CLOEXEC) != 0)
            return {};

        std::vector<char*> argv;

        for (auto &arg : args)
            argv.push_back(arg.data());

        argv.push_back(nullptr);

        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
        posix_spawn_file_actions_adddup2(&actions, out[1], STDOUT_FILENO);
        posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);

        posix_spawnattr_t attr;
        posix_spawnattr_init(&attr);
        posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK);
        sigset_t none;
        sigemptyset(&none);
        posix_spawnattr_setsigmask(&attr, &none);

        pid_t pid { -1 };
        const int error { posix_spawnp(&pid, argv[0], &actions, &attr, argv.data(), environ) };
        posix_spawn_file_actions_destroy(&actions);
        posix_spawnattr_destroy(&attr);
        close(out[1]);

        if (error != 0)
        {
            close(out[0]);
            return {};
        }

        // Killed if it takes too long or prints too much
        const auto deadline { std::chrono::steady_clock::now() + MaxTime };
        std::string data;
        bool done { false };

        while (!done && data.size() <= MaxLogoSize)
        {
            const auto left { std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count() };
            pollfd ready { out[0], POLLIN, 0 };

            if (left <= 0)
                break;

            if (const int r { poll(&ready, 1, int(left)) }; r < 0 && errno == EINTR)
                continue;
            else if (r <= 0)
                break;

            char buffer[65536];
            const ssize_t n { read(out[0], buffer, sizeof(buffer)) };

            if (n > 0)
                data.append(buffer, size_t(n));
            else if (n == 0)
                done = true;
            else if (errno != EINTR)
                break;
        }

        close(out[0]);

        if (!done)
            kill(pid, SIGKILL);

        int status { 0 };

        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}

        return done && WIFEXITED(status) && WEXITSTATUS(status) == 0 ? data : std::string {};
    }

    // By its contents (nullptr: neither PNG nor SVG)
    const char *Extension(const std::string &logo) noexcept
    {
        if (logo.starts_with("\x89PNG\r\n\x1a\n"))
            return ".png";

        return std::string_view(logo).substr(0, 4096).find("<svg") != std::string_view::npos ? ".svg" : nullptr;
    }

    std::string Trimmed(std::string_view text) noexcept
    {
        const auto first { text.find_first_not_of(" \t\r\n") };
        return first == std::string_view::npos ? std::string {} : std::string(text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1));
    }

    // The value of the attribute @p name in @p tag: its position and size (0, 0: it has none)
    std::pair<size_t, size_t> Attribute(const std::string &tag, std::string_view name) noexcept
    {
        for (size_t at { tag.find(name) }; at != std::string::npos; at = tag.find(name, at + 1))
        {
            const size_t quote { at + name.size() + 1 };

            if (at == 0 || !std::strchr(" \t\r\n", tag[at - 1]) || quote >= tag.size() || tag[quote - 1] != '=' || !std::strchr("\"'", tag[quote]))
                continue;

            if (const size_t end { tag.find(tag[quote], quote + 1) }; end != std::string::npos)
                return { quote + 1, end - quote - 1 };
        }

        return {};
    }

    // Skia ignores <style>, where some editors (e.g. Illustrator) set the colors: the rules of the
    // classes (".name { … }") are moved to the style of the elements with them
    std::string WithInlineStyles(const std::string &svg) noexcept
    {
        std::unordered_map<std::string, std::string> classes;

        for (size_t open { svg.find("<style") }; open != std::string::npos; open = svg.find("<style", open + 1))
        {
            const size_t end { svg.find("</style", open) };
            size_t at { svg.find('>', open) };

            while (end != std::string::npos && at < end)
            {
                const size_t start { svg.find('{', ++at) }, close { svg.find('}', at) };

                if (start >= end || close >= end || close < start)
                    break;

                std::string selectors { svg.substr(at, start - at) }, rules { Trimmed(std::string_view(svg).substr(start + 1, close - start - 1)) };
                std::replace(rules.begin(), rules.end(), '"', '\'');
                std::stringstream list { selectors };
                std::string selector;

                if (!rules.empty() && rules.back() != ';')
                    rules += ';';

                while (std::getline(list, selector, ','))
                {
                    // The first one may come after "<![CDATA["
                    selector = Trimmed(selector);

                    if (selector.starts_with("<![CDATA["))
                        selector = Trimmed(std::string_view(selector).substr(9));

                    if (selector.starts_with('.') && selector.find_first_of(" .#:>+~[", 1) == std::string::npos)
                        classes[selector.substr(1)] += rules;
                }

                at = close;
            }
        }

        if (classes.empty())
            return svg;

        std::string out;
        size_t at { 0 };

        while (at < svg.size())
        {
            const size_t open { svg.find('<', at) }, close { open == std::string::npos ? open : svg.find('>', open) };

            if (close == std::string::npos)
                break;

            out.append(svg, at, open - at);
            std::string tag { svg.substr(open, close - open + 1) };
            at = close + 1;

            if (const auto [names, size] { Attribute(tag, "class") }; size > 0)
            {
                std::stringstream list { tag.substr(names, size) };
                std::string name, rules;

                while (list >> name)
                    if (const auto it { classes.find(name) }; it != classes.end())
                        rules += it->second;

                // Its own style goes last: it wins
                if (const size_t style { Attribute(tag, "style").first }; !rules.empty() && style > 0)
                    tag.insert(style, rules);
                else if (!rules.empty())
                    tag.replace(names - 7, size + 8, "style=\"" + rules + "\"");
            }

            out += tag;
        }

        return out.append(svg, at);
    }

    fs::path CacheDir() noexcept
    {
        if (const char *cache { getenv("XDG_CACHE_HOME") }; cache && cache[0] == '/')
            return fs::path(cache) / "cz-desk/appimages";

        const char *home { getenv("HOME") };
        return home ? fs::path(home) / ".cache/cz-desk/appimages" : fs::path {};
    }

    // They mount their image with FUSE, the older ones through libfuse 2, which many distributions
    // don't install anymore
    bool CanMount(const fs::path &path) noexcept
    {
        if (access("/dev/fuse", R_OK | W_OK) != 0 || (!Thumbnails::IsInstalled("fusermount") && !Thumbnails::IsInstalled("fusermount3")))
            return false;

        static const bool hasFuse2 { []{
            void *library { dlopen("libfuse.so.2", RTLD_LAZY | RTLD_LOCAL) };

            if (library)
                dlclose(library);

            return library != nullptr;
        }() };

        if (hasFuse2)
            return true;

        const File file { path };
        std::string runtime(std::min(ImageOffset(file), UInt64(MaxRuntimeSize)), '\0');
        return !runtime.empty() && file.read(runtime.data(), runtime.size(), 0) && runtime.find("libfuse.so.2") == std::string::npos;
    }
}

bool AppImage::Is(const std::string &mimeType) noexcept
{
    return mimeType == "application/vnd.appimage" || mimeType == "application/x-iso9660-appimage";
}

bool AppImage::HasLogo(const std::string &mimeType) noexcept
{
    static const bool canRead { Thumbnails::IsInstalled("unsquashfs") };
    return canRead && mimeType == "application/vnd.appimage";
}

std::optional<fs::path> AppImage::Logo(const fs::path &path) noexcept
{
    const File file { path };
    const UInt64 offset { ImageOffset(file) };
    const fs::path cache { CacheDir() };

    if (offset == 0 || cache.empty())
        return {};

    const std::string prefix { Thumbnails::CacheName(path) + "-" };
    const std::string name { prefix + std::to_string(file.info.st_mtim.tv_sec) + "." + std::to_string(file.info.st_mtim.tv_nsec) +
                             "-" + std::to_string(file.info.st_size) };
    std::error_code ec;

    for (const char *extension : { ".png", ".svg" })
        if (const fs::path cached { cache / (name + extension) }; fs::is_regular_file(cached, ec))
            return cached;

    std::string logo { Output({ "unsquashfs", "-processors", "1", "-offset", std::to_string(offset), "-follow", "-cat", path.string(), ".DirIcon" }) };
    const char *extension { Extension(logo) };

    if (!extension)
    {
        Log(CZDebug, CZLN, "No logo in {}", path.string());
        return {};
    }

    if (std::strcmp(extension, ".svg") == 0)
        logo = WithInlineStyles(logo);

    fs::create_directories(cache, ec);

    // Those of its previous versions
    std::vector<fs::path> old;

    for (const auto &entry : fs::directory_iterator(cache, ec))
        if (entry.path().filename().native().starts_with(prefix))
            old.push_back(entry.path());

    for (const auto &logoFile : old)
        fs::remove(logoFile, ec);

    const fs::path final { cache / (name + extension) };
    const fs::path tmp { cache / (name + ".tmp-" + std::to_string(getpid())) };
    bool written;

    {
        std::ofstream out { tmp, std::ios::binary };
        out.write(logo.data(), std::streamsize(logo.size()));
        out.close();
        written = bool(out);
    }

    if (written)
        fs::rename(tmp, final, ec);

    if (!written || ec)
    {
        fs::remove(tmp, ec);
        return {};
    }

    return final;
}

bool AppImage::IsProgram(const fs::path &path) noexcept
{
    char magic[SELFMAG];
    return File(path).read(magic, sizeof(magic), 0) && memcmp(magic, ELFMAG, SELFMAG) == 0;
}

std::shared_ptr<const XDGDesktopEntry> AppImage::Launcher(const fs::path &path) noexcept
{
    auto entry { std::make_shared<XDGDesktopEntry>() };
    entry->path = path;
    entry->id = entry->name = path.stem().string();

    // Else it extracts itself to a temporary folder
    if (!CanMount(path))
        entry->exec = "env APPIMAGE_EXTRACT_AND_RUN=1 ";

    // Quoted as Exec says
    entry->exec += '"';

    for (const char c : path.native())
    {
        if (c == '%')
            entry->exec += '%';
        else if (std::strchr("\"`$\\", c))
            entry->exec += '\\';

        entry->exec += c;
    }

    entry->exec += '"';
    return entry;
}
