#ifndef ITEMIMAGE_H
#define ITEMIMAGE_H

#include <Core/Desk.h>
#include <CZ/Core/CZObject.h>
#include <filesystem>
#include <functional>
#include <memory>

/**
 * @brief The image of a file in a folder window: its icon, or the thumbnail of a picture or video
 *        (decoded in the background, see Assets::thumbnail()).
 *
 * For cells reused while scrolling: showing another file, the previous one's thumbnail isn't
 * decoded if nobody else waits for it.
 */
class ItemImage final : public CZ::CZObject
{
public:
    /// @p onReady: the thumbnail or icon is ready, get() returns it.
    ItemImage(std::function<void()> onReady) noexcept;
    ~ItemImage() noexcept;

    /// The image of @p entry, @p size points wide. A thumbnail not decoded yet: its icon meanwhile
    /// (nullptr while that one is being loaded too).
    std::shared_ptr<CZ::RImage> get(const DeskEntry &entry, Int32 size, bool preview) noexcept;

    /// Whether the last one returned is a thumbnail (not the logo of an app, shown like an icon).
    bool isThumbnail() const noexcept { return m_isThumbnail; }

private:
    void cancel() noexcept;
    std::shared_ptr<CZ::RImage> icon(const DeskEntry &entry) noexcept;
    std::function<void()> m_onReady;
    std::filesystem::path m_path;    // The file shown, if it has a thumbnail
    std::filesystem::path m_waiting; // Requested, not ready yet
    bool m_isThumbnail { false };
    bool m_waitingIcon { false };
};

#endif // ITEMIMAGE_H
