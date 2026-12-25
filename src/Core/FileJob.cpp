#include <Core/FileJob.h>
#include <Core/Log.h>
#include <cerrno>
#include <cstring>

void FileJob::start() noexcept
{
    if (m_state != State::Waiting)
        return;

    m_state = State::Running;
    m_thread = std::thread([this]{
        const bool ok { run() };

        if (!ok && !m_cancelled)
            Log(CZError, CZLN, "{}: {}", failureTitle(), m_error);

        m_state = ok ? State::Finished : m_cancelled ? State::Cancelled : State::Failed;
    });
}

void FileJob::cancel() noexcept
{
    m_cancelled = true;
    wake();

    // Not started yet
    State waiting { State::Waiting };
    m_state.compare_exchange_strong(waiting, State::Cancelled);
}

void FileJob::stop() noexcept
{
    cancel();

    if (m_thread.joinable())
        m_thread.join();
}

bool FileJob::fail(const std::string &error) noexcept
{
    if (m_error.empty())
        m_error = error;

    return false;
}

bool FileJob::failErrno(const std::filesystem::path &file, int error) noexcept
{
    if (error == ENOSPC || error == EDQUOT)
        return fail("There isn’t enough free space.");

    const std::string name { "“" + file.filename().string() + "”" };

    if (error == EACCES || error == EPERM)
        return fail("You don’t have permission to access " + name + ".");

    if (error == EFBIG)
        return fail(name + " is too large for the disk’s format.");

    return fail(name + ": " + strerror(error) + ".");
}
