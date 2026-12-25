#ifndef TRANSFERS_H
#define TRANSFERS_H

#include <Core/Types.h>
#include <CZ/Core/CZObject.h>
#include <CZ/Core/CZTimer.h>
#include <deque>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace CZ { class MDialog; }

/**
 * @brief Moves and copies files into folders (see Desk::transfer()), asking what to do with the
 *        items that are already there, like Finder: Keep Both, Replace, Stop…
 *
 * It's asked for all the items before starting, so stopping leaves everything as it was. Replaced
 * items are deleted once the new ones are complete (see CopyJob).
 */
class Transfers final : public CZObject
{
public:
    static constexpr float DialogWidth { 420.f };

    Transfers() noexcept;
    ~Transfers();

    /// Moves or copies @p files into @p dir, after the ones being asked about.
    void add(const std::vector<std::filesystem::path> &files, const std::filesystem::path &dir, bool copy) noexcept;

private:
    enum class Answer
    {
        KeepBoth, ///< The new one gets another name ("Notes 2.txt")
        Replace,
        Merge,    ///< Folders: adds what isn't there. Files already in it stay
        Skip
    };

    struct Item
    {
        std::filesystem::path from, to;
        bool move;      // In the same disk. Else it's copied
        bool isDir;
        bool replace { false };
        bool plain { true }; // Nothing there with its name
        bool skip { false };
    };

    struct Request
    {
        std::filesystem::path dir;
        std::vector<Item> items;
        size_t next { 0 };
        std::unordered_set<std::string> taken; // Names of the ones before it
        std::optional<Answer> forFiles, forFolders; // For all, depending on what's there
    };

    void update() noexcept;
    bool resolve(Request &request) noexcept; // False: asking
    void apply(Request &request, Item &item, Answer answer) noexcept;
    void ask(Request &request, Item &item, bool existingDir) noexcept;
    void start(const Request &request) noexcept;

    std::deque<Request> m_requests; // The first one is being asked about
    std::unique_ptr<CZ::MDialog> m_dialog;
    CZTimer m_timer; // Dialogs aren't destroyed from their own buttons
};

#endif // TRANSFERS_H
