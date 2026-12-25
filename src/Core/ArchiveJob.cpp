#include <Core/ArchiveJob.h>
#include <Core/Log.h>
#include <archive.h>
#include <archive_entry.h>
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <clocale>
#include <cstring>
#include <fcntl.h>
#include <iconv.h>
#include <optional>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_set>

namespace fs = std::filesystem;

static constexpr size_t BlockSize { 256 * 1024 };

/* ----------------------------------------- Helpers ----------------------------------------- */

namespace
{

struct ReadArchive
{
    archive *a { archive_read_new() };
    ~ReadArchive() { archive_read_free(a); }
};

// libarchive converts the names from and to the thread's locale: UTF-8, whatever the session's is
struct UTF8Locale
{
    locale_t locale { newlocale(LC_CTYPE_MASK, "C.UTF-8", locale_t(0)) }, previous { locale_t(0) };
    UTF8Locale() noexcept { if (locale) previous = uselocale(locale); }
    ~UTF8Locale() { if (locale) { uselocale(previous); freelocale(locale); } }
};

}

static bool IsUTF8(std::string_view s) noexcept
{
    for (size_t i = 0; i < s.size();)
    {
        const unsigned char c = s[i];
        const size_t n { c < 0x80 ? 1u : (c >= 0xC2 && c < 0xE0) ? 2u : (c >> 4) == 0xE ? 3u : (c >= 0xF0 && c < 0xF5) ? 4u : 0u };

        if (n == 0 || i + n > s.size())
            return false;

        for (size_t k = 1; k < n; k++)
            if (((unsigned char)s[i + k] & 0xC0) != 0x80)
                return false;

        i += n;
    }

    return true;
}

// Old ZIPs have their names in the DOS code page
static std::string FromCP437(const std::string &s) noexcept
{
    const iconv_t cd { iconv_open("UTF-8", "CP437") };

    if (cd == iconv_t(-1))
        return s;

    std::string out(s.size() * 4, '\0');
    char *in { const_cast<char*>(s.data()) }, *to { out.data() };
    size_t inLeft { s.size() }, outLeft { out.size() };
    const size_t r { iconv(cd, &in, &inLeft, &to, &outLeft) };
    iconv_close(cd);

    if (r == size_t(-1))
        return s;

    out.resize(out.size() - outLeft);
    return out;
}

// The name of an entry (or of a hard link's target) as a path inside the folder it's expanded to.
// None if it isn't safe: out of it (".."). Absolute ones are made relative
static std::optional<std::string> SafePath(const char *name) noexcept
{
    if (!name)
        return {};

    std::string path { name };

    if (!IsUTF8(path))
        path = FromCP437(path);

    std::string out;

    for (size_t start = 0; start <= path.size();)
    {
        const size_t end { std::min(path.find('/', start), path.size()) };
        const std::string part { path.substr(start, end - start) };
        start = end + 1;

        if (part.empty() || part == ".")
            continue;

        if (part == "..")
            return {};

        out += (out.empty() ? "" : "/") + part;
    }

    return out;
}

// "Photos.tar.gz": "Photos"
static std::string WithoutExtension(const std::string &name) noexcept
{
    const auto dot { name.find_last_of('.') };

    if (dot == std::string::npos || dot == 0)
        return name;

    std::string stem { name.substr(0, dot) };

    if (stem.size() > 4 && strcasecmp(stem.c_str() + stem.size() - 4, ".tar") == 0)
        stem.resize(stem.size() - 4);

    return stem;
}

// Folders in archives may be read only: they couldn't be moved nor emptied
static void DeleteTree(const fs::path &path) noexcept
{
    std::error_code ec;

    if (fs::is_directory(fs::symlink_status(path, ec)))
    {
        chmod(path.c_str(), 0700);
        std::vector<fs::path> children;

        for (const auto &child : fs::directory_iterator(path, ec))
            children.emplace_back(child.path());

        for (const auto &child : children)
            DeleteTree(child);
    }

    if (::remove(path.c_str()) != 0 && errno != ENOENT)
        Log(CZWarning, CZLN, "Can't delete {}: {}", path.string(), strerror(errno));
}

// Moves @p from to @p dir as "<name><extension>", or "<name> 2<extension>"… Empty: failed (errno)
static fs::path MoveAsNew(const fs::path &from, const fs::path &dir, const std::string &name, const std::string &extension) noexcept
{
    struct stat st {};
    const bool locked { lstat(from.c_str(), &st) == 0 && S_ISDIR(st.st_mode) && !(st.st_mode & S_IWUSR) };

    if (locked)
        chmod(from.c_str(), (st.st_mode & 07777) | S_IWUSR);

    fs::path to;

    for (int n = 1; ; n++)
    {
        to = dir / (name + (n == 1 ? "" : " " + std::to_string(n)) + extension);
        int r { renameat2(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE) };

        // Not in every file system
        if (r != 0 && (errno == EINVAL || errno == ENOSYS || errno == EOPNOTSUPP))
        {
            struct stat existing {};

            if (lstat(to.c_str(), &existing) == 0)
                continue;

            r = rename(from.c_str(), to.c_str());
        }

        if (r == 0)
            break;

        if (errno != EEXIST)
        {
            const int error { errno };

            if (locked)
                chmod(from.c_str(), st.st_mode & 07777);

            errno = error;
            return {};
        }
    }

    if (locked)
        chmod(to.c_str(), st.st_mode & 07777);

    return to;
}

/* ---------------------------------------- Leftovers ---------------------------------------- */

static constexpr const char *ExpandPrefix { ".expanding-" };
static constexpr const char *CompressPrefix { ".compressing-" };

static fs::path LinksDir() noexcept
{
    if (const char *state { getenv("XDG_STATE_HOME") }; state && state[0] == '/')
        return fs::path(state) / "cz-desk/archives";

    const char *home { getenv("HOME") };
    return home && home[0] == '/' ? fs::path(home) / ".local/state/cz-desk/archives" : fs::path();
}

namespace
{

// The link to a job's temporary files, while they exist
struct TemporaryLink
{
    fs::path link;

    TemporaryLink(const fs::path &file) noexcept
    {
        std::error_code ec;
        const fs::path dir { LinksDir() };

        if (dir.empty())
            return;

        fs::create_directories(dir, ec);
        link = dir / file.filename();
        fs::create_symlink(fs::absolute(file, ec), link, ec);
    }

    ~TemporaryLink()
    {
        std::error_code ec;

        if (!link.empty())
            fs::remove(link, ec);
    }
};

}

void ArchiveJob::DeleteLeftovers() noexcept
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

            // Only what a job makes
            if (ec || !file.is_absolute() || (!name.starts_with(ExpandPrefix) && !name.starts_with(CompressPrefix)))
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

/* ------------------------------------------- Job ------------------------------------------- */

std::unique_ptr<ArchiveJob> ArchiveJob::Expand(const fs::path &file, const fs::path &dir) noexcept
{
    std::unique_ptr<ArchiveJob> job { new ArchiveJob(Kind::Expand) };
    job->m_file = file;
    job->m_dir = dir;
    job->m_name = file.filename().string();
    job->m_baseName = WithoutExtension(job->m_name);
    return job;
}

std::unique_ptr<ArchiveJob> ArchiveJob::Compress(const std::vector<fs::path> &files, const fs::path &dir, const std::string &name,
                                                 ArchiveFormat format, ArchiveLevel level) noexcept
{
    std::unique_ptr<ArchiveJob> job { new ArchiveJob(Kind::Compress) };
    job->m_files = files;
    job->m_dir = dir;
    job->m_baseName = name;
    job->m_format = format;
    job->m_level = level;

    for (const auto &info : ArchiveFormats)
        if (info.format == format)
            job->m_name = name + info.extension;

    return job;
}

std::string ArchiveJob::title() const noexcept
{
    return std::string(m_kind == Kind::Expand ? "Expanding" : "Compressing") + " “" + m_name + "”";
}

std::string ArchiveJob::failureTitle() const noexcept
{
    return "“" + m_name + "” couldn’t be " + (m_kind == Kind::Expand ? "expanded" : "created");
}

std::string ArchiveJob::passwordTitle() const noexcept
{
    return "Enter the password for “" + m_name + "”";
}

void ArchiveJob::wake() noexcept
{
    // Not between the thread seeing it isn't cancelled and waiting
    { std::lock_guard lock { m_passwordMutex }; }
    m_passwordCondition.notify_all();
}

bool ArchiveJob::fail(archive *a) noexcept
{
    const int error { archive_errno(a) };

    if (error == ENOSPC || error == EDQUOT)
        return fail("There isn’t enough free space.");

    if (error == EACCES || error == EPERM || error == EROFS)
        return fail("You don’t have permission to do it.");

    const char *text { archive_error_string(a) };

    if (!text || !text[0])
        return fail("The archive is damaged.");

    // "/home/…/.expanding-xxxxxx/content/Photos/…": the path in the archive
    std::string message { text };

    for (size_t start; !m_content.empty() && (start = message.find(m_content + "/")) != std::string::npos;)
        message.erase(start, m_content.size() + 1);

    if (message.front() >= 'a' && message.front() <= 'z')
        message.front() = char(message.front() - 'a' + 'A');

    return fail(message + ".");
}

bool ArchiveJob::run() noexcept
{
    UTF8Locale locale;
    const bool ok { m_kind == Kind::Expand ? expand() : compress() };

    if (ok)
        Log(CZInfo, CZLN, "{} {} as {}", m_kind == Kind::Expand ? "Expanded" : "Compressed", m_name, m_result.string());

    return ok;
}

/* ---------------------------------------- Passwords ---------------------------------------- */

const char *ArchiveJob::AskPassword(archive *, void *data) noexcept
{
    auto &job { *static_cast<ArchiveJob*>(data) };
    std::unique_lock lock { job.m_passwordMutex };
    job.m_waitsPassword = true;
    job.m_passwordsAsked++; // Asked again: it was wrong
    job.m_passwordCondition.wait(lock, [&job]{ return !job.m_waitsPassword || job.m_cancelled; });
    job.m_waitsPassword = false;
    return job.m_cancelled ? nullptr : job.m_password.c_str();
}

bool ArchiveJob::wantsPassword(bool &wrong) noexcept
{
    std::lock_guard lock { m_passwordMutex };
    wrong = m_passwordsAsked > 1;
    return m_waitsPassword && !m_cancelled;
}

void ArchiveJob::setPassword(const std::string &password) noexcept
{
    {
        std::lock_guard lock { m_passwordMutex };
        m_password = password;
        m_waitsPassword = false;
    }

    m_passwordCondition.notify_all();
}

/* ----------------------------------------- Expand ----------------------------------------- */

bool ArchiveJob::expand() noexcept
{
    // Real: libarchive refuses to write through symbolic links, which may be in the archive
    std::error_code ec;
    const fs::path dir { fs::canonical(m_dir, ec) };

    if (ec)
        return fail("The folder doesn’t exist.");

    std::string temp { (dir / (std::string(ExpandPrefix) + "XXXXXX")).string() };

    if (!mkdtemp(temp.data()))
        return fail(errno == ENOSPC ? "There isn’t enough free space." : "You don’t have permission to write in the folder.");

    const TemporaryLink link { temp };

    // With the permissions any new folder gets (unlike the temporary one)
    const fs::path content { fs::path(temp) / "content" };
    m_content = content.string();
    bool raw { false };
    bool ok { mkdir(content.c_str(), 0777) == 0 && expandTo(content, raw) };

    if (ok && !m_cancelled)
    {
        std::vector<fs::path> items;

        for (const auto &item : fs::directory_iterator(content, ec))
            items.emplace_back(item.path());

        if (items.empty())
            ok = fail("The archive is empty.");
        else
        {
            // Only one: as it is. A compressed file ("notes.txt.gz") doesn't say its name
            const bool single { items.size() == 1 };
            const std::string name { single && !raw ? items.front().filename().string() : m_baseName };
            const size_t dot { single && !fs::is_directory(fs::symlink_status(items.front(), ec)) ? name.find_last_of('.') : std::string::npos };
            const size_t stem { dot == std::string::npos || dot == 0 ? name.size() : dot };
            m_result = MoveAsNew(single ? items.front() : content, dir, name.substr(0, stem), name.substr(stem));

            if (m_result.empty())
                ok = fail(std::string(strerror(errno)) + ".");
        }
    }

    DeleteTree(temp);
    return ok && !m_result.empty();
}

bool ArchiveJob::expandTo(const fs::path &dir, bool &raw) noexcept
{
    ReadArchive in;
    archive *a { in.a };

    // Not all of them: mtree ones (plain text) can bring in any file of the disk, and some filters
    // run other programs
    archive_read_support_format_zip(a);
    archive_read_support_format_tar(a);
    archive_read_support_format_7zip(a);
    archive_read_support_format_rar(a);
    archive_read_support_format_rar5(a);
    archive_read_support_format_cab(a);
    archive_read_support_format_lha(a);
    archive_read_support_format_cpio(a);
    archive_read_support_format_ar(a);
    archive_read_support_format_xar(a);
    archive_read_support_format_empty(a);
    archive_read_support_format_raw(a); // A compressed file which isn't an archive
    archive_read_support_filter_gzip(a);
    archive_read_support_filter_bzip2(a);
    archive_read_support_filter_xz(a);
    archive_read_support_filter_lzma(a);
    archive_read_support_filter_lzip(a);
    archive_read_support_filter_zstd(a);
    archive_read_support_filter_lz4(a);
    archive_read_support_filter_compress(a);
    archive_read_set_passphrase_callback(a, this, &ArchiveJob::AskPassword);

    if (archive_read_open_filename(a, m_file.c_str(), BlockSize) != ARCHIVE_OK)
        return fail(a);

    std::error_code ec;

    if (const auto size { fs::file_size(m_file, ec) }; !ec)
        m_total = size;

    struct WriteDisk
    {
        archive *a { archive_write_disk_new() };
        ~WriteDisk() { archive_write_free(a); } // Sets the folders' dates and permissions
    } out;

    archive_write_disk_set_options(out.a, ARCHIVE_EXTRACT_TIME | ARCHIVE_EXTRACT_SECURE_SYMLINKS | ARCHIVE_EXTRACT_SECURE_NODOTDOT);
    bool first { true };

    while (!m_cancelled)
    {
        archive_entry *entry { nullptr };
        const int r { archive_read_next_header(a, &entry) };

        if (r == ARCHIVE_EOF)
            break;

        if (r == ARCHIVE_RETRY)
            continue;

        if (r < ARCHIVE_WARN)
            return fail(a);

        if (first)
        {
            first = false;
            raw = archive_format(a) == ARCHIVE_FORMAT_RAW;

            // Anything is "raw"
            if (raw && archive_filter_code(a, 0) == ARCHIVE_FILTER_NONE)
                return fail("It isn’t an archive, or its format isn’t supported.");
        }

        const auto path { SafePath(archive_entry_pathname(entry)) };

        if (!path)
            return fail("The archive isn’t safe: it has files that go out of the folder.");

        // The archive's root ("./"), and what macOS adds (resource forks)
        if (path->empty() || *path == "__MACOSX" || path->starts_with("__MACOSX/"))
            continue;

        if (archive_entry_hardlink(entry))
        {
            const auto target { SafePath(archive_entry_hardlink(entry)) };

            if (!target || target->empty())
                return fail("The archive isn’t safe: it has files that go out of the folder.");

            archive_entry_copy_hardlink(entry, (dir / *target).c_str());
        }
        else if (const auto type { archive_entry_filetype(entry) }; type != AE_IFREG && type != AE_IFDIR && type != AE_IFLNK)
            continue; // Devices, pipes…

        archive_entry_copy_pathname(entry, (dir / *path).c_str());

        if (archive_write_header(out.a, entry) < ARCHIVE_WARN)
            return fail(out.a);

        const void *block { nullptr };
        size_t size { 0 };
        la_int64_t offset { 0 };

        while (!m_cancelled)
        {
            const int d { archive_read_data_block(a, &block, &size, &offset) };

            if (d == ARCHIVE_EOF)
                break;

            // Warnings too: a wrong checksum
            if (d != ARCHIVE_OK)
                return m_cancelled ? false : fail(a);

            if (archive_write_data_block(out.a, block, size, offset) < ARCHIVE_WARN)
                return fail(out.a);

            m_done = UInt64(std::max<la_int64_t>(0, archive_filter_bytes(a, -1)));
        }

        if (!m_cancelled && archive_write_finish_entry(out.a) < ARCHIVE_WARN)
            return fail(out.a);
    }

    return !m_cancelled;
}

/* ---------------------------------------- Compress ---------------------------------------- */

Int64 ArchiveJob::Write(archive *a, void *data, const void *buffer, size_t size) noexcept
{
    auto &job { *static_cast<ArchiveJob*>(data) };

    if (job.m_cancelled)
    {
        archive_set_error(a, ECANCELED, "Cancelled");
        return -1;
    }

    ssize_t n;

    do n = write(job.m_fd, buffer, size);
    while (n < 0 && errno == EINTR);

    if (n < 0)
        archive_set_error(a, errno, "%s", strerror(errno));

    return n;
}

bool ArchiveJob::compress() noexcept
{
    /* What to compress, and how much it is */

    std::vector<std::pair<fs::path, std::string>> files; // And their names in the archive
    std::unordered_set<std::string> names;
    UInt64 total { 0 };

    const auto add = [&](const auto &self, const fs::path &path, const std::string &name) -> bool {
        struct stat st {};

        if (m_cancelled)
            return false;

        if (lstat(path.c_str(), &st) != 0)
            return fail("“" + path.filename().string() + "” can’t be read: " + strerror(errno) + ".");

        if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode) && !S_ISLNK(st.st_mode))
            return true; // Devices, sockets…

        files.emplace_back(path, name);

        if (S_ISREG(st.st_mode))
            total += UInt64(st.st_size);

        if (!S_ISDIR(st.st_mode))
            return true;

        std::error_code ec;
        std::vector<fs::path> children;

        for (fs::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec))
            children.emplace_back(it->path());

        if (ec)
            return fail("“" + path.filename().string() + "” can’t be read: " + ec.message() + ".");

        std::sort(children.begin(), children.end());

        for (const auto &child : children)
            if (!self(self, child, name + "/" + child.filename().string()))
                return false;

        return true;
    };

    std::unordered_set<std::string> selected;

    for (const auto &file : m_files)
        selected.insert(file.string());

    for (const auto &file : m_files)
    {
        // Already in another one (e.g. both found by a search)
        bool inside { false };

        for (fs::path parent { file.parent_path() }; !inside && parent.has_relative_path(); parent = parent.parent_path())
            inside = selected.contains(parent.string());

        if (inside)
            continue;

        // Files of several folders may have the same name
        const std::string stem { file.stem().string() }, extension { file.extension().string() };
        std::string name { file.filename().string() };

        for (int n = 2; !names.insert(name).second; n++)
            name = stem + " " + std::to_string(n) + extension;

        if (!add(add, file, name))
            return false;
    }

    if (files.empty())
        return fail("There’s nothing to compress.");

    m_total = total;

    /* Written next to where it goes */

    std::string temp { (m_dir / (std::string(CompressPrefix) + "XXXXXX")).string() };
    m_fd = mkostemp(temp.data(), O_CLOEXEC);

    if (m_fd < 0)
        return fail(errno == ENOSPC ? "There isn’t enough free space." : "You don’t have permission to write in the folder.");

    const TemporaryLink link { temp };
    bool ok { compressTo(m_fd, files) };

    if (close(m_fd) != 0 && ok)
        ok = fail(std::string(strerror(errno)) + ".");

    m_fd = -1;

    if (ok && !m_cancelled)
    {
        // The permissions any new file gets (mkostemp()'s is private): as if it was made by open()
        const fs::path probe { temp + "-" };

        if (const int fd { open(probe.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0666) }; fd >= 0)
        {
            struct stat st {};

            if (fstat(fd, &st) == 0)
                chmod(temp.c_str(), st.st_mode & 0777);

            close(fd);
            unlink(probe.c_str());
        }

        m_result = MoveAsNew(temp, m_dir, m_baseName, m_name.substr(m_baseName.size()));

        if (m_result.empty())
            ok = fail(std::string(strerror(errno)) + ".");
    }

    if (m_result.empty())
        unlink(temp.c_str());

    return ok && !m_result.empty();
}

bool ArchiveJob::compressTo(int fd, const std::vector<std::pair<fs::path, std::string>> &files) noexcept
{
    struct WriteArchive
    {
        archive *a { archive_write_new() };
        bool complete { false };

        ~WriteArchive()
        {
            // Else what's left is compressed first
            if (!complete)
                archive_write_fail(a);

            archive_write_free(a);
        }
    } out;

    archive *a { out.a };

    // Of 9 levels, but Zstandard's 19
    const char *level { m_level == ArchiveLevel::Fastest ? "1" : m_level == ArchiveLevel::Normal ? "6" : "9" };

    // XZ and Zstandard could use several threads, but then they take all the files first (as if they
    // were done) and can't be cancelled for a while

    switch (m_format)
    {
    case ArchiveFormat::Zip:
        archive_write_set_format_zip(a);
        archive_write_set_format_option(a, "zip", "compression", "deflate");
        archive_write_set_format_option(a, "zip", "compression-level", level);
        archive_write_set_format_option(a, "zip", "hdrcharset", "UTF-8");
        break;
    case ArchiveFormat::SevenZip:
        archive_write_set_format_7zip(a);
        archive_write_set_format_option(a, "7zip", "compression", "lzma2");
        archive_write_set_format_option(a, "7zip", "compression-level", level);
        break;
    case ArchiveFormat::TarGzip:
        archive_write_set_format_pax_restricted(a);
        archive_write_add_filter_gzip(a);
        archive_write_set_filter_option(a, "gzip", "compression-level", level);
        break;
    case ArchiveFormat::TarXz:
        archive_write_set_format_pax_restricted(a);
        archive_write_add_filter_xz(a);
        archive_write_set_filter_option(a, "xz", "compression-level", level);
        break;
    case ArchiveFormat::TarZstd:
        archive_write_set_format_pax_restricted(a);
        archive_write_add_filter_zstd(a);
        archive_write_set_filter_option(a, "zstd", "compression-level",
            m_level == ArchiveLevel::Fastest ? "1" : m_level == ArchiveLevel::Normal ? "3" : "19");
        break;
    case ArchiveFormat::TarBzip2:
        archive_write_set_format_pax_restricted(a);
        archive_write_add_filter_bzip2(a);
        archive_write_set_filter_option(a, "bzip2", "compression-level", level);
        break;
    }

    archive_write_set_bytes_in_last_block(a, 1); // Not padded

    if (archive_write_open2(a, this, nullptr, &ArchiveJob::Write, nullptr, nullptr) != ARCHIVE_OK)
        return fail(a);

    std::vector<char> buffer(BlockSize);
    UInt64 done { 0 };
    struct stat own {};
    fstat(fd, &own);

    for (const auto &[path, name] : files)
    {
        if (m_cancelled)
            return false;

        struct stat st {};

        // Deleted meanwhile
        if (lstat(path.c_str(), &st) != 0)
            continue;

        struct File
        {
            int fd { -1 };
            ~File() { if (fd >= 0) close(fd); }
        } file;

        if (S_ISREG(st.st_mode))
        {
            file.fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);

            if (file.fd < 0 || fstat(file.fd, &st) != 0)
                return fail("“" + path.filename().string() + "” can’t be read: " + strerror(errno) + ".");

            // The archive itself, being written in one of the folders
            if (st.st_dev == own.st_dev && st.st_ino == own.st_ino)
                continue;
        }

        struct Entry
        {
            archive_entry *e { archive_entry_new() };
            ~Entry() { archive_entry_free(e); }
        } entry;

        archive_entry_copy_pathname(entry.e, name.c_str());
        archive_entry_set_filetype(entry.e, st.st_mode & S_IFMT);
        archive_entry_set_perm(entry.e, st.st_mode & 0777);
        archive_entry_set_mtime(entry.e, st.st_mtim.tv_sec, st.st_mtim.tv_nsec);
        archive_entry_set_size(entry.e, S_ISREG(st.st_mode) ? st.st_size : 0);

        if (S_ISLNK(st.st_mode))
        {
            std::error_code ec;
            archive_entry_copy_symlink(entry.e, fs::read_symlink(path, ec).c_str());
        }

        if (archive_write_header(a, entry.e) < ARCHIVE_WARN)
            return m_cancelled ? false : fail(a);

        if (!S_ISREG(st.st_mode))
            continue;

        // As many bytes as announced, even if it changes meanwhile (e.g. a log)
        for (UInt64 left { UInt64(st.st_size) }; left > 0;)
        {
            if (m_cancelled)
                return false;

            const size_t wanted { size_t(std::min<UInt64>(left, buffer.size())) };
            ssize_t n { read(file.fd, buffer.data(), wanted) };

            if (n < 0 && errno == EINTR)
                continue;

            if (n < 0)
                return fail("“" + path.filename().string() + "” can’t be read: " + strerror(errno) + ".");

            if (n == 0)
            {
                std::memset(buffer.data(), 0, wanted);
                n = ssize_t(wanted);
            }

            if (archive_write_data(a, buffer.data(), size_t(n)) < 0)
                return m_cancelled ? false : fail(a);

            left -= UInt64(n);
            done += UInt64(n);
            m_done = done;
        }
    }

    if (archive_write_close(a) != ARCHIVE_OK)
        return m_cancelled ? false : fail(a);

    out.complete = true;
    return !m_cancelled;
}
