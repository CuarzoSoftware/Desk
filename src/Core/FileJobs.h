#ifndef FILEJOBS_H
#define FILEJOBS_H

#include <Core/FileJob.h>
#include <CZ/Core/CZObject.h>
#include <CZ/Core/CZTimer.h>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace CZ { class MDialog; }
class JobsWindow;

/**
 * @brief Runs what's done with files in the background: copies (see Desk::transfer()) and archives
 *        (see Archiver).
 *
 * A few at once (see MaxRunning), the others wait. Those that take longer than a moment are shown in
 * a window (JobsWindow), with their progress and a button to cancel each one. Dialogs ask for
 * passwords and tell what failed.
 */
class FileJobs final : public CZObject
{
public:
    static constexpr size_t MaxRunning { 3 };

    FileJobs() noexcept;
    ~FileJobs();

    /// Starts @p job (or once there are fewer). @p onFinished: called if it's done, neither failed nor cancelled.
    void add(std::unique_ptr<FileJob> job, std::function<void()> onFinished = {}) noexcept;

private:
    struct Item
    {
        std::unique_ptr<FileJob> job;
        std::function<void()> onFinished;
    };

    void update() noexcept;
    void ended(const Item &item) noexcept;
    void askPassword(FileJob &job, bool wrong) noexcept;
    void openDialog() noexcept;

    std::vector<Item> m_items;
    CZTimer m_timer; // While there are any
    std::unique_ptr<JobsWindow> m_window;

    // One at a time, over the window if it's shown
    std::unique_ptr<CZ::MDialog> m_dialog;
    FileJob *m_dialogJob { nullptr }; // Whose password it asks for

    struct Failure { std::string title, message; };
    std::vector<Failure> m_failures; // Not told yet
};

#endif // FILEJOBS_H
