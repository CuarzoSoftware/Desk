#ifndef TEMPORARYFILES_H
#define TEMPORARYFILES_H

#include <filesystem>
#include <string>

/**
 * @brief The hidden files that jobs (see FileJob) make next to where what they do goes, until it's
 *        complete.
 */
namespace TemporaryFiles
{
    constexpr const char *ExpandPrefix   { ".expanding-" };
    constexpr const char *CompressPrefix { ".compressing-" };
    constexpr const char *CopyPrefix     { ".copying-" };
    constexpr const char *ReplacedPrefix { ".replaced-" };

    /// A name with @p prefix that isn't used in @p dir. Nothing is made.
    std::filesystem::path NewPath(const std::filesystem::path &dir, const char *prefix) noexcept;

    /// Deletes a file, or a folder and what's in it, even if it's read only. False if something couldn't be.
    bool DeleteTree(const std::filesystem::path &path) noexcept;

    /**
     * @brief While it exists, @p file (with one of the prefixes) is deleted by DeleteLeftovers() if
     *        Desk is killed.
     *
     * It's a link to it in `$XDG_STATE_HOME/cz-desk/archives`.
     */
    class Link
    {
    public:
        Link(const std::filesystem::path &file) noexcept;
        ~Link();
        Link(const Link &) = delete;
        Link &operator=(const Link &) = delete;

    private:
        std::filesystem::path m_link;
    };

    /**
     * @brief Deletes, in the background, the temporary files of the jobs that couldn't (Desk was
     *        killed, or the session ended). To be called before making any.
     */
    void DeleteLeftovers() noexcept;
}

#endif // TEMPORARYFILES_H
