#include <Core/Assets.h>
#include <Core/Desk.h>
#include <Core/Log.h>
#include <Core/Thumbnails.h>
#include <CZ/Ream/RCore.h>
#include <CZ/Ream/RDevice.h>
#include <CZ/Ream/RImage.h>
#include <CZ/Marco/MScreen.h>
#include <CZ/skia/effects/SkImageFilters.h>
#include <CZ/Ream/RPass.h>
#include <CZ/Ream/RSurface.h>
#include <CZ/XDG/XDGKit.h>
#include <CZ/AssetBroker/ABCore.h>
#include <CZ/XDG/XDGDesktopEntry.h>
#include <CZ/XDG/XDGMimeDatabase.h>
#include <CZ/skia/codec/SkCodec.h>
#include <CZ/skia/codec/SkEncodedOrigin.h>
#include <CZ/skia/core/SkBitmap.h>
#include <CZ/skia/core/SkCanvas.h>
#include <CZ/skia/core/SkData.h>
#include <CZ/skia/core/SkImage.h>
#include <CZ/skia/core/SkPixelRef.h>
#include <CZ/skia/core/SkSamplingOptions.h>
#include <drm_fourcc.h>
#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace fs = std::filesystem;

void Assets::init() noexcept
{
    m_thumbnailTimer = std::make_unique<CZTimer>([this](CZTimer *){ processThumbnailQueue(); });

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
        Log(CZError, CZLN, "Failed to create the ABCore: icons won't load");

    auto ream { RCore::Get() };
    const auto &formats { ream->mainDevice()->textureFormats().formats() };
    auto fmt { formats.find(DRM_FORMAT_ABGR8888) };

    if (fmt != formats.end())
        m_format = *fmt;
    else
        Log(CZError, CZLN, "ABGR8888 isn't a texture format of the main device: pictures won't load");
}

/* ------------------------------------------ Icons ------------------------------------------ */

ABIconKey Assets::iconKey(std::vector<std::string> names) noexcept
{
    ABIconKey key;
    key.names = std::move(names);
    key.size = DESK_ICON_LOAD_SIZE;
    key.themes = { DESK_ICON_THEME, "" };
    return key;
}

std::shared_ptr<RImage> Assets::sized(const std::shared_ptr<RImage> &icon, Int32 pixels, Int32 scale) noexcept
{
    CZ_UNUSED(scale) // pixels are already physical: the same artwork for every scale

    if (!icon || !m_ab)
        return icon;

    auto src { m_sources.find(icon.get()) };

    if (src == m_sources.end() || src->second.image.expired())
        return icon;

    // Same lookup (so an SVG is rendered again from the same file: other sizes of a theme may be
    // different artwork, e.g. padded for panels), fitted in the new size. Shared and cached by the
    // ABCore (and the service).
    auto image { m_ab->icon(src->second.key, { std::max(1, pixels), std::max(1, pixels) }) };
    return image ? image : icon;
}

std::shared_ptr<RImage> Assets::themedIcon(const std::vector<std::string> &names) noexcept
{
    std::string cacheKey;

    for (const auto &name : names)
        cacheKey.append(name).push_back('\n');

    if (auto it { m_icons.find(cacheKey) }; it != m_icons.end())
        return it->second;

    // One lookup with fallbacks (cached, including misses)
    std::shared_ptr<RImage> image;

    if (m_ab)
    {
        const auto key { iconKey(names) };
        image = m_ab->icon(key, { DESK_ICON_LOAD_SIZE, DESK_ICON_LOAD_SIZE });

        if (image)
        {
            std::erase_if(m_sources, [](const auto &pair){ return pair.second.image.expired(); });
            m_sources[image.get()] = { image, key };
        }
    }

    m_icons[cacheKey] = image;
    return image;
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

    auto image { themedIcon(names) };

    if (!image)
        Log(CZWarning, CZLN, "No icon found for {} ({})", entry.name, entry.mimeType);

    return image;
}

std::shared_ptr<RImage> Assets::openFolderIcon() noexcept
{
    return themedIcon({ "folder-drag-accept", "folder-open" });
}

/* ---------------------------------------- Pictures ----------------------------------------- */

// Their blur and offset are fractions of the icon size (they keep their look at any size)
const ABShadow Assets::DesktopShadow { 0, DESK_ICON_SHADOW_RADIUS / DESK_ICON_SIZE_DEFAULT,
    0.f, DESK_ICON_SHADOW_OFFSET_Y / float(DESK_ICON_SIZE_DEFAULT), DESK_ICON_SHADOW_COLOR };

const ABShadow Assets::WindowShadow { 0, DESK_WINDOW_ICON_SHADOW_RADIUS / DESK_WINDOW_ICON_SIZE,
    0.f, DESK_WINDOW_ICON_SHADOW_OFFSET_Y / DESK_WINDOW_ICON_SIZE, DESK_WINDOW_ICON_SHADOW_COLOR };

std::shared_ptr<RImage> Assets::shadowedIcon(const std::shared_ptr<RImage> &icon, Int32 pixels, Int32 scale, const ABShadow &shadow) noexcept
{
    CZ_UNUSED(scale) // pixels are already physical: the same artwork for every scale

    if (!icon)
        return {};

    pixels = std::max(pixels, 8);

    // The image covers the icon plus the shadow's room on each side (whole pixels: the icon stays
    // on the pixel grid when drawn 1:1)
    ABShadow padded { shadow };
    padded.padding = ABShadow::PaddingFor(pixels, ShadowMargin(shadow));
    const Int32 size { std::max(1, pixels - 2 * padded.padding) };

    // Themed icons: drawn with their shadow by the AssetBroker, from their file at the exact size
    if (m_ab)
        if (auto src { m_sources.find(icon.get()) }; src != m_sources.end() && !src->second.image.expired())
            if (auto image { m_ab->icon(src->second.key, { pixels, pixels }, nullptr, &padded) })
                return image;

    // Thumbnails (decoded here)
    if (auto it { m_shadowed.find({ icon.get(), pixels, scale, &shadow }) }; it != m_shadowed.end() && !it->second.icon.expired())
        return it->second.image;

    std::erase_if(m_shadowed, [](const auto &pair){ return pair.second.icon.expired(); });

    const SkScalar margin { SkScalar(padded.padding) };
    const SkScalar sigma { shadow.radius * size / 3.f };
    const SkScalar dx { shadow.offsetX * size }, dy { shadow.offsetY * size };

    // Pictures at least as large as the icon: resampled once, with a cubic filter
    auto source { icon->skImage() };
    auto surface { source ? RSurface::Make(SkISize::Make(pixels, pixels), 1, true) : nullptr };

    if (!surface)
        return icon;

    {
        auto pass { surface->beginPass(RPassCap_SkCanvas) };
        SkCanvas *c { pass->getCanvas() };
        c->clear(SK_ColorTRANSPARENT);

        // Contained and centered in the icon square (keeping the aspect ratio).
        const SkScalar s { std::min(SkScalar(size) / source->width(), SkScalar(size) / source->height()) };
        const SkRect dst { SkRect::MakeXYWH(margin + (size - source->width() * s) / 2.f, margin + (size - source->height() * s) / 2.f,
                                            source->width() * s, source->height() * s) };

        SkPaint paint;
        paint.setAntiAlias(true);
        paint.setImageFilter(SkImageFilters::DropShadow(dx, dy, sigma, sigma, shadow.color, nullptr));
        c->drawImageRect(source, SkRect::MakeIWH(source->width(), source->height()), dst,
                         SkSamplingOptions(SkCubicResampler::Mitchell()), &paint, SkCanvas::kFast_SrcRectConstraint);
    }

    auto image { surface->image() };
    m_shadowed[{ icon.get(), pixels, scale, &shadow }] = { icon, image };
    return image;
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
    return HasThumbnail(mimeType) || (mimeType.starts_with("video/") && Thumbnails::CanMake(mimeType));
}

std::shared_ptr<RImage> Assets::decode(const fs::path &path, const std::function<SkISize(SkISize)> &sizeFor) noexcept
{
    if (m_format.format() == 0)
        return {};

    auto data { SkData::MakeFromFileName(path.c_str()) };

    if (!data)
        return {};

    auto codec { SkCodec::MakeFromData(data) };

    if (!codec)
        return {};

    const SkEncodedOrigin origin { codec->getOrigin() };
    const bool swapped { SkEncodedOriginSwapsWidthHeight(origin) };
    const SkISize encoded { codec->dimensions() };
    const SkISize oriented { swapped ? SkISize::Make(encoded.height(), encoded.width()) : encoded };
    const SkISize target { sizeFor(oriented) };

    if (target.isEmpty())
        return {};

    // Let the codec downscale while decoding when it can (JPEG does 1/2, 1/4, 1/8), staying at
    // least as big as the target.
    const float ratio { std::max(float(target.width()) / oriented.width(), float(target.height()) / oriented.height()) };
    SkISize decodeSize { encoded };

    if (ratio < 1.f)
    {
        const SkISize scaled { codec->getScaledDimensions(ratio) };
        const SkISize scaledOriented { swapped ? SkISize::Make(scaled.height(), scaled.width()) : scaled };

        if (scaledOriented.width() >= target.width() && scaledOriented.height() >= target.height())
            decodeSize = scaled;
    }

    SkBitmap decoded;

    if (!decoded.tryAllocPixels(codec->getInfo().makeDimensions(decodeSize).makeColorType(kRGBA_8888_SkColorType).makeAlphaType(kPremul_SkAlphaType)))
        return {};

    const auto result { codec->getPixels(decoded.pixmap()) };

    if (result != SkCodec::kSuccess && result != SkCodec::kIncompleteInput && result != SkCodec::kErrorInInput)
        return {};

    // Orient and scale with mipmapped linear filtering (smooth downscaling).
    SkBitmap final;

    if (!final.tryAllocPixels(SkImageInfo::Make(target, kRGBA_8888_SkColorType, kPremul_SkAlphaType)))
        return {};

    SkCanvas canvas { final };
    canvas.clear(SK_ColorTRANSPARENT);
    canvas.scale(float(target.width()) / oriented.width(), float(target.height()) / oriented.height());

    if (origin != kDefault_SkEncodedOrigin)
    {
        // Maps the encoded image to the oriented space (at the encoded resolution).
        canvas.concat(SkEncodedOriginToMatrix(origin, encoded.width(), encoded.height()));
    }

    canvas.scale(float(encoded.width()) / decodeSize.width(), float(encoded.height()) / decodeSize.height());

    auto image { decoded.asImage() };
    canvas.drawImage(image.get(), 0.f, 0.f, SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear));

    RPixelBufferInfo info {};
    info.pixels = static_cast<UInt8*>(final.getPixels());
    info.stride = UInt32(final.rowBytes());
    info.format = m_format.format();
    info.size = target;
    return RImage::MakeFromPixels(info, m_format);
}

std::shared_ptr<RImage> Assets::thumbnail(const fs::path &path, Int32 maxSize, const std::string &mimeType) noexcept
{
    std::error_code ec;
    const auto mtime { fs::last_write_time(path, ec) };

    if (auto it { m_thumbnails.find(path.string()) }; it != m_thumbnails.end() && it->second.mtime == mtime && it->second.maxSize >= maxSize)
        return it->second.image;

    // Requested again: it moves to the back (decoded first), one more waiting for it
    const auto it { std::find_if(m_thumbnailQueue.begin(), m_thumbnailQueue.end(), [&](const auto &q){ return q.path == path; }) };
    ThumbnailRequest request { path, maxSize, 1, mimeType };

    if (it != m_thumbnailQueue.end())
    {
        request.maxSize = std::max(maxSize, it->maxSize);
        request.waiting = it->waiting + 1;
        m_thumbnailQueue.erase(it);
    }

    m_thumbnailQueue.emplace_back(std::move(request));

    if (m_thumbnailTimer)
        m_thumbnailTimer->start(0);

    return {};
}

void Assets::cancelThumbnail(const fs::path &path) noexcept
{
    const auto it { std::find_if(m_thumbnailQueue.begin(), m_thumbnailQueue.end(), [&](const auto &q){ return q.path == path; }) };

    if (it != m_thumbnailQueue.end() && --it->waiting == 0)
        m_thumbnailQueue.erase(it);
}

static std::function<SkISize(SkISize)> Fit(Int32 maxSize) noexcept
{
    return [maxSize](SkISize src) {
        const float s { std::min(1.f, float(maxSize) / float(std::max(src.width(), src.height()))) };
        return SkISize::Make(std::max(1, Int32(std::lround(src.width() * s))), std::max(1, Int32(std::lround(src.height() * s))));
    };
}

// Thumbnailers running at once (each decodes a video: they're heavy)
static constexpr int MaxThumbnailers { 2 };

void Assets::processThumbnailQueue() noexcept
{
    if (m_thumbnailQueue.empty())
        return;

    // The latest request first (what's in view now): a video that has to wait for a thumbnailer
    // lets older ones go first
    auto it { m_thumbnailQueue.end() };

    for (auto q { m_thumbnailQueue.rbegin() }; q != m_thumbnailQueue.rend(); q++)
    {
        const bool made { !q->mimeType.empty() && !HasThumbnail(q->mimeType) };

        if (made && m_making.contains(q->path.string()))
            continue; // Shown once made (see thumbnailMade())

        if (made && Thumbnails::Running() >= MaxThumbnailers && !Thumbnails::Cached(q->path, q->maxSize))
            continue;

        it = std::prev(q.base());
        break;
    }

    // Waiting for thumbnailers (processed again once one is done)
    if (it == m_thumbnailQueue.end())
        return;

    const fs::path path { it->path };
    const Int32 maxSize { it->maxSize };
    const std::string mimeType { it->mimeType };
    m_thumbnailQueue.erase(it);

    std::error_code ec;
    Thumbnail &thumb { m_thumbnails[path.string()] };
    thumb.mtime = fs::last_write_time(path, ec);
    thumb.maxSize = maxSize;
    thumb.image.reset();

    if (!mimeType.empty() && !HasThumbnail(mimeType))
    {
        // The shared cache's, else its thumbnailer makes it
        if (const auto cached { Thumbnails::Cached(path, maxSize) })
            thumb.image = decode(*cached, Fit(maxSize));
        else if (Thumbnails::Make(path, mimeType, maxSize, [this, path, maxSize](const fs::path &made){ thumbnailMade(path, maxSize, made); }))
        {
            m_making[path.string()] = maxSize;
            m_thumbnails.erase(path.string()); // Not known until made

            if (!m_thumbnailQueue.empty())
                m_thumbnailTimer->start(0);

            return;
        }
    }
    else
    {
        const auto bytes { fs::file_size(path, ec) };

        if (!ec && bytes <= UInt64(DESK_THUMBNAIL_MAX_MB) * 1024 * 1024)
            thumb.image = decode(path, Fit(maxSize));
    }

    thumb.failed = !thumb.image;

    // Failed ones are kept (as nullptr) so the item shows its icon and doesn't retry.
    onThumbnailReady.notify(path);

    if (!m_thumbnailQueue.empty())
        m_thumbnailTimer->start(0);
}

void Assets::thumbnailMade(const fs::path &path, Int32 maxSize, const fs::path &made) noexcept
{
    m_making.erase(path.string());

    std::error_code ec;
    Thumbnail &thumb { m_thumbnails[path.string()] };
    thumb.mtime = fs::last_write_time(path, ec);
    thumb.maxSize = maxSize;
    thumb.image = made.empty() ? nullptr : decode(made, Fit(maxSize));
    thumb.failed = !thumb.image; // Kept: the item shows its icon and doesn't retry

    // Asked for again while it was being made (unless bigger)
    std::erase_if(m_thumbnailQueue, [&](const auto &q){ return q.path == path && q.maxSize <= maxSize; });
    onThumbnailReady.notify(path);

    // Videos waiting for a thumbnailer
    if (!m_thumbnailQueue.empty() && m_thumbnailTimer)
        m_thumbnailTimer->start(0);
}

void Assets::pruneThumbnails() noexcept
{
    std::erase_if(m_thumbnails, [](const auto &pair){
        std::error_code ec;
        const auto mtime { fs::last_write_time(pair.first, ec) };
        return ec || mtime != pair.second.mtime;
    });
}

std::shared_ptr<RImage> Assets::picture(const fs::path &path, SkISize screen, Settings::Fit fit) noexcept
{
    if (path.empty() || screen.isEmpty())
        return {};

    std::error_code ec;
    const auto mtime { fs::last_write_time(path, ec) };
    const std::string key { path.string() + "|" + std::to_string(screen.width()) + "x" + std::to_string(screen.height()) +
        "|" + std::to_string(int(fit)) + "|" + std::to_string(mtime.time_since_epoch().count()) };

    for (const auto &p : m_pictures)
        if (p.key == key)
            return p.image;

    auto image { decode(path, [screen, fit](SkISize src) {
        // The size it covers/fits the screen at, never upscaled (the frame scales it up).
        float s;

        if (fit == Settings::Fit::Fill)
            return SkISize::Make(std::min(src.width(), screen.width()), std::min(src.height(), screen.height()));
        else if (fit == Settings::Fit::Cover)
            s = std::max(float(screen.width()) / src.width(), float(screen.height()) / src.height());
        else
            s = std::min(float(screen.width()) / src.width(), float(screen.height()) / src.height());

        s = std::min(s, 1.f);
        return SkISize::Make(std::max(1, Int32(std::ceil(src.width() * s))), std::max(1, Int32(std::ceil(src.height() * s))));
    }) };

    // SVG (or anything the codecs don't know): Ream renders it at the screen size.
    if (!image && m_format.format() != 0)
        image = RImage::LoadFile(path, m_format, screen);

    if (!image)
        Log(CZError, CZLN, "Can't load the background picture {}", path.string());

    m_pictures.push_back({ key, image });

    if (m_pictures.size() > 4)
        m_pictures.erase(m_pictures.begin());

    return image;
}
