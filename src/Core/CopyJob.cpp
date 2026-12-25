#include <Core/CopyJob.h>
#include <Core/Log.h>
#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace fs = std::filesystem;

// Copied at once: often enough to show the progress and to be cancelled
static constexpr size_t ChunkSize { 4 * 1024 * 1024 };

namespace
{

struct File
{
    int fd { -1 };
    ~File() { close(); }

    int close() noexcept
    {
        const int r { fd >= 0 ? ::close(fd) : 0 };
        fd = -1;
        return r;
    }
};

}

CopyJob::CopyJob(const std::vector<Item> &items, const fs::path &dir, const std::string &dirName, bool flush) noexcept :
    m_items(items), m_dir(dir), m_dirName(dirName), m_flush(flush)
{
    std::error_code ec;
    m_folders = m_items.size() == 1 && fs::is_directory(fs::symlink_status(m_items.front().first, ec));
}

static std::string Named(const std::vector<CopyJob::Item> &items) noexcept
{
    return items.size() == 1 ? "“" + items.front().first.filename().string() + "”" : std::to_string(items.size()) + " items";
}

std::string CopyJob::title() const noexcept
{
    return "Copying " + Named(m_items) + " to “" + m_dirName + "”";
}

std::string CopyJob::failureTitle() const noexcept
{
    return Named(m_items) + " couldn’t be copied to “" + m_dirName + "”";
}

std::vector<std::string> CopyJob::icons() const noexcept
{
    if (m_folders)
        return { "folder" };

    return { "text-x-generic", "application-octet-stream" };
}

bool CopyJob::run() noexcept
{
    /* How much it is */

    UInt64 total { 0 };

    for (const auto &item : m_items)
        if (!measure(item.first, total))
            return false;

    m_total = total;

    // To another disk: told before copying for a while. In the same one it may take none
    struct stat from {}, to {};
    struct statvfs disk {};

    if (stat(m_dir.c_str(), &to) != 0 || statvfs(m_dir.c_str(), &disk) != 0)
        return failErrno(m_dir, errno);

    if (lstat(m_items.front().first.c_str(), &from) == 0 && from.st_dev != to.st_dev && total > UInt64(disk.f_bavail) * disk.f_frsize)
        return fail("There isn’t enough free space in “" + m_dirName + "”.");

    for (const auto &[source, copyPath] : m_items)
    {
        const bool ok { copy(source, copyPath) };

        for (auto it = m_locked.rbegin(); ok && it != m_locked.rend(); it++)
            chmod(it->first.c_str(), it->second);

        m_locked.clear();

        if (!ok)
        {
            undo();
            return false;
        }

        m_created.clear();
    }

    Log(CZInfo, CZLN, "Copied {} item(s) to {}", m_items.size(), m_dir.string());
    return true;
}

void CopyJob::undo() noexcept
{
    // Only what it made: folders with something else in them stay
    for (auto it = m_created.rbegin(); it != m_created.rend(); it++)
        ::remove(it->c_str());

    m_created.clear();
}

bool CopyJob::measure(const fs::path &path, UInt64 &total) noexcept
{
    struct stat st {};

    if (m_cancelled)
        return false;

    if (lstat(path.c_str(), &st) != 0)
        return failErrno(path, errno);

    if (S_ISREG(st.st_mode))
        total += UInt64(st.st_size);

    if (!S_ISDIR(st.st_mode))
        return true;

    std::error_code ec;

    for (fs::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec))
        if (!measure(it->path(), total))
            return false;

    return ec ? failErrno(path, ec.value()) : true;
}

bool CopyJob::copy(const fs::path &from, const fs::path &to) noexcept
{
    struct stat st {}, existing {};

    if (m_cancelled)
        return false;

    if (lstat(from.c_str(), &st) != 0)
        return failErrno(from, errno);

    const bool exists { lstat(to.c_str(), &existing) == 0 };

    if (S_ISDIR(st.st_mode))
    {
        // Listed before making anything in it
        std::vector<fs::path> children;
        std::error_code ec;

        for (fs::directory_iterator it(from, ec), end; !ec && it != end; it.increment(ec))
            children.emplace_back(it->path());

        if (ec)
            return failErrno(from, ec.value());

        if (!exists)
        {
            if (mkdir(to.c_str(), (st.st_mode & 0777) | 0700) != 0)
                return failErrno(to, errno);

            m_created.emplace_back(to);

            if ((st.st_mode & 0700) != 0700 && lstat(to.c_str(), &existing) == 0)
                m_locked.emplace_back(to, existing.st_mode & st.st_mode & 0777);
        }
        else if (!S_ISDIR(existing.st_mode))
            children.clear(); // A file with its name: skipped

        for (const auto &child : children)
            if (!copy(child, to / child.filename()))
                return false;

        if (!exists)
        {
            const timespec times[2] { { 0, UTIME_OMIT }, st.st_mtim };
            utimensat(AT_FDCWD, to.c_str(), times, 0);
        }

        return true;
    }

    if (exists)
    {
        Log(CZInfo, CZLN, "Not copying {}: {} exists", from.string(), to.string());

        if (S_ISREG(st.st_mode))
            m_done += UInt64(st.st_size);

        return true;
    }

    if (S_ISLNK(st.st_mode))
    {
        std::error_code ec;
        const fs::path target { fs::read_symlink(from, ec) };

        if (ec || symlink(target.c_str(), to.c_str()) != 0)
            return failErrno(from, ec ? ec.value() : errno);

        m_created.emplace_back(to);
        return true;
    }

    return S_ISREG(st.st_mode) ? copyFile(from, to, UInt64(st.st_size)) : true; // Not devices, sockets…
}

bool CopyJob::copyFile(const fs::path &from, const fs::path &to, UInt64 size) noexcept
{
    File in { open(from.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC) };
    struct stat st {};

    if (in.fd < 0 || fstat(in.fd, &st) != 0)
        return failErrno(from, errno);

    File out { open(to.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, st.st_mode & 0777) };

    if (out.fd < 0)
        return failErrno(to, errno);

    m_created.emplace_back(to);
    const UInt64 before { m_done };

    // Sharing its contents, if they're in the same disk and it can
    if (ioctl(out.fd, FICLONE, in.fd) != 0 && !copyContents(in.fd, out.fd, from))
        return false;

    // As announced, even if it changed meanwhile
    m_done = before + size;

    const timespec times[2] { { 0, UTIME_OMIT }, st.st_mtim };
    futimens(out.fd, times);

    if (m_flush && fdatasync(out.fd) != 0)
        return failErrno(to, errno);

    return out.close() == 0 ? true : failErrno(to, errno);
}

bool CopyJob::copyContents(int in, int out, const fs::path &from) noexcept
{
    std::vector<char> buffer; // If the system can't do it by itself
    off_t offset { 0 };

    while (!m_cancelled)
    {
        ssize_t n { 0 };

        if (buffer.empty())
        {
            n = copy_file_range(in, nullptr, out, nullptr, ChunkSize, 0);

            // Not between these file systems. Nor for files that don't say their size (in /proc)
            if ((n < 0 && errno != EINTR && errno != ENOSPC && errno != EDQUOT && errno != EFBIG) || (n == 0 && offset == 0))
            {
                buffer.resize(ChunkSize);

                if (lseek(in, offset, SEEK_SET) < 0 || lseek(out, offset, SEEK_SET) < 0)
                    return failErrno(from, errno);

                continue;
            }
        }
        else if ((n = read(in, buffer.data(), buffer.size())) > 0)
            for (ssize_t written = 0; written < n;)
            {
                const ssize_t w { write(out, buffer.data() + written, size_t(n - written)) };

                if (w < 0 && errno != EINTR)
                    return failErrno(from, errno);

                written += std::max<ssize_t>(0, w);
            }

        if (n < 0)
        {
            if (errno == EINTR)
                continue;

            return failErrno(from, errno);
        }

        if (n == 0)
            return true;

        // Starts writing this one, and waits for the previous one
        if (m_flush)
        {
            sync_file_range(out, offset, n, SYNC_FILE_RANGE_WRITE);

            if (offset > 0)
                sync_file_range(out, std::max<off_t>(0, offset - off_t(ChunkSize)), off_t(ChunkSize),
                                SYNC_FILE_RANGE_WAIT_BEFORE | SYNC_FILE_RANGE_WRITE | SYNC_FILE_RANGE_WAIT_AFTER);
        }

        offset += n;
        m_done += UInt64(n);
    }

    return false;
}
