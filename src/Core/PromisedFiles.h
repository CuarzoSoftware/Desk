#ifndef PROMISEDFILES_H
#define PROMISEDFILES_H

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

/**
 * @brief Files that are dragged without being anywhere yet: what's dropped is their data, e.g. a picture of a web page.
 *
 * Browsers offer them as @c application/octet-stream;name="photo.jpg" (Chromium's convention, also Voyager's). Apps that
 * only offer a picture (@c image/png and the like) are taken as well: it's named "image".
 */
namespace PromisedFiles
{
    /// The type of @p mimeTypes that is a file with a name, or empty.
    std::string NamedType(const std::vector<std::string> &mimeTypes) noexcept;

    /// The type of @p mimeTypes that is a picture, the best one if there are several, or empty.
    std::string PictureType(const std::vector<std::string> &mimeTypes) noexcept;

    /**
     * @brief Writes what's read from @p fd in a new file of @p dir, in the background.
     *
     * It's a hidden file until it's whole. Nothing is left if the other app gives nothing (e.g. the picture couldn't be
     * downloaded). The name comes from @p type, with the extension of what it really is, and a number if it's taken.
     *
     * @param fd   It's closed once it's read.
     * @param drop Released once it's read, see CZ::MDNDOffer::finishLater().
     * @param done Called with the file's name, once it's there. Not if it failed.
     */
    void Receive(int fd, const std::string &type, const std::filesystem::path &dir, std::shared_ptr<void> drop,
                 std::function<void(const std::string &name)> done = {}) noexcept;
}

#endif // PROMISEDFILES_H
