#ifndef FILEJOB_H
#define FILEJOB_H

#include <Core/Types.h>
#include <atomic>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

/**
 * @brief Something done with files in a thread, which takes a while: copying them, expanding an
 *        archive… (see CopyJob, ArchiveJob). FileJobs runs them and shows their progress.
 *
 * The state, the progress and the password requests are read from the main thread. The error and
 * what was made, once it ended.
 */
class FileJob
{
public:
    enum class State { Waiting, Running, Finished, Failed, Cancelled };

    /// Subclasses call stop() in their destructor: the thread uses them.
    virtual ~FileJob() = default;

    void start() noexcept;

    /// It ends soon after, with State::Cancelled unless it just finished.
    void cancel() noexcept;
    bool cancelled() const noexcept { return m_cancelled; }

    State state() const noexcept { return m_state; }
    bool ended() const noexcept { const State s { m_state }; return s != State::Waiting && s != State::Running; }

    /// Bytes. No total: not known (yet).
    UInt64 done() const noexcept { return m_done; }
    UInt64 total() const noexcept { return m_total; }

    /// What went wrong (State::Failed).
    const std::string &error() const noexcept { return m_error; }

    /* How it's shown */

    virtual std::string title() const noexcept = 0;        ///< E.g. "Expanding “Photos.zip”"
    virtual std::string failureTitle() const noexcept = 0; ///< E.g. "“Photos.zip” couldn’t be expanded"
    virtual std::string preparing() const noexcept = 0;    ///< Before there's any progress: "Opening the archive…"
    virtual std::string windowTitle() const noexcept = 0;  ///< If there are only jobs like it
    virtual std::vector<std::string> icons() const noexcept = 0; ///< Names of its icon, the best first

    /// It's waiting for a password (setPassword() or cancel()). @p wrong: the last one wasn't right.
    virtual bool wantsPassword(bool &wrong) noexcept { wrong = false; return false; }
    virtual void setPassword(const std::string &) noexcept {}
    virtual std::string passwordTitle() const noexcept { return {}; }

protected:
    /// Does it, in the thread. False if it failed (see fail()) or was cancelled.
    virtual bool run() noexcept = 0;

    /// cancel() was called, in case the thread is waiting for something.
    virtual void wake() noexcept {}

    /// Cancels it and waits for the thread.
    void stop() noexcept;

    /// Returns false. Only the first error is kept.
    bool fail(const std::string &error) noexcept;

    /// fail() with the reason in errno.
    bool failErrno(const std::filesystem::path &file, int error) noexcept;

    std::atomic<bool> m_cancelled { false };
    std::atomic<UInt64> m_done { 0 }, m_total { 0 };

private:
    std::string m_error;
    std::atomic<State> m_state { State::Waiting };
    std::thread m_thread;
};

#endif // FILEJOB_H
