#include <Core/Assets.h>
#include <Core/AppImage.h>
#include <Core/Desk.h>
#include <Core/Log.h>
#include <Core/Thumbnails.h>
#include <CZ/Core/CZWorker.h>
#include <CZ/Ream/RImage.h>
#include <CZ/XDG/XDGKit.h>
#include <CZ/XDG/XDGDesktopEntry.h>
#include <CZ/XDG/XDGMimeDatabase.h>
#include <algorithm>
#include <optional>

namespace fs = std::filesystem;

Assets::Assets() noexcept = default;
Assets::~Assets() noexcept = default;

void Assets::init() noexcept
{
    CZWorker::Options options {};
    options.name = "cz-thumbnails";
    options.order = CZWorker::Order::NewestFirst;
    m_worker = std::make_unique<CZWorker>(std::move(options));

    // Icons: through the cz-asset-broker service if it's running (shared with other apps as
    // DMA-bufs, looked up and rasterized once), otherwise loaded here. Local lookups reuse Desk's
    // XDGKit (also used for MIME types and .desktop entries).
    m_ab = ABCore::GetOrMake();

    if (m_ab)
    {
        m_ab->setXDGKit(GetDesk()->xdgkit);
        Log(CZInfo, CZLN, "Icons from {}", m_ab->remote() ? "the asset broker service" : "this process");
    }
    else
        Log(CZError, CZLN, "Failed to create the ABCore: icons and pictures won't load");
}

/* ------------------------------------------ Icons ------------------------------------------ */

ABIconKey Assets::iconKey(std::vector<std::string> names) noexcept
{
    ABIconKey key;
    key.names = std::move(names);
    key.size = DESK_ICON_LOAD_SIZE;
    key.themes = ABIconKey::DesktopThemes();
    return key;
}

std::shared_ptr<RImage> Assets::themedIcon(const std::vector<std::string> &names) noexcept
{
    std::string cacheKey;

    for (const auto &name : names)
        cacheKey.append(name).push_back('\n');

    if (auto it { m_icons.find(cacheKey) }; it != m_icons.end())
        return it->second.image;

    if (!m_ab)
        return {};

    // One lookup with fallbacks (cached, including misses)
    auto ready = [this, cacheKey](std::shared_ptr<RImage> image, ABError)
    {
        if (!image)
            Log(CZWarning, CZLN, "No icon found: {}", cacheKey.substr(0, cacheKey.find('\n')));

        Icon &icon { m_icons[cacheKey] };
        icon.image = std::move(image);
        icon.request.reset();
        onIconReady.notify();
    };

    Icon &icon { m_icons[cacheKey] };
    icon.request = m_ab->iconAsync(iconKey(names), { DESK_ICON_LOAD_SIZE, DESK_ICON_LOAD_SIZE }, std::move(ready));
    icon.image = icon.request->image();

    if (!icon.request->pending())
        icon.request.reset();

    return icon.image;
}

ABCore::AsyncImageProvider Assets::iconProvider(std::vector<std::string> names) const noexcept
{
    return ABCore::AsyncIconProvider(iconKey(std::move(names)));
}

std::shared_ptr<RImage> Assets::icon(const DeskEntry &entry) noexcept
{
    std::vector<std::string> names;

    if (entry.kind == DeskEntry::Kind::Volume)
    {
        if (entry.internal)
            names = { "drive-harddisk-system", "drive-harddisk" };
        else if (entry.fsType == "iso9660" || entry.fsType == "udf")
            names = { "media-optical", "drive-optical" };
        else if (entry.usb)
            names = { "drive-harddisk-usb", "drive-removable-media-usb" };

        names.insert(names.end(), { "drive-removable-media", "drive-harddisk", "media-removable", "folder" });
        return themedIcon(names);
    }

    if (entry.launcher && !entry.launcher->icon.empty())
        names.emplace_back(entry.launcher->icon);

    if (entry.launcher)
        names.emplace_back("application-x-executable");

    const auto mimeIcons { GetDesk()->xdgkit->mimeDatabase().iconNames(entry.mimeType) };
    names.insert(names.end(), mimeIcons.begin(), mimeIcons.end());

    return themedIcon(names);
}

std::shared_ptr<RImage> Assets::openFolderIcon() noexcept
{
    return themedIcon({ "folder-drag-accept", "folder-open" });
}

/* ---------------------------------------- Pictures ----------------------------------------- */

// Their blur and offset are fractions of the icon size (they keep their look at any size)
const ABShadow Assets::DesktopShadow { 0, DESK_ICON_SHADOW_RADIUS / DESK_ICON_SIZE_DEFAULT,
    0.f, DESK_ICON_SHADOW_OFFSET_Y / float(DESK_ICON_SIZE_DEFAULT), DESK_ICON_SHADOW_COLOR };

const ABShadow Assets::WindowShadow { 0, DESK_WINDOW_ICON_SHADOW_RADIUS / DESK_ICON_SIZE_DEFAULT,
    0.f, DESK_WINDOW_ICON_SHADOW_OFFSET_Y / DESK_ICON_SIZE_DEFAULT, DESK_WINDOW_ICON_SHADOW_COLOR };

// The image covers the icon plus the shadow's room on each side (whole pixels: the icon stays on the
// pixel grid when drawn 1:1)
static ABShadow Padded(const ABShadow &shadow, Int32 pixels) noexcept
{
    ABShadow padded { shadow };
    padded.padding = ABShadow::PaddingFor(pixels, Assets::ShadowMargin(shadow));
    return padded;
}

std::shared_ptr<ABRequest> Assets::shadowedIcon(const std::shared_ptr<RImage> &icon, Int32 pixels, const ABShadow &shadow, ABRequest::Callback callback) noexcept
{
    if (!icon || !m_ab)
        return {};

    pixels = std::max(pixels, 8);
    return m_ab->shadowedAsync(icon, pixels, Padded(shadow, pixels), std::move(callback));
}

std::shared_ptr<RImage> Assets::shadowedIconNow(const std::shared_ptr<RImage> &icon, Int32 pixels, const ABShadow &shadow) noexcept
{
    if (!icon || !m_ab)
        return icon;

    pixels = std::max(pixels, 8);
    const ABShadow padded { Padded(shadow, pixels) };

    // Usually the one already on screen. Otherwise the request is dropped: not waited for
    if (const auto request { m_ab->shadowedAsync(icon, pixels, padded, {}) }; request->image())
        return request->image();

    return m_ab->drawShadowed(icon, pixels, padded);
}

bool Assets::HasThumbnail(const std::string &mimeType) noexcept
{
    static const std::unordered_set<std::string> types {
        "image/png", "image/jpeg", "image/webp", "image/gif", "image/bmp", "image/x-bmp",
        "image/vnd.microsoft.icon", "image/x-icon", "image/vnd.wap.wbmp", "image/avif", "image/heif"
    };

    return types.contains(mimeType);
}

bool Assets::HasPreview(const std::string &mimeType) noexcept
{
    return HasThumbnail(mimeType) || HasLogo(mimeType) || (mimeType.starts_with("video/") && Thumbnails::CanMake(mimeType));
}

bool Assets::HasLogo(const std::string &mimeType) noexcept
{
    return AppImage::HasLogo(mimeType);
}

/* --------------------------------------- Thumbnails ---------------------------------------- */

static bool IsVideo(const std::string &mimeType) noexcept
{
    return !mimeType.empty() && !Assets::HasThumbnail(mimeType);
}

std::shared_ptr<RImage> Assets::thumbnail(const fs::path &path, Int32 maxSize, const std::string &mimeType) noexcept
{
    const std::string key { path.string() };
    std::error_code ec;
    const auto mtime { fs::last_write_time(path, ec) };
    const auto ready = [&]() -> const Thumbnail*
    {
        const auto it { m_thumbnails.find(key) };
        return it != m_thumbnails.end() && it->second.mtime == mtime && it->second.maxSize >= maxSize ? &it->second : nullptr;
    };

    if (const auto *thumbnail { ready() })
        return thumbnail->image;

    // Requested again: one more waiting for it, at the largest size
    ThumbnailRequest &request { m_requests[key] };
    request.waiting++;
    request.maxSize = std::max(request.maxSize, maxSize);
    request.mimeType = mimeType;
    request.mtime = mtime;
    requestThumbnail(key);

    // The AssetBroker had it
    const auto *thumbnail { ready() };
    return thumbnail ? thumbnail->image : nullptr;
}

std::shared_ptr<RImage> Assets::cachedThumbnail(const fs::path &path) const noexcept
{
    const auto it { m_thumbnails.find(path.string()) };
    return it == m_thumbnails.end() ? nullptr : it->second.image;
}

std::shared_ptr<ABRequest> Assets::preview(const fs::path &path, Int32 pixels, ABRequest::Callback callback) noexcept
{
    return m_ab ? m_ab->thumbnailAsync(path, pixels, std::move(callback)) : nullptr;
}

void Assets::cancelThumbnail(const fs::path &path) noexcept
{
    const auto it { m_requests.find(path.string()) };

    if (it == m_requests.end() || --it->second.waiting > 0)
        return;

    if (it->second.lookup)
        m_worker->cancel(it->second.lookup);

    std::erase(m_videos, it->first);
    m_requests.erase(it); // Cancels its decoding
}

void Assets::requestThumbnail(const std::string &path) noexcept
{
    const std::string &mimeType { m_requests[path].mimeType };

    if (HasLogo(mimeType))
        lookUpLogo(path);
    else if (IsVideo(mimeType))
        lookUpVideo(path);
    else
        decodeThumbnail(path, path);
}

void Assets::decodeThumbnail(const std::string &path, const fs::path &file) noexcept
{
    if (!m_ab)
        return thumbnailDone(path, nullptr);

    // Asked for again it goes first (the previous request is dropped once this one shares its work)
    ThumbnailRequest &request { m_requests[path] };
    auto done = [this, path](std::shared_ptr<RImage> image, ABError){ thumbnailDone(path, std::move(image)); };

    // Logos like the themed icons (they may be SVGs, and are drawn at the exact size they're shown at)
    auto decoding { HasLogo(request.mimeType) ? m_ab->imageAsync(file, { request.maxSize, request.maxSize }, std::move(done)) :
                                                m_ab->thumbnailAsync(file, request.maxSize, std::move(done)) };
    request.decoding = decoding;

    if (!decoding->image())
        return;

    // Cached. If the file is newer than it, the callback is called later
    Thumbnail &thumbnail { m_thumbnails[path] };
    thumbnail = { decoding->image(), request.mtime, request.maxSize, decoding->pending() ? decoding : nullptr };
    m_requests.erase(path);
}

void Assets::thumbnailDone(const std::string &path, std::shared_ptr<RImage> image) noexcept
{
    Thumbnail &thumbnail { m_thumbnails[path] };
    std::error_code ec;

    if (const auto it { m_requests.find(path) }; it != m_requests.end())
    {
        thumbnail.mtime = it->second.mtime;
        thumbnail.maxSize = it->second.maxSize;
        m_requests.erase(it);
    }
    else // Newer than the cached one
        thumbnail.mtime = fs::last_write_time(path, ec);

    // Failed ones are kept (as nullptr) so the item shows its icon and doesn't retry
    thumbnail.image = std::move(image);
    thumbnail.check.reset();
    onThumbnailReady.notify(path);
}

/* ----------------------------------------- Videos ------------------------------------------ */

// Thumbnailers running at once (each decodes a video: they're heavy)
static constexpr int MaxThumbnailers { 2 };

void Assets::lookUpVideo(const std::string &path) noexcept
{
    ThumbnailRequest &request { m_requests[path] };

    // Shown once made (see videoMade())
    if (request.decoding || m_making.contains(path))
        return;

    if (request.lookup)
        m_worker->cancel(request.lookup);

    std::erase(m_videos, path);

    request.lookup = m_worker->run([this, path, maxSize = request.maxSize]() -> CZWorker::Completion
    {
        // Another thread ("this" is only for the completion)
        auto cached { Thumbnails::Cached(path, maxSize) };

        return [this, path, maxSize, cached = std::move(cached)]
        {
            const auto it { m_requests.find(path) };

            // Cancelled, or being looked up again (bigger)
            if (it == m_requests.end() || !it->second.lookup || it->second.maxSize != maxSize)
                return;

            it->second.lookup = 0;

            if (cached)
                return decodeThumbnail(path, *cached);

            m_videos.emplace_back(path);
            makeVideos();
        };
    });
}

void Assets::makeVideos() noexcept
{
    while (!m_videos.empty() && Thumbnails::Running() < MaxThumbnailers)
    {
        const std::string path { std::move(m_videos.back()) };
        m_videos.pop_back();
        const auto it { m_requests.find(path) };

        if (it == m_requests.end())
            continue;

        const Int32 maxSize { it->second.maxSize };

        if (Thumbnails::Make(path, it->second.mimeType, maxSize, [this, path, maxSize](const fs::path &made){ videoMade(path, maxSize, made); }))
            m_making.insert(path);
        else
            thumbnailDone(path, nullptr);
    }
}

void Assets::videoMade(const std::string &path, Int32 maxSize, const fs::path &made) noexcept
{
    m_making.erase(path);

    // Unless nobody waits for it anymore (it's in the shared cache for the next time)
    if (const auto it { m_requests.find(path) }; it != m_requests.end())
    {
        if (made.empty())
            thumbnailDone(path, nullptr);
        else if (it->second.maxSize > maxSize)
            lookUpVideo(path); // Asked for bigger meanwhile
        else
            decodeThumbnail(path, made);
    }

    makeVideos();
}

/* ------------------------------------------ Logos ------------------------------------------ */

void Assets::lookUpLogo(const std::string &path) noexcept
{
    ThumbnailRequest &request { m_requests[path] };

    if (request.lookup)
        m_worker->cancel(request.lookup);

    request.lookup = m_worker->run([this, path]() -> CZWorker::Completion
    {
        // Another thread ("this" is only for the completion)
        auto logo { AppImage::Logo(path) };

        return [this, path, logo = std::move(logo)]
        {
            const auto it { m_requests.find(path) };

            // Cancelled
            if (it == m_requests.end() || !it->second.lookup)
                return;

            it->second.lookup = 0;

            if (!logo)
                return thumbnailDone(path, nullptr);

            decodeThumbnail(path, *logo);

            // The AssetBroker had it
            if (!m_requests.contains(path))
                onThumbnailReady.notify(path);
        };
    });
}

void Assets::pruneThumbnails() noexcept
{
    std::erase_if(m_thumbnails, [](const auto &pair){
        std::error_code ec;
        const auto mtime { fs::last_write_time(pair.first, ec) };
        return ec || mtime != pair.second.mtime;
    });
}

/* ----------------------------------- Background pictures ----------------------------------- */

// The same images the lock screen and Launchpad show on a screen of that size (AssetBroker)

std::shared_ptr<ABRequest> Assets::picture(const fs::path &path, SkISize screen, Settings::Fit fit, ABRequest::Callback callback) noexcept
{
    if (path.empty() || screen.isEmpty() || !m_ab)
        return {};

    return m_ab->pictureAsync(path, screen, fit, std::move(callback));
}

std::shared_ptr<RImage> Assets::pictureNow(const fs::path &path, SkISize screen, Settings::Fit fit) noexcept
{
    if (path.empty() || screen.isEmpty() || !m_ab)
        return {};

    return m_ab->picture(path, screen, fit);
}
