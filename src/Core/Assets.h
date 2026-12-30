#ifndef ASSETS_H
#define ASSETS_H

#include <Core/Types.h>
#include <Core/Settings.h>
#include <CZ/Core/CZSignal.h>
#include <CZ/AssetBroker/ABCore.h>
#include <CZ/AssetBroker/ABIconKey.h>
#include <CZ/AssetBroker/ABRequest.h>
#include <CZ/AssetBroker/ABShadow.h>
#include <CZ/skia/core/SkSize.h>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace CZ { class RImage; class CZWorker; }
struct DeskEntry;

/**
 * @brief Icons, thumbnails and background pictures (cached), shared by every screen.
 *
 * They're loaded in the background (the AssetBroker's thread, see ABCore's async methods): nothing
 * here waits for a file, a decoder or the cz-asset-broker service, unless it says so.
 */
class Assets
{
public:
    Assets() noexcept;
    ~Assets() noexcept;

    /// Call once Marco (Ream) and XDGKit are ready.
    void init() noexcept;

    /// The (themed) icon of an entry, nullptr while it's being loaded (see themedIcon()).
    std::shared_ptr<RImage> icon(const DeskEntry &entry) noexcept;

    /// The open folder icon (a folder something is dragged over), nullptr if the theme has none
    /// or while it's being loaded.
    std::shared_ptr<RImage> openFolderIcon() noexcept;

    /// Shadow of the desktop icons: strong, so they stand out on any picture.
    static const ABShadow DesktopShadow;

    /// Shadow of the icons in folder windows: faint, over the window's plain background.
    static const ABShadow WindowShadow;

    /**
     * @brief @p icon over its drop shadow @p shadow, in one image @p pixels wide/tall (for the size
     *        it's drawn at on each screen, see IconView and ABCore::shadowedAsync()).
     *
     * The icon (or thumbnail) fills the middle, with a ShadowMargin() border (fraction of the icon
     * size) on every side for the shadow.
     *
     * @return The request: @p callback gets the image later if it isn't there already (nullptr if
     *         there's nothing to load).
     */
    std::shared_ptr<ABRequest> shadowedIcon(const std::shared_ptr<RImage> &icon, Int32 pixels, const ABShadow &shadow, ABRequest::Callback callback) noexcept;

    /// Like shadowedIcon(), without waiting: the cached one, else drawn by the GPU from @p icon as it
    /// is (e.g. a drag starting).
    std::shared_ptr<RImage> shadowedIconNow(const std::shared_ptr<RImage> &icon, Int32 pixels, const ABShadow &shadow) noexcept;

    /// The shadow border of shadowedIcon(), as a fraction of the icon size.
    static float ShadowMargin(const ABShadow &shadow) noexcept { return shadow.radius; }

    /// Whether pictures of this type get a thumbnail instead of an icon (decoded here).
    static bool HasThumbnail(const std::string &mimeType) noexcept;

    /**
     * @brief Whether files of this type get a preview instead of an icon: pictures (see
     *        HasThumbnail()), videos if a thumbnailer for them is installed (their first frames,
     *        see Thumbnails), and AppImages (see HasLogo()).
     */
    static bool HasPreview(const std::string &mimeType) noexcept;

    /// Whether the preview of files of this type is the logo of an app (see AppImage): shown like an
    /// icon, also where previews are off.
    static bool HasLogo(const std::string &mimeType) noexcept;

    /**
     * @brief The thumbnail of a picture (or another file with a preview, see HasPreview(): pass
     *        its @p mimeType), fitting @p maxSize pixels.
     *
     * Returns nullptr while it isn't ready: it's then decoded in the background and
     * onThumbnailReady is emitted with its path. The latest
     * requests are decoded first (e.g. what scrolled into view). Each request counts until
     * cancelThumbnail(): a picture nobody waits for anymore isn't decoded. Videos' thumbnails come
     * from the shared thumbnail cache, else their thumbnailer makes them (in another process, a
     * couple at a time, see Thumbnails).
     */
    std::shared_ptr<RImage> thumbnail(const std::filesystem::path &path, Int32 maxSize, const std::string &mimeType = {}) noexcept;

    /// The thumbnail of @p path decoded last, of any size (nullptr: none), e.g. shown while a
    /// larger one is decoded.
    std::shared_ptr<RImage> cachedThumbnail(const std::filesystem::path &path) const noexcept;

    /// A request of thumbnail() not needed anymore (e.g. its cell scrolled out of view and shows
    /// another file). Decoded anyway if others still wait for it.
    void cancelThumbnail(const std::filesystem::path &path) noexcept;

    /**
     * @brief A picture (see HasThumbnail()) as large as @p pixels, e.g. the one a gallery shows.
     *
     * Unlike thumbnail()'s it isn't remembered here: it goes with its request (they're big, and many
     * may be looked at in a row).
     */
    std::shared_ptr<ABRequest> preview(const std::filesystem::path &path, Int32 pixels, ABRequest::Callback callback) noexcept;

    /// Drops thumbnails of files that changed or no longer exist.
    void pruneThumbnails() noexcept;

    CZSignal<const std::filesystem::path &> onThumbnailReady;

    /**
     * @brief The background picture, for a screen of @p screenSize pixels.
     *
     * Decoded at the size it's shown at (never upscaled). If it's cached the request has it
     * already, else @p callback gets it (nullptr if it can't be read). It's called again if the
     * file turns out to be newer than the cached one.
     *
     * @return nullptr if there's nothing to load.
     */
    std::shared_ptr<ABRequest> picture(const std::filesystem::path &path, SkISize screenSize, Settings::Fit fit, ABRequest::Callback callback) noexcept;

    /// Like picture(), waiting for it (e.g. before the desktop is shown for the first time).
    std::shared_ptr<RImage> pictureNow(const std::filesystem::path &path, SkISize screenSize, Settings::Fit fit) noexcept;

    /**
     * @brief First themed icon found among @p names (cached, including misses).
     *
     * nullptr while it's being loaded: onIconReady is emitted once it is.
     */
    std::shared_ptr<RImage> themedIcon(const std::vector<std::string> &names) noexcept;

    /// An icon asked for (see themedIcon() and icon()) is ready, or it wasn't found.
    CZSignal<> onIconReady;

    /// The first themed icon found among @p names, for AKImageFrame::setAsyncImageProvider().
    ABCore::AsyncImageProvider iconProvider(std::vector<std::string> names) const noexcept;

private:

    /// Desk icon lookup (the desktop's themes, ABIconKey::DesktopThemes(), at DESK_ICON_LOAD_SIZE).
    static ABIconKey iconKey(std::vector<std::string> names) noexcept;

    struct Icon
    {
        std::shared_ptr<RImage> image;
        std::shared_ptr<ABRequest> request; // While it's being loaded
    };

    std::shared_ptr<ABCore> m_ab;
    std::unordered_map<std::string, Icon> m_icons; // By icon names

    struct Thumbnail
    {
        std::shared_ptr<RImage> image; // nullptr: it failed (its item shows its icon, not tried again)
        std::filesystem::file_time_type mtime;
        Int32 maxSize { 0 };
        std::shared_ptr<ABRequest> check; // Cached by the AssetBroker: whether the file is newer
    };

    // A thumbnail not ready yet. A picture's is decoded right away. A video's: looked for in the
    // shared cache (m_worker), else made by a thumbnailer (m_videos until it's its turn, then
    // m_making), and then decoded like a picture. An AppImage's logo: read from it (m_worker)
    struct ThumbnailRequest
    {
        std::string mimeType;
        std::filesystem::file_time_type mtime;
        Int32 maxSize { 0 };
        UInt32 waiting { 0 }; // Requests not cancelled (see cancelThumbnail())
        std::shared_ptr<ABRequest> decoding;
        UInt64 lookup { 0 };  // Job of m_worker
    };

    void requestThumbnail(const std::string &path) noexcept;
    void decodeThumbnail(const std::string &path, const std::filesystem::path &file) noexcept;
    void thumbnailDone(const std::string &path, std::shared_ptr<RImage> image) noexcept;
    void lookUpVideo(const std::string &path) noexcept;
    void lookUpLogo(const std::string &path) noexcept;
    void makeVideos() noexcept;
    void videoMade(const std::string &path, Int32 maxSize, const std::filesystem::path &made) noexcept;

    std::unordered_map<std::string, Thumbnail> m_thumbnails;       // By path
    std::unordered_map<std::string, ThumbnailRequest> m_requests;  // By path
    std::vector<std::string> m_videos;                             // Waiting for a thumbnailer, the latest at the back
    std::unordered_set<std::string> m_making;                      // Videos given to a thumbnailer
    std::unique_ptr<CZWorker> m_worker;                            // Reads the shared thumbnail cache
};

#endif // ASSETS_H
