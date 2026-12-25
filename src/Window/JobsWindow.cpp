#include <Window/JobsWindow.h>
#include <Core/Desk.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/AssetBroker/ABCore.h>
#include <algorithm>
#include <cmath>

static constexpr SkScalar Padding { 16.f };
static constexpr SkScalar IconSize { 40.f };

/* ------------------------------------------- Row ------------------------------------------- */

JobsWindow::Row::Row(FileJob &j, AKNode *parent) noexcept :
    job(&j),
    box(YGFlexDirectionColumn, false, parent)
{
    box.layout().setFlexShrink(0.f);
    line.setColor(AKTheme::Separator);
    line.setPassive();
    line.layout().setHeight(1.f);
    line.layout().setMargin(YGEdgeHorizontal, Padding);

    row.layout().setAlignItems(YGAlignCenter);
    row.layout().setGap(YGGutterColumn, 12.f);
    row.layout().setPadding(YGEdgeHorizontal, Padding);
    row.layout().setPadding(YGEdgeVertical, 12.f);

    icon.setPassive();
    icon.layout().setWidth(IconSize);
    icon.layout().setHeight(IconSize);
    icon.layout().setFlexShrink(0.f);

    if (const auto image { GetDesk()->assets.themedIcon(j.icons()) })
        icon.setImageProvider(ABCore::SizedProvider(image));

    column.layout().setFlex(1.f);
    column.layout().setMinWidth(0.f);
    column.layout().setGap(YGGutterRow, 3.f);

    // Long names end with "…"
    for (AKText *text : { &title, &detail })
    {
        text->layout().setMaxWidthPercent(100.f);
        text->layout().setMinWidth(0.f);
    }

    title.setFontSize(13.f);
    title.setTextColor(AKTheme::Label);
    title.setTruncates(true);
    title.setText(j.title());

    barRow.layout().setAlignItems(YGAlignCenter);
    barRow.layout().setGap(YGGutterColumn, 8.f);
    bar.layout().setFlex(1.f);
    cancel.onClick.subscribe(&cancel, [this](const auto &){
        if (job)
            job->cancel();

        update();
    });

    detail.setFontSize(11.f);
    detail.setTextColor(AKTheme::SecondaryLabel);
    detail.setTruncates(true);
    update();
}

// "About 5 seconds left"
static std::string TimeLeft(Float64 seconds) noexcept
{
    if (seconds < 5.)
        return "A few seconds left";

    if (seconds < 60.)
        return "About " + std::to_string(Int32(std::ceil(seconds / 5.)) * 5) + " seconds left";

    const Int32 minutes { Int32(std::lround(seconds / 60.)) };

    if (minutes < 60)
        return minutes == 1 ? "About a minute left" : "About " + std::to_string(minutes) + " minutes left";

    const Int32 hours { Int32(std::lround(seconds / 3600.)) };
    return hours == 1 ? "About an hour left" : "About " + std::to_string(hours) + " hours left";
}

void JobsWindow::Row::update() noexcept
{
    if (!job)
    {
        cancel.setEnabled(false);
        return;
    }

    const auto now { Clock::now() };
    const UInt64 done { std::min(job->done(), job->total()) }, total { job->total() };
    const bool running { job->state() == FileJob::State::Running };
    const bool finishing { total > 0 && done == total };
    bar.setIndeterminate(running && (total == 0 || finishing || job->cancelled()));
    bar.setValue(total > 0 ? SkScalar(Float64(done) / Float64(total)) : 0.f);
    cancel.setEnabled(!job->cancelled());

    // Being asked for (see FileJobs): it isn't what takes long, the window would be over the dialog
    if (bool wrong { false }; job->wantsPassword(wrong))
    {
        added = now;
        started = {};
        bar.setIndeterminate(false);
        detail.setText("Waiting for the password…");
    }
    else if (job->cancelled())
        detail.setText("Cancelling…");
    else if (!running)
        detail.setText("Waiting…");
    else if (done == 0)
        detail.setText(job->preparing());
    else if (finishing)
        detail.setText("Finishing…");
    else
    {
        if (started == Clock::time_point {})
            started = now;

        // Not at first (nothing to go by), nor all the time
        const Float64 elapsed { std::chrono::duration<Float64>(now - started).count() };

        if (elapsed > 2. && now - leftTime > std::chrono::seconds(1))
        {
            leftText = " — " + TimeLeft(elapsed * Float64(total - done) / Float64(done));
            leftTime = now;
        }

        detail.setText(Desk::FormatBytes(done) + " of " + Desk::FormatBytes(total) + leftText);
    }
}

/* ----------------------------------------- Window ----------------------------------------- */

JobsWindow::JobsWindow() noexcept : MPanelWindow("Copy")
{
    layout().setWidth(Width);
    m_body.layout().setFlexShrink(0.f);
    m_body.layout().setPadding(YGEdgeBottom, 4.f);

    // They keep going
    onBeforeClose.subscribe(this, [this](const auto &){ m_hidden = true; });
}

void JobsWindow::update(const std::vector<FileJob*> &jobs) noexcept
{
    const auto now { Clock::now() };

    if (mapped() && m_hidden)
        setMapped(false);

    // Kept while the window has just appeared
    const bool keep { mapped() && now - m_shown < std::chrono::milliseconds(MinShownMs) };
    bool changed { false };

    for (auto &row : m_rows)
        if (row->job && std::find(jobs.begin(), jobs.end(), row->job) == jobs.end())
        {
            row->job = nullptr;
            row->bar.setIndeterminate(false);
            row->bar.setValue(1.f);
            row->detail.setText(" ");
        }

    if (!keep)
        changed = std::erase_if(m_rows, [](const auto &row){ return !row->job; }) > 0;

    for (FileJob *job : jobs)
        if (std::none_of(m_rows.begin(), m_rows.end(), [job](const auto &row){ return row->job == job; }))
        {
            m_rows.emplace_back(std::make_unique<Row>(*job, &m_body));
            m_hidden = false; // Another one
            changed = true;
        }

    for (auto &row : m_rows)
        row->update();

    if (m_rows.empty())
    {
        m_hidden = false;
        setMapped(false);
        return;
    }

    if (changed)
    {
        for (const auto &row : m_rows)
            row->line.setVisible(row != m_rows.front());

        // Of all of them, or something general
        if (!jobs.empty())
        {
            const std::string title { jobs.front()->windowTitle() };
            setPanelTitle(std::all_of(jobs.begin(), jobs.end(), [&title](const FileJob *job){ return job->windowTitle() == title; }) ? title : "Progress");
        }

        fit();
    }

    // Shown, or brought forward, for the ones that take longer than a moment
    bool show { false };

    for (auto &row : m_rows)
        if (row->job && !row->shown && now - row->added > std::chrono::milliseconds(ShowDelayMs))
            row->shown = show = true;

    if (!show || m_hidden)
        return;

    if (!mapped())
    {
        m_shown = now;
        setMapped(true);
    }
    else
        activate();
}

void JobsWindow::fit() noexcept
{
    rootNode()->layout().calculate();
    const Int32 height { Int32(std::ceil(TitleBarHeight + m_body.layout().calculatedHeight())) };
    layout().setHeight(height);

    // Not resized by the user
    setMinSize(SkISize::Make(Int32(Width), height));
    setMaxSize(SkISize::Make(Int32(Width), height));
}
