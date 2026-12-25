#ifndef JOBSWINDOW_H
#define JOBSWINDOW_H

#include <Core/FileJob.h>
#include <CZ/Marco/Roles/MPanelWindow.h>
#include <CZ/AK/Nodes/AKIconButton.h>
#include <CZ/AK/Nodes/AKImageFrame.h>
#include <CZ/AK/Nodes/AKProgressBar.h>
#include <CZ/AK/Nodes/AKSolidColor.h>
#include <chrono>
#include <memory>
#include <vector>

/**
 * @brief The files being copied and the archives being expanded or made (see FileJobs), like
 *        Finder's Copy window and Archive Utility's.
 *
 * [icon] [Expanding “Photos.zip”                ]
 *        [━━━━━━━━━────────────] [cancel]
 *        [12 MB of 40 MB — About 5 seconds left ]
 *
 * It appears if one takes longer than a moment, and goes away when they all end. Closing it only
 * hides it until there's another one.
 */
class JobsWindow final : public MPanelWindow
{
public:
    static constexpr SkScalar Width { 420.f };
    static constexpr UInt32 ShowDelayMs { 400 };  ///< Quicker ones aren't shown
    static constexpr UInt32 MinShownMs  { 800 };  ///< So it doesn't just flash

    JobsWindow() noexcept;

    /// Shows @p jobs (those that ended aren't anymore) and what they've done. Called while there are any, and once they all ended.
    void update(const std::vector<FileJob*> &jobs) noexcept;

    /// Nothing to show nor about to go away.
    bool idle() const noexcept { return m_rows.empty(); }

private:
    using Clock = std::chrono::steady_clock;

    struct Row
    {
        Row(FileJob &job, AKNode *parent) noexcept;
        void update() noexcept;

        FileJob *job; // nullptr: it ended
        bool shown { false }; // The window was shown (or came forward) for it
        Clock::time_point added { Clock::now() }, started {};
        std::string leftText;
        Clock::time_point leftTime {};

        AKContainer box;
        AKSolidColor line { 0, &box };
        AKContainer row { YGFlexDirectionRow, false, &box };
        AKImageFrame icon { &row };
        AKContainer column { YGFlexDirectionColumn, false, &row };
        AKText title { "", &column };
        AKContainer barRow { YGFlexDirectionRow, false, &column };
        AKProgressBar bar { &barRow };
        AKIconButton cancel { "cancel", 20, &barRow };
        AKText detail { "", &column };
    };

    void fit() noexcept;

    std::vector<std::unique_ptr<Row>> m_rows;
    Clock::time_point m_shown {};
    bool m_hidden { false }; // By the user
    AKContainer m_body { YGFlexDirectionColumn, false, this };
};

#endif // JOBSWINDOW_H
