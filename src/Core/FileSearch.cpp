#include <Core/FileSearch.h>
#include <Core/Desk.h>
#include <Core/Log.h>
#include <CZ/Core/CZEventSource.h>
#include <CZ/Core/CZTime.h>
#include <CZ/XDG/XDGKit.h>
#include <sys/eventfd.h>
#include <unistd.h>
#include <algorithm>
#include <deque>

namespace fs = std::filesystem;

static std::string Lowercase(std::string text) noexcept
{
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c){ return std::tolower(c); });
    return text;
}

/* XDGKits aren't shared between threads, and making one loads its databases: those of the
 * searches that finished are kept for the next ones. */
static std::mutex KitsMutex;
static std::vector<std::shared_ptr<XDGKit>> Kits;

static std::shared_ptr<XDGKit> TakeKit() noexcept
{
    {
        std::lock_guard lock { KitsMutex };

        if (!Kits.empty())
        {
            auto kit { std::move(Kits.back()) };
            Kits.pop_back();
            return kit;
        }
    }

    return XDGKit::Make();
}

static void ReturnKit(std::shared_ptr<XDGKit> &&kit) noexcept
{
    if (!kit)
        return;

    std::lock_guard lock { KitsMutex };

    if (Kits.size() < 4)
        Kits.emplace_back(std::move(kit));
}

FileSearch::FileSearch(const fs::path &dir, const std::string &query, bool hidden, Callback callback) noexcept :
    m_dir(dir),
    m_query(query),
    m_lowerQuery(Lowercase(query)),
    m_hidden(hidden),
    m_callback(std::move(callback))
{
    m_eventFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);

    if (m_eventFd < 0)
    {
        Log(CZError, CZLN, "eventfd failed: can't search");
        m_delivered = true;
        return;
    }

    /* Owned by the source: closed only once the CZCore forgot it (later, by fd number). Closing
     * it before, the next search's eventfd could get the same number and be forgotten instead */
    m_source = CZEventSource::Make(m_eventFd, EPOLLIN, CZOwn::Own, [this](int fd, UInt32, CZEventSource*){
        eventfd_t value;
        eventfd_read(fd, &value);
        deliver();
    });

    if (!m_source)
    {
        Log(CZError, CZLN, "Can't watch the search's eventfd: can't search");
        m_eventFd = -1; // Closed by Make()
        m_delivered = true;
        return;
    }

    m_thread = std::thread([this]{ run(); });
}

FileSearch::~FileSearch() noexcept
{
    m_quit = true;

    if (m_thread.joinable())
        m_thread.join();

    m_source.reset(); // Closes the eventfd (later, see the constructor)
}

void FileSearch::run() noexcept
{
    auto kit { TakeKit() };
    std::deque<fs::path> dirs { m_dir };
    size_t found { 0 };
    bool pending { false }; // Matches not handed yet
    std::error_code ec;

    // The kernel's: endless or huge (e.g. searching the whole system disk)
    const auto virtualFS = [](const fs::path &dir) {
        return dir == "/proc" || dir == "/sys" || dir == "/dev" || dir == "/run";
    };

    while (kit && !dirs.empty() && !m_quit && found < DESK_SEARCH_MAX_RESULTS)
    {
        const fs::path dir { std::move(dirs.front()) };
        dirs.pop_front();

        for (auto it { fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec) };
             it != fs::directory_iterator() && !m_quit; it.increment(ec))
        {
            if (ec)
                break;

            const fs::directory_entry &entry { *it };
            const std::string name { entry.path().filename().string() };

            if (name.empty() || (!m_hidden && (name.front() == '.' || name.back() == '~')))
                continue;

            // Folders (not links to them: no loops) are searched after this one
            if (std::error_code sec; entry.is_directory(sec) && !entry.is_symlink(sec) && !virtualFS(entry.path()))
                dirs.emplace_back(entry.path());

            // Matches found a while ago (more may take long to come)
            if (pending && flush(false))
                pending = false;

            if (Lowercase(name).find(m_lowerQuery) == std::string::npos)
                continue;

            DeskEntry match { Desk::EntryFor(*kit, entry) };
            match.key = match.path.string(); // Names repeat in different folders

            {
                std::lock_guard lock { m_mutex };
                m_found.emplace_back(std::move(match));
            }

            if (++found >= DESK_SEARCH_MAX_RESULTS)
            {
                Log(CZDebug, CZLN, "Searching \"{}\" in {}: stopped at {} matches", m_query, m_dir.string(), found);
                break;
            }

            pending = !flush(false);
        }

        ec.clear();
    }

    ReturnKit(std::move(kit));

    {
        std::lock_guard lock { m_mutex };
        m_finished = true;
    }

    flush(true);
}

bool FileSearch::flush(bool force) noexcept
{
    const UInt64 now { CZTime::Ms() };

    // The first match right away, then batches (each one re-sorts the view)
    if (!force && m_lastFlushMs != 0 && now - m_lastFlushMs < DESK_SEARCH_BATCH_MS)
        return false;

    m_lastFlushMs = now;
    eventfd_write(m_eventFd, 1);
    return true;
}

void FileSearch::deliver() noexcept
{
    if (m_delivered)
        return;

    std::vector<DeskEntry> found;
    bool finished;

    {
        std::lock_guard lock { m_mutex };
        found.swap(m_found);
        finished = m_finished;
    }

    // Matches found after the last batch are delivered by the next one (or the final one)
    if (found.empty() && !finished)
        return;

    m_delivered = finished;

    m_callback(std::move(found), finished);
}
