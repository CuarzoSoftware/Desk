#include <Core/Thumbnails.h>
#include <Core/Log.h>
#include <CZ/Core/CZTimer.h>
#include <array>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <spawn.h>
#include <sstream>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char **environ;

namespace fs = std::filesystem;
using namespace CZ;

namespace
{
    constexpr int MaxSeconds { 30 }; // A thumbnailer taking longer is killed

    /* ------------------------------------------ MD5 ------------------------------------------- */

    std::string Md5Hex(const std::string &input) noexcept
    {
        static constexpr uint32_t K[64] {
            0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
            0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
            0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
            0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
            0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
            0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
            0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
            0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391 };
        static constexpr int R[64] {
            7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
            4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21 };

        std::string msg { input };
        const uint64_t bits { uint64_t(input.size()) * 8 };
        msg.push_back(char(0x80));

        while (msg.size() % 64 != 56)
            msg.push_back(0);

        for (int i = 0; i < 8; i++)
            msg.push_back(char((bits >> (8 * i)) & 0xff));

        uint32_t h[4] { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476 };

        for (size_t chunk = 0; chunk < msg.size(); chunk += 64)
        {
            uint32_t w[16];

            for (int i = 0; i < 16; i++)
                w[i] = uint32_t(uint8_t(msg[chunk + i * 4])) | uint32_t(uint8_t(msg[chunk + i * 4 + 1])) << 8 |
                       uint32_t(uint8_t(msg[chunk + i * 4 + 2])) << 16 | uint32_t(uint8_t(msg[chunk + i * 4 + 3])) << 24;

            uint32_t a { h[0] }, b { h[1] }, c { h[2] }, d { h[3] };

            for (int i = 0; i < 64; i++)
            {
                uint32_t f;
                int g;

                if (i < 16)      { f = (b & c) | (~b & d); g = i; }
                else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) % 16; }
                else if (i < 48) { f = b ^ c ^ d;          g = (3 * i + 5) % 16; }
                else             { f = c ^ (b | ~d);       g = (7 * i) % 16; }

                const uint32_t t { d };
                d = c;
                c = b;
                const uint32_t x { a + f + K[i] + w[g] };
                b = b + ((x << R[i]) | (x >> (32 - R[i])));
                a = t;
            }

            h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        }

        static constexpr char hex[] { "0123456789abcdef" };
        std::string out;

        for (uint32_t v : h)
            for (int i = 0; i < 4; i++)
            {
                const uint8_t byte { uint8_t(v >> (8 * i)) };
                out.push_back(hex[byte >> 4]);
                out.push_back(hex[byte & 15]);
            }

        return out;
    }

    /* ------------------------------------------ PNG ------------------------------------------- */

    uint32_t Crc32(const uint8_t *data, size_t size, uint32_t crc = 0xffffffff) noexcept
    {
        static const auto table { []{
            std::array<uint32_t, 256> t {};

            for (uint32_t n = 0; n < 256; n++)
            {
                uint32_t c { n };

                for (int k = 0; k < 8; k++)
                    c = c & 1 ? 0xedb88320 ^ (c >> 1) : c >> 1;

                t[n] = c;
            }

            return t;
        }() };

        for (size_t i = 0; i < size; i++)
            crc = table[(crc ^ data[i]) & 0xff] ^ (crc >> 8);

        return crc;
    }

    constexpr uint8_t PngSignature[8] { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };

    uint32_t ReadBE(const std::string &s, size_t at) noexcept
    {
        return uint32_t(uint8_t(s[at])) << 24 | uint32_t(uint8_t(s[at + 1])) << 16 | uint32_t(uint8_t(s[at + 2])) << 8 | uint8_t(s[at + 3]);
    }

    void WriteBE(std::string &s, uint32_t v) noexcept
    {
        for (int i = 3; i >= 0; i--)
            s.push_back(char((v >> (8 * i)) & 0xff));
    }

    std::string ReadFile(const fs::path &path) noexcept
    {
        std::ifstream file { path, std::ios::binary };
        std::ostringstream data;
        data << file.rdbuf();
        return file ? data.str() : std::string {};
    }

    // Calls @p fn(type, data offset, data size) for each chunk, false if it isn't a PNG
    bool Chunks(const std::string &png, const std::function<void(std::string_view, size_t, size_t)> &fn) noexcept
    {
        if (png.size() < 8 || memcmp(png.data(), PngSignature, 8) != 0)
            return false;

        size_t at { 8 };

        while (at + 12 <= png.size())
        {
            const size_t size { ReadBE(png, at) };

            if (size > png.size() - at - 12)
                return false;

            fn(std::string_view(png).substr(at + 4, 4), at + 8, size);
            at += 12 + size;
        }

        return true;
    }

    // The text of the tEXt chunk @p key
    std::optional<std::string> Text(const std::string &png, std::string_view key) noexcept
    {
        std::optional<std::string> value;

        Chunks(png, [&](std::string_view type, size_t data, size_t size) {
            if (type != "tEXt" || value)
                return;

            const std::string_view text { std::string_view(png).substr(data, size) };

            if (text.size() > key.size() && text.starts_with(key) && text[key.size()] == '\0')
                value = std::string(text.substr(key.size() + 1));
        });

        return value;
    }

    // @p png with the spec's tEXt chunks (any it had with those keys replaced), after IHDR
    std::string Tagged(const std::string &png, const std::vector<std::pair<std::string, std::string>> &texts) noexcept
    {
        std::string out { png.substr(0, 8) };
        bool ok { false };

        const auto chunk = [&](std::string_view type, std::string_view data) {
            WriteBE(out, uint32_t(data.size()));
            const size_t start { out.size() };
            out.append(type);
            out.append(data);
            WriteBE(out, Crc32(reinterpret_cast<const uint8_t*>(out.data() + start), out.size() - start) ^ 0xffffffff);
        };

        ok = Chunks(png, [&](std::string_view type, size_t data, size_t size) {
            const std::string_view body { std::string_view(png).substr(data, size) };

            if (type == "tEXt")
                for (const auto &[key, value] : texts)
                    if (body.size() > key.size() && body.starts_with(key) && body[key.size()] == '\0')
                        return;

            out.append(png, data - 8, size + 12);

            if (type == "IHDR")
                for (const auto &[key, value] : texts)
                    chunk("tEXt", key + std::string(1, '\0') + value);
        });

        return ok ? out : std::string {};
    }

    /* -------------------------------------- The cache ----------------------------------------- */

    // As GLib's g_filename_to_uri() (the cache's file names are the MD5 of the URI: it must match)
    std::string FileUri(const fs::path &path) noexcept
    {
        static constexpr std::string_view allowed { "-_.!~*'()/:@&=+$," };
        static constexpr char hex[] { "0123456789ABCDEF" };
        std::string uri { "file://" };

        for (unsigned char c : path.native())
        {
            if (std::isalnum(c) || allowed.find(char(c)) != std::string_view::npos)
                uri.push_back(char(c));
            else
            {
                uri.push_back('%');
                uri.push_back(hex[c >> 4]);
                uri.push_back(hex[c & 15]);
            }
        }

        return uri;
    }

    fs::path CacheDir() noexcept
    {
        if (const char *cache { getenv("XDG_CACHE_HOME") }; cache && cache[0] == '/')
            return fs::path(cache) / "thumbnails";

        const char *home { getenv("HOME") };
        return home ? fs::path(home) / ".cache/thumbnails" : fs::path {};
    }

    struct Flavor { const char *dir; int pixels; };
    constexpr Flavor Flavors[] { { "normal", 128 }, { "large", 256 }, { "x-large", 512 }, { "xx-large", 1024 } };

    const Flavor &FlavorFor(int pixels) noexcept
    {
        for (const auto &f : Flavors)
            if (pixels <= f.pixels)
                return f;

        return Flavors[3];
    }

    std::optional<int64_t> MTime(const fs::path &path) noexcept
    {
        struct stat st;

        if (stat(path.c_str(), &st) != 0)
            return {};

        return int64_t(st.st_mtime);
    }

    /* ------------------------------------- Thumbnailers --------------------------------------- */

    struct Thumbnailer
    {
        std::vector<std::string> exec; // Split, with its %s %u %i %o
    };

    std::vector<std::string> SplitExec(const std::string &exec) noexcept
    {
        std::vector<std::string> args;
        std::string arg;
        char quote { 0 };
        bool any { false };

        for (char c : exec)
        {
            if (quote)
            {
                if (c == quote)
                    quote = 0;
                else
                    arg.push_back(c);
            }
            else if (c == '"' || c == '\'')
            {
                quote = c;
                any = true;
            }
            else if (std::isspace(static_cast<unsigned char>(c)))
            {
                if (any || !arg.empty())
                    args.push_back(std::move(arg));

                arg.clear();
                any = false;
            }
            else
                arg.push_back(c);
        }

        if (any || !arg.empty())
            args.push_back(std::move(arg));

        return args;
    }

    bool Executable(const std::string &program) noexcept
    {
        if (program.empty())
            return false;

        if (program.find('/') != std::string::npos)
            return access(program.c_str(), X_OK) == 0;

        const char *path { getenv("PATH") };
        std::stringstream dirs { path ? path : "/usr/local/bin:/usr/bin:/bin" };
        std::string dir;

        while (std::getline(dirs, dir, ':'))
            if (!dir.empty() && access((fs::path(dir) / program).c_str(), X_OK) == 0)
                return true;

        return false;
    }

    // By MIME type, the first data dir's first (user's, then the system's in XDG_DATA_DIRS order)
    const std::unordered_map<std::string, Thumbnailer> &Registry() noexcept
    {
        static const auto registry { []{
            std::unordered_map<std::string, Thumbnailer> map;
            std::vector<fs::path> dataDirs;

            if (const char *d { getenv("XDG_DATA_HOME") }; d && d[0] == '/')
                dataDirs.emplace_back(d);
            else if (const char *home { getenv("HOME") })
                dataDirs.emplace_back(fs::path(home) / ".local/share");

            const char *dirs { getenv("XDG_DATA_DIRS") };
            std::stringstream list { dirs && dirs[0] ? dirs : "/usr/local/share:/usr/share" };
            std::string dir;

            while (std::getline(list, dir, ':'))
                if (!dir.empty())
                    dataDirs.emplace_back(dir);

            for (const auto &dataDir : dataDirs)
            {
                std::error_code ec;
                std::vector<fs::path> files;

                for (const auto &file : fs::directory_iterator(dataDir / "thumbnailers", ec))
                    if (file.path().extension() == ".thumbnailer")
                        files.push_back(file.path());

                std::sort(files.begin(), files.end());

                for (const auto &file : files)
                {
                    std::ifstream in { file };
                    std::string line, section, tryExec, exec, types;

                    while (std::getline(in, line))
                    {
                        if (!line.empty() && line.front() == '[')
                            section = line;
                        else if (section == "[Thumbnailer Entry]")
                        {
                            const auto eq { line.find('=') };

                            if (eq == std::string::npos)
                                continue;

                            const std::string key { line.substr(0, eq) }, value { line.substr(eq + 1) };

                            if (key == "TryExec") tryExec = value;
                            else if (key == "Exec") exec = value;
                            else if (key == "MimeType") types = value;
                        }
                    }

                    Thumbnailer t { SplitExec(exec) };

                    if (t.exec.empty() || !Executable(tryExec.empty() ? t.exec.front() : tryExec))
                        continue;

                    std::stringstream mimes { types };
                    std::string mime;

                    while (std::getline(mimes, mime, ';'))
                        if (!mime.empty())
                            map.try_emplace(mime, t);
                }
            }

            return map;
        }() };

        return registry;
    }

    /* ---------------------------------------- Jobs -------------------------------------------- */

    struct Job
    {
        pid_t pid { -1 };
        std::shared_ptr<CZEventSource> exit; // Its pidfd
        fs::path output, final;
        std::string uri;
        int64_t mtime { 0 };
        std::function<void(const fs::path &)> done;
    };

    std::unordered_map<pid_t, std::unique_ptr<Job>> s_jobs;
    UInt64 s_jobSerial { 0 };

    void Finished(pid_t pid) noexcept
    {
        auto it { s_jobs.find(pid) };

        if (it == s_jobs.end())
            return;

        auto job { std::move(it->second) };
        s_jobs.erase(it);

        int status { 0 };

        while (waitpid(job->pid, &status, 0) < 0 && errno == EINTR) {}

        fs::path result;
        const std::string png { WIFEXITED(status) && WEXITSTATUS(status) == 0 ? ReadFile(job->output) : std::string {} };
        std::error_code ec;
        fs::remove(job->output, ec);

        // Saved as the spec says (with the URI and the modification time it's valid for)
        if (const std::string tagged { png.empty() ? std::string {} :
                Tagged(png, { { "Thumb::URI", job->uri }, { "Thumb::MTime", std::to_string(job->mtime) } }) }; !tagged.empty())
        {
            const fs::path tmp { job->final.native() + ".cz-desk-" + std::to_string(getpid()) };

            {
                std::ofstream out { tmp, std::ios::binary };
                out.write(tagged.data(), std::streamsize(tagged.size()));
            }

            chmod(tmp.c_str(), 0600);
            fs::rename(tmp, job->final, ec);

            if (!ec)
                result = job->final;
            else
                fs::remove(tmp, ec);
        }

        if (result.empty())
            Log(CZDebug, CZLN, "No thumbnail for {}", job->uri);

        // Destroyed after the callback returns (this runs from its pidfd's source)
        auto exit { std::move(job->exit) };
        job->done(result);
    }
}

bool Thumbnails::CanMake(const std::string &mimeType) noexcept
{
    return Registry().contains(mimeType);
}

std::optional<fs::path> Thumbnails::Cached(const fs::path &path, int pixels) noexcept
{
    const fs::path cache { CacheDir() };
    const auto mtime { MTime(path) };

    if (cache.empty() || !mtime)
        return {};

    const std::string name { Md5Hex(FileUri(path)) + ".png" };

    // Its size, or a bigger one
    for (const auto &f : Flavors)
    {
        if (f.pixels < FlavorFor(pixels).pixels)
            continue;

        const fs::path thumb { cache / f.dir / name };
        std::error_code ec;

        if (!fs::is_regular_file(thumb, ec))
            continue;

        if (Text(ReadFile(thumb), "Thumb::MTime") == std::to_string(*mtime))
            return thumb;
    }

    return {};
}

bool Thumbnails::Make(const fs::path &path, const std::string &mimeType, int pixels, std::function<void(const fs::path &)> done) noexcept
{
    const auto &registry { Registry() };
    const auto it { registry.find(mimeType) };
    const fs::path cache { CacheDir() };
    const auto mtime { MTime(path) };

    if (it == registry.end() || cache.empty() || !mtime)
        return false;

    const Flavor &flavor { FlavorFor(pixels) };
    std::error_code ec;
    fs::create_directories(cache / flavor.dir, ec);
    chmod(cache.c_str(), 0700);

    auto job { std::make_unique<Job>() };
    job->uri = FileUri(path);
    job->mtime = *mtime;
    const std::string md5 { Md5Hex(job->uri) };
    job->final = cache / flavor.dir / (md5 + ".png");
    job->output = cache / flavor.dir / (md5 + ".cz-desk-" + std::to_string(getpid()) + "-" + std::to_string(++s_jobSerial) + ".png");
    job->done = std::move(done);

    // Exec, with its field codes
    std::vector<std::string> args;

    for (const auto &token : it->second.exec)
    {
        std::string arg;

        for (size_t i = 0; i < token.size(); i++)
        {
            if (token[i] != '%' || i + 1 == token.size())
            {
                arg.push_back(token[i]);
                continue;
            }

            switch (token[++i])
            {
            case 's': arg += std::to_string(flavor.pixels); break;
            case 'u': arg += job->uri; break;
            case 'i': arg += path.native(); break;
            case 'o': arg += job->output.native(); break;
            case '%': arg.push_back('%'); break;
            default: break;
            }
        }

        args.push_back(std::move(arg));
    }

    std::vector<char*> argv;

    for (auto &a : args)
        argv.push_back(a.data());

    argv.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);

    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK);
    sigset_t none;
    sigemptyset(&none);
    posix_spawnattr_setsigmask(&attr, &none);

    const int r { posix_spawnp(&job->pid, argv[0], &actions, &attr, argv.data(), environ) };
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);

    if (r != 0)
        return false;

    // Reaped once it exits, killed if it takes too long
    const pid_t pid { job->pid };
    const int pidfd { int(syscall(SYS_pidfd_open, pid, 0)) };

    if (pidfd >= 0)
        job->exit = CZEventSource::Make(pidfd, EPOLLIN, CZOwn::Own, [pid](int, UInt32, CZEventSource*) { Finished(pid); });

    if (!job->exit)
    {
        if (pidfd >= 0)
            close(pidfd);

        kill(pid, SIGKILL);
        waitpid(pid, nullptr, 0);
        return false;
    }

    CZTimer::OneShot(MaxSeconds * 1000, [pid](CZTimer*) {
        if (s_jobs.contains(pid))
            kill(pid, SIGKILL);
    });

    s_jobs.emplace(pid, std::move(job));
    return true;
}

int Thumbnails::Running() noexcept
{
    return int(s_jobs.size());
}

std::string Thumbnails::CacheName(const fs::path &path) noexcept
{
    return Md5Hex(FileUri(path));
}

bool Thumbnails::IsInstalled(const std::string &program) noexcept
{
    return Executable(program);
}
