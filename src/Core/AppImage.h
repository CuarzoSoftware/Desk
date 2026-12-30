#ifndef APPIMAGE_H
#define APPIMAGE_H

#include <filesystem>
#include <memory>
#include <optional>
#include <string>

namespace CZ { class XDGDesktopEntry; }

/**
 * @brief AppImages: apps in a single file, a small ELF program followed by a SquashFS image.
 *
 * The app's logo (the image's `.DirIcon`) is read with `unsquashfs`, never by running the file.
 */
namespace AppImage
{
    bool Is(const std::string &mimeType) noexcept;

    /// Whether files of this type may have a logo that can be read (type 2, with unsquashfs installed).
    bool HasLogo(const std::string &mimeType) noexcept;

    /**
     * @brief The logo of @p path (a PNG or SVG file in Desk's cache), if it has one.
     *
     * Blocks, from any thread: made the first time, and again if the file changes.
     */
    std::optional<std::filesystem::path> Logo(const std::filesystem::path &path) noexcept;

    /// Whether @p path is a program (e.g. not an incomplete download that is still empty).
    bool IsProgram(const std::filesystem::path &path) noexcept;

    /// To launch @p path like an installed app.
    std::shared_ptr<const CZ::XDGDesktopEntry> Launcher(const std::filesystem::path &path) noexcept;
}

#endif // APPIMAGE_H
