#include <Core/FileJobs.h>
#include <Core/Desk.h>
#include <Window/JobsWindow.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/AK/Nodes/AKTextInput.h>
#include <CZ/Marco/Roles/MDialog.h>
#include <algorithm>

static constexpr UInt32 UpdateMs { 100 };

FileJobs::FileJobs() noexcept
{
    m_timer.setCallback([this](CZTimer*){ update(); });
}

FileJobs::~FileJobs()
{
    // All at once: each one waits for its thread
    for (auto &item : m_items)
        item.job->cancel();

    m_dialog.reset();
    m_window.reset();
}

void FileJobs::add(std::unique_ptr<FileJob> job, std::function<void()> onFinished) noexcept
{
    m_items.push_back({ std::move(job), std::move(onFinished) });
    update();
}

void FileJobs::update() noexcept
{
    /* Those that ended */

    std::vector<Item> done;

    for (auto it = m_items.begin(); it != m_items.end();)
    {
        if (it->job->ended())
        {
            done.emplace_back(std::move(*it));
            it = m_items.erase(it);
        }
        else
            it++;
    }

    for (const Item &item : done)
        ended(item);

    /* The next ones */

    size_t running { size_t(std::count_if(m_items.begin(), m_items.end(), [](const Item &item){ return item.job->state() == FileJob::State::Running; })) };

    for (auto &item : m_items)
        if (running < MaxRunning && item.job->state() == FileJob::State::Waiting)
        {
            item.job->start();
            running++;
        }

    /* The window */

    std::vector<FileJob*> jobs;

    for (auto &item : m_items)
        jobs.emplace_back(item.job.get());

    if (!m_window && !jobs.empty())
        m_window = std::make_unique<JobsWindow>();

    if (m_window)
        m_window->update(jobs);

    /* Dialogs: closed ones are destroyed here, not from their own buttons */

    if (m_dialog && (!m_dialog->mapped() || (m_dialogJob && m_dialogJob->cancelled())))
    {
        m_dialog.reset();
        m_dialogJob = nullptr;
    }

    if (!m_dialog && !m_failures.empty())
    {
        const Failure failure { std::move(m_failures.front()) };
        m_failures.erase(m_failures.begin());
        m_dialog = std::make_unique<MDialog>(failure.title, failure.message);
        m_dialog->setIcon("error", AKTheme::SystemGray);
        m_dialog->addButton("OK", MDialog::Role::Default);
        openDialog();
    }

    if (!m_dialog)
        for (auto &item : m_items)
            if (bool wrong { false }; item.job->wantsPassword(wrong))
            {
                askPassword(*item.job, wrong);
                break;
            }

    if (!m_items.empty() || m_dialog || (m_window && !m_window->idle()))
        m_timer.start(UpdateMs);
}

void FileJobs::ended(const Item &item) noexcept
{
    const FileJob &job { *item.job };

    if (m_dialogJob == &job)
    {
        m_dialog.reset();
        m_dialogJob = nullptr;
    }

    // What was made by then may be on the desktop
    GetDesk()->scheduleRescan();

    if (job.state() == FileJob::State::Failed)
        m_failures.push_back({ job.failureTitle(), job.error() });
    else if (job.state() == FileJob::State::Finished && item.onFinished)
        item.onFinished();
}

/* ----------------------------------------- Dialogs ----------------------------------------- */

void FileJobs::openDialog() noexcept
{
    if (m_window && m_window->mapped())
        m_dialog->open(*m_window);
    else
        m_dialog->open();

    m_dialog->activate();
}

void FileJobs::askPassword(FileJob &job, bool wrong) noexcept
{
    FileJob *raw { &job }; // The dialog doesn't outlive it (see ended())
    m_dialogJob = raw;
    m_dialog = std::make_unique<MDialog>(job.passwordTitle(),
                                         wrong ? "The password is incorrect. Try again." : "The archive is protected with a password.");
    m_dialog->setIcon("lock", AKTheme::SystemGray);

    auto &field { m_dialog->own(std::make_unique<AKTextInput>("Password", &m_dialog->content)) };
    field.setPasswordMode(true);
    field.setShowsVisibilityToggle(true);
    field.onSubmit.subscribe(&field, [this](const std::string &){ m_dialog->accept(); });
    field.onCancel.subscribe(&field, [this]{ m_dialog->reject(); });

    m_dialog->addButton("Cancel", MDialog::Role::Cancel, [raw]{ raw->cancel(); return true; });
    m_dialog->addButton("OK", MDialog::Role::Default, [raw, &field]{
        if (field.text().empty())
            return false;

        raw->setPassword(field.text());
        return true;
    });
    openDialog();
    field.focus();
}
