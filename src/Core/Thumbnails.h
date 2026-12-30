#ifndef THUMBNAILS_H
#define THUMBNAILS_H

#include <CZ/Core/CZEventSource.h>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>

/**
 * @brief Thumbnails of files Desk can't decode itself (videos), as the freedesktop.org Thumbnail
 *        Managing Standard says.
 *
 * They're shared with other desktops' file managers (e.g. GNOME's): PNGs in
 * `$XDG_CACHE_HOME/thumbnails/{normal,large,x-large,xx-large}/<MD5 of the file's URI>.png`
 * (128, 256, 512 and 1024 pixels), valid while their `Thumb::MTime` is the file's modification
 * time. Missing ones are made by the thumbnailer installed for the type (the `.thumbnailer` files
 * in `<data dir>/thumbnailers`, e.g. Totem's for videos), in the background: Make() calls back once
 * it's done.
 */
namespace Thumbnails
{
    /// Whether a thumbnailer is installed for files of @p mimeType.
    bool CanMake(const std::string &mimeType) noexcept;

    /// The cached thumbnail of @p path at least @p pixels big (up to date), if there's one.
    std::optional<std::filesystem::path> Cached(const std::filesystem::path &path, int pixels) noexcept;

    /**
     * @brief Makes the thumbnail of @p path (of type @p mimeType) at least @p pixels big.
     *
     * Runs its thumbnailer, saves the result to the cache, then calls @p done with its path (empty
     * if it failed). False (and @p done isn't called) if there's no thumbnailer for it or it can't
     * be started.
     */
    bool Make(const std::filesystem::path &path, const std::string &mimeType, int pixels,
              std::function<void(const std::filesystem::path &thumbnail)> done) noexcept;

    /// Thumbnailers running now.
    int Running() noexcept;

    /// The name of @p path in the cache, without its extension (the MD5 of its URI).
    std::string CacheName(const std::filesystem::path &path) noexcept;

    /// Whether @p program (its path, or its name in PATH) can be run.
    bool IsInstalled(const std::string &program) noexcept;
}

#endif // THUMBNAILS_H
