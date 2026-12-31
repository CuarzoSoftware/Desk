#include <Core/ItemDetails.h>
#include <Core/Desk.h>
#include <Core/Log.h>
#include <CZ/AK/AKPicture.h>
#include <CZ/Core/CZEventSource.h>
#include <CZ/Core/CZTime.h>
#include <CZ/Core/Utils/CZStringUtils.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/vfs.h>
#include <linux/magic.h>
#include <unistd.h>
#include <algorithm>

namespace fs = std::filesystem;

// Read again when asked for after this long
static constexpr UInt64 InfoAgeMs { 5000 }, SizeAgeMs { 30000 };

ItemDetails::ItemDetails() noexcept
{
    m_eventFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);

    if (m_eventFd < 0)
    {
        Log(CZError, CZLN, "eventfd failed: no item info nor folder sizes");
        return;
    }

    m_source = CZEventSource::Make(m_eventFd, EPOLLIN, CZOwn::Borrow, [this](int fd, UInt32, CZEventSource*){
        eventfd_t value;
        eventfd_read(fd, &value);
        deliver();
    });
}

ItemDetails::~ItemDetails() noexcept
{
    {
        std::lock_guard lock { m_mutex };
        m_quit = true;
    }

    for (Worker *worker : { &m_infoWorker, &m_sizeWorker })
    {
        worker->cancelled = true;
        worker->cv.notify_all();

        if (worker->thread.joinable())
            worker->thread.join();
    }

    m_source.reset();

    if (m_eventFd >= 0)
        close(m_eventFd);
}

std::string ItemDetails::info(const DeskEntry &entry) noexcept
{
    Kind kind;

    if (entry.kind == DeskEntry::Kind::Volume)
        kind = Kind::Volume;
    else if (!entry.launcher && entry.mimeType == "inode/directory")
        kind = Kind::Items;
    else if (!entry.launcher && Assets::HasThumbnail(entry.mimeType))
        kind = Kind::Picture;
    else
        return {};

    Known &known { m_infos[entry.path.string()] };

    // A picture only changes with its file
    const bool old { !known.known || known.modified != entry.modified ||
                     (kind != Kind::Picture && CZTime::Ms() - known.ms > InfoAgeMs) };

    if (old && !known.requested)
    {
        known.requested = true;
        request(m_infoWorker, { entry.path, kind, nullptr, entry.modified });
    }

    return known.text;
}

std::optional<UInt64> ItemDetails::folderSize(const fs::path &dir, const void *owner) noexcept
{
    Known &known { m_sizes[dir.string()] };

    if ((!known.known || CZTime::Ms() - known.ms > SizeAgeMs) && !known.requested)
    {
        known.requested = true;
        request(m_sizeWorker, { dir, Kind::Size, owner });
    }

    return known.known ? std::optional<UInt64>(known.bytes) : std::nullopt;
}

void ItemDetails::cancelSizes(const void *owner) noexcept
{
    std::lock_guard lock { m_mutex };

    std::erase_if(m_sizeWorker.pending, [&](const Request &r){
        if (r.owner != owner)
            return false;

        // Told as left (see deliver()): another window may want it
        m_finished.push_back(r);
        return true;
    });

    if (!m_finished.empty())
        eventfd_write(m_eventFd, 1);

    // The one being added up: left (see deliver())
    if (m_sizeWorker.owner == owner)
        m_sizeWorker.cancelled = true;
}

void ItemDetails::request(Worker &worker, Request &&request) noexcept
{
    if (m_eventFd < 0)
        return;

    {
        std::lock_guard lock { m_mutex };
        worker.pending.push_back(std::move(request));
    }

    // Started once needed (most never show these)
    if (!worker.thread.joinable())
        worker.thread = std::thread([this, &worker]{ run(worker); });

    worker.cv.notify_one();
}

void ItemDetails::run(Worker &worker) noexcept
{
    while (true)
    {
        Request request;

        {
            std::unique_lock lock { m_mutex };
            worker.owner = nullptr;
            worker.cv.wait(lock, [&]{ return m_quit || !worker.pending.empty(); });

            if (m_quit)
                return;

            request = std::move(worker.pending.front());
            worker.pending.pop_front();
            worker.owner = request.owner;
            worker.cancelled = false;
        }

        Read(request, worker.cancelled);

        {
            std::lock_guard lock { m_mutex };
            m_finished.push_back(std::move(request));
        }

        eventfd_write(m_eventFd, 1);
    }
}

// Files made up by the kernel (their sizes mean nothing: e.g. /proc/kcore)
static bool IsVirtual(const fs::path &path) noexcept
{
    struct statfs info {};
    return statfs(path.c_str(), &info) == 0 && (info.f_type == PROC_SUPER_MAGIC || info.f_type == SYSFS_MAGIC);
}

void ItemDetails::Read(Request &request, const std::atomic<bool> &cancelled) noexcept
{
    std::error_code ec;

    switch (request.kind)
    {
    case Kind::Items:
    {
        size_t count { 0 };

        // Those shown (not the hidden ones, see Desk::ScanFolder())
        for (fs::directory_iterator it { request.path, ec }, end; !ec && it != end && !cancelled; it.increment(ec))
        {
            const std::string name { it->path().filename().string() };
            count += !name.empty() && name.front() != '.' && name.back() != '~';
        }

        // Can't be read: nothing rather than a wrong number
        if (!ec)
            request.text = count == 0 ? "No items" : count == 1 ? "1 item" : std::to_string(count) + " items";

        break;
    }
    case Kind::Picture:
        if (const SkISize size { AKPicture::FileSize(request.path) }; !size.isEmpty())
            request.text = std::to_string(size.width()) + " × " + std::to_string(size.height());

        break;
    case Kind::Volume:
    {
        struct statvfs info {};

        if (statvfs(request.path.c_str(), &info) == 0 && info.f_blocks > 0)
            request.text = CZStringUtils::FormatBytes(UInt64(info.f_blocks) * info.f_frsize) + ", " +
                           CZStringUtils::FormatBytes(UInt64(info.f_bavail) * info.f_frsize) + " free";

        break;
    }
    case Kind::Size:
    {
        struct stat top {};

        if (stat(request.path.c_str(), &top) != 0 || IsVirtual(request.path))
            break;

        // Links aren't followed (they count as themselves), nor other disks mounted inside
        fs::recursive_directory_iterator it { request.path, fs::directory_options::skip_permission_denied, ec };
        const fs::recursive_directory_iterator end;

        while (!ec && it != end && !cancelled)
        {
            struct stat st {};

            if (lstat(it->path().c_str(), &st) == 0)
            {
                if (!S_ISDIR(st.st_mode))
                    request.bytes += UInt64(st.st_size);
                else if (st.st_dev != top.st_dev)
                    it.disable_recursion_pending();
            }

            it.increment(ec);
        }

        break;
    }
    }

    request.done = !cancelled;
}

void ItemDetails::deliver() noexcept
{
    std::deque<Request> finished;

    {
        std::lock_guard lock { m_mutex };
        finished.swap(m_finished);
    }

    for (const Request &request : finished)
    {
        const bool size { request.kind == Kind::Size };
        Known &known { (size ? m_sizes : m_infos)[request.path.string()] };
        known.requested = false;

        // Left: whoever still wants it asks again
        if (!request.done)
        {
            if (size)
                onSizeChanged.notify(request.path);

            continue;
        }

        const bool changed { !known.known || known.text != request.text || known.bytes != request.bytes };
        known.known = true;
        known.text = request.text;
        known.bytes = request.bytes;
        known.modified = request.modified;
        known.ms = CZTime::Ms();

        if (changed)
            (size ? onSizeChanged : onInfoChanged).notify(request.path);
    }
}
