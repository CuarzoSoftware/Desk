#include <Core/PromisedFiles.h>
#include <Core/Log.h>
#include <Core/TemporaryFiles.h>
#include <CZ/Core/CZEventSource.h>
#include <CZ/Core/CZTimer.h>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <string_view>
#include <sys/epoll.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace CZ;
namespace fs = std::filesystem;

/// The other app may be downloading it, but not sending anything for this long means it won't.
static constexpr UInt32 TimeoutMs { 120000 };

/// Read at once before letting Desk draw.
static constexpr size_t MaxChunk { 4 * 1024 * 1024 };

/// Enough to know what it is (an SVG may start with comments).
static constexpr size_t HeadSize { 1024 };

static constexpr std::string_view NamedPrefix { "application/octet-stream" };

static bool StartsWithNoCase(const std::string &text, std::string_view prefix) noexcept
{
    return text.size() >= prefix.size() && std::equal(prefix.begin(), prefix.end(), text.begin(), [](char a, char b){ return a == std::tolower(static_cast<unsigned char>(b)); });
}

std::string PromisedFiles::NamedType(const std::vector<std::string> &mimeTypes) noexcept
{
    for (const auto &type : mimeTypes)
        if (StartsWithNoCase(type, NamedPrefix) && type.find("name=") != std::string::npos)
            return type;

    return {};
}

std::string PromisedFiles::PictureType(const std::vector<std::string> &mimeTypes) noexcept
{
    // The ones that keep the original first
    for (const char *type : { "image/svg+xml", "image/png", "image/webp", "image/avif", "image/gif", "image/jpeg", "image/tiff", "image/bmp" })
        if (std::find(mimeTypes.begin(), mimeTypes.end(), type) != mimeTypes.end())
            return type;

    return {};
}

/// Of application/octet-stream;name="a \"file\".png": the other app chooses it, so it's only a visible name.
static std::string NameOf(const std::string &type) noexcept
{
    const size_t at { type.find("name=") };
    std::string name;

    if (at != std::string::npos)
    {
        size_t i { at + 5 };
        const bool quoted { i < type.size() && type[i] == '"' };

        for (i += quoted; i < type.size() && type[i] != (quoted ? '"' : ';'); i++)
        {
            if (quoted && type[i] == '\\' && i + 1 < type.size())
                i++;

            name += type[i];
        }
    }

    std::replace(name.begin(), name.end(), '/', '_');
    std::erase_if(name, [](char c){ return static_cast<unsigned char>(c) < 0x20 || c == 0x7F; });
    name.erase(0, name.find_first_not_of(". "));

    // With room for a number, in bytes and without cutting a character
    if (name.size() > 200)
    {
        const std::string extension { fs::path(name).extension().string() };
        size_t end { extension.size() < 20 ? 200 - extension.size() : 200 };

        while (end > 0 && (static_cast<unsigned char>(name[end]) & 0xC0) == 0x80)
            end--;

        name = name.substr(0, end) + (extension.size() < 20 ? extension : "");
    }

    return name.empty() ? "image" : name;
}

/// The extensions of a picture, the usual one first. Empty: it isn't one I know.
static std::vector<std::string> ExtensionsOf(const std::string &head) noexcept
{
    const auto at { [&](size_t offset, std::string_view bytes){ return head.size() >= offset + bytes.size() && head.compare(offset, bytes.size(), bytes) == 0; } };

    if (at(0, "\x89PNG\r\n\x1a\n"))
        return { ".png", ".apng" };
    if (at(0, "\xFF\xD8\xFF"))
        return { ".jpg", ".jpeg", ".jpe", ".jfif" };
    if (at(0, "GIF8"))
        return { ".gif" };
    if (at(0, "RIFF") && at(8, "WEBP"))
        return { ".webp" };
    if (at(4, "ftypavif") || at(4, "ftypavis"))
        return { ".avif" };
    if (at(4, "ftypheic") || at(4, "ftypheix") || at(4, "ftypmif1"))
        return { ".heic", ".heif", ".avif" };
    if (at(0, std::string_view("\0\0\1\0", 4)))
        return { ".ico" };
    if (at(0, std::string_view("II*\0", 4)) || at(0, std::string_view("MM\0*", 4)))
        return { ".tiff", ".tif" };
    if (at(0, "BM") && head.size() > 14)
        return { ".bmp", ".dib" };
    if (at(0, "\xFF\x0A") || at(4, "JXL "))
        return { ".jxl" };

    // Text: a page that mentions one isn't one
    const size_t first { head.find_first_not_of(at(0, "\xEF\xBB\xBF") ? "\xEF\xBB\xBF \t\r\n" : " \t\r\n") };

    if (first != std::string::npos && (at(first, "<svg") || ((at(first, "<?xml") || at(first, "<!--") || at(first, "<!DOCTYPE svg")) && head.find("<svg") != std::string::npos)))
        return { ".svg", ".svgz" };

    return {};
}

static std::string WithExtension(std::string name, const std::string &head) noexcept
{
    const auto extensions { ExtensionsOf(head) };

    if (extensions.empty())
        return name;

    std::string extension { fs::path(name).extension().string() };
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c){ return std::tolower(c); });

    if (std::find(extensions.begin(), extensions.end(), extension) != extensions.end())
        return name;

    // Another picture's (sites often send other formats than the address says), or a page's: replaced. Else it's
    // part of the name ("v1.5")
    for (const char *wrong : { ".png", ".jpg", ".jpeg", ".gif", ".webp", ".avif", ".svg", ".bmp", ".tif", ".tiff", ".ico", ".heic", ".jxl", ".php", ".html", ".aspx", ".bin" })
        if (extension == wrong)
        {
            name.resize(name.size() - extension.size());
            break;
        }

    return name + extensions.front();
}

namespace
{
    struct Receiver
    {
        Receiver(const fs::path &dir) noexcept : dir(dir), temporary(TemporaryFiles::NewPath(dir, TemporaryFiles::CopyPrefix)), link(temporary) {}

        ~Receiver() noexcept
        {
            source.reset();

            if (file >= 0)
            {
                close(file);
                unlink(temporary.c_str()); // Not renamed
            }
        }

        fs::path dir, temporary;
        TemporaryFiles::Link link;
        std::string name, head;
        std::function<void(const std::string&)> done;
        std::shared_ptr<void> drop;
        std::shared_ptr<CZEventSource> source;
        CZTimer timeout;
        size_t size { 0 };
        int file { -1 };
    };
}

static std::vector<std::unique_ptr<Receiver>> s_receivers;

/// Later: it's called from its own callbacks.
static void Remove(Receiver *receiver) noexcept
{
    receiver->source.reset();
    receiver->drop.reset();
    receiver->timeout.stop();
    CZTimer::OneShot(0, [receiver](CZTimer*){
        std::erase_if(s_receivers, [receiver](const auto &r){ return r.get() == receiver; });
    });
}

static void Finish(Receiver *r) noexcept
{
    if (r->size == 0)
    {
        Log(CZWarning, CZLN, "The other app didn't give the contents of {}", r->name);
        return Remove(r);
    }

    const std::string name { WithExtension(r->name, r->head) };
    const std::string stem { fs::path(name).stem().string() }, extension { fs::path(name).extension().string() };

    for (int n = 1; n < 10000; n++)
    {
        const std::string free { n == 1 ? name : stem + " " + std::to_string(n) + extension };

        if (renameat2(AT_FDCWD, r->temporary.c_str(), AT_FDCWD, (r->dir / free).c_str(), RENAME_NOREPLACE) == 0)
        {
            close(r->file);
            r->file = -1;

            if (r->done)
                r->done(free);

            return Remove(r);
        }

        // Some file systems don't know RENAME_NOREPLACE
        if (struct stat st; errno == EINVAL && lstat((r->dir / free).c_str(), &st) != 0 && rename(r->temporary.c_str(), (r->dir / free).c_str()) == 0)
        {
            close(r->file);
            r->file = -1;

            if (r->done)
                r->done(free);

            return Remove(r);
        }

        if (errno != EEXIST && errno != EINVAL && errno != ENOENT)
            break;
    }

    Log(CZError, CZLN, "Failed to save {}: {}", name, strerror(errno));
    Remove(r);
}

/// @return false if it can't go on.
static bool Write(Receiver *r, const char *data, size_t size) noexcept
{
    if (r->head.size() < HeadSize)
        r->head.append(data, std::min(size, HeadSize - r->head.size()));

    r->size += size;

    while (size > 0)
    {
        const ssize_t n { write(r->file, data, size) };

        if (n < 0 && errno == EINTR)
            continue;

        if (n <= 0)
        {
            Log(CZError, CZLN, "Failed to write {}: {}", r->name, strerror(errno));
            return false;
        }

        data += n;
        size -= size_t(n);
    }

    return true;
}

void PromisedFiles::Receive(int fd, const std::string &type, const fs::path &dir, std::shared_ptr<void> drop,
                            std::function<void(const std::string&)> done) noexcept
{
    if (fd < 0)
        return;

    auto receiver { std::make_unique<Receiver>(dir) };
    Receiver *r { receiver.get() };
    r->name = NameOf(type);
    r->drop = std::move(drop);
    r->done = std::move(done);
    r->file = open(r->temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);

    if (r->file < 0)
    {
        Log(CZError, CZLN, "Failed to save {} in {}: {}", r->name, dir.string(), strerror(errno));
        close(fd);
        return;
    }

    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    r->timeout.setCallback([r](CZTimer*){
        Log(CZWarning, CZLN, "Gave up waiting for the contents of {}", r->name);
        Remove(r);
    });
    r->timeout.start(TimeoutMs);
    r->source = CZEventSource::Make(fd, EPOLLIN, CZOwn::Own, [r](int fd, UInt32, CZEventSource*){
        static char buffer[65536];

        for (size_t total = 0; total < MaxChunk;)
        {
            const ssize_t n { read(fd, buffer, sizeof(buffer)) };

            if (n > 0)
            {
                if (!Write(r, buffer, size_t(n)))
                    return Remove(r);

                total += size_t(n);
            }
            else if (n == 0)
                return Finish(r);
            else if (errno == EAGAIN)
                break;
            else if (errno != EINTR)
                return Remove(r);
        }

        r->timeout.start(TimeoutMs);
    });

    if (r->source)
        s_receivers.emplace_back(std::move(receiver));
}
