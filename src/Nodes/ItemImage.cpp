#include <Nodes/ItemImage.h>
#include <CZ/Ream/RImage.h>

ItemImage::ItemImage(std::function<void()> onReady) noexcept : m_onReady(std::move(onReady))
{
    // Every cell (in view or kept for later), so none keeps waiting for one already decoded
    GetDesk()->assets.onThumbnailReady.subscribe(this, [this](const std::filesystem::path &path){
        // Decoded: not waited for anymore (out of the queue)
        if (m_waiting == path)
            m_waiting.clear();

        if (m_path == path)
            m_onReady();
    });

    GetDesk()->assets.onIconReady.subscribe(this, [this]{
        if (m_waitingIcon)
            m_onReady();
    });
}

ItemImage::~ItemImage() noexcept
{
    cancel();
}

void ItemImage::cancel() noexcept
{
    if (m_waiting.empty())
        return;

    GetDesk()->assets.cancelThumbnail(m_waiting);
    m_waiting.clear();
}

std::shared_ptr<RImage> ItemImage::icon(const DeskEntry &entry) noexcept
{
    auto image { GetDesk()->assets.icon(entry) };
    m_waitingIcon = !image;
    return image;
}

std::shared_ptr<RImage> ItemImage::get(const DeskEntry &entry, Int32 size, bool preview) noexcept
{
    auto &assets { GetDesk()->assets };
    m_isThumbnail = false;
    m_waitingIcon = false;

    const bool logo { Assets::HasLogo(entry.mimeType) };

    // The themed icon, drawn (through the AssetBroker) at the exact size it's shown at
    if ((!preview && !logo) || entry.kind != DeskEntry::Kind::File || entry.launcher || !Assets::HasPreview(entry.mimeType))
    {
        cancel();
        m_path.clear();
        return icon(entry);
    }

    m_path = entry.path;

    // Not already waiting for it (e.g. updated with the same file)
    if (m_waiting != entry.path)
    {
        // Another file now: the previous one isn't needed
        cancel();

        // Twice as large so they stay sharp on HiDPI screens. Of a few sizes: not decoded again at
        // every step while the size is being chosen
        Int32 pixels { 128 };

        while (pixels < size * 2)
            pixels *= 2;

        if (auto thumbnail { assets.thumbnail(entry.path, pixels, entry.mimeType) })
        {
            m_isThumbnail = !logo;
            return thumbnail;
        }

        m_waiting = entry.path;
    }

    // Meanwhile: the smaller one it had, or its icon
    if (auto smaller { assets.cachedThumbnail(entry.path) })
    {
        m_isThumbnail = !logo;
        return smaller;
    }

    return icon(entry);
}
