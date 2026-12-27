#ifndef ICONVIEW_H
#define ICONVIEW_H

#include <Core/Types.h>
#include <CZ/AK/Nodes/AKContainer.h>
#include <CZ/AK/Nodes/AKImageFrame.h>
#include <Core/Assets.h>
#include <memory>

/**
 * @brief An icon (or thumbnail) with a soft drop shadow following its shape, so it stands out on
 *        any background picture.
 *
 * The icon and its shadow are pre-rendered together into one image (Assets::shadowedIcon(): by the
 * AssetBroker, in the background) shown by a plain image frame: no live shadow effect to recompute when repainting. The
 * frame extends past the node by the shadow's margin (a percentage of the node, so it follows any
 * size the node is given).
 */
class IconView final : public AKContainer
{
public:
    /// @p shadow: one of Assets' shadows (kept by reference).
    IconView(AKNode *parent = nullptr, const ABShadow &shadow = Assets::DesktopShadow) noexcept;

    /**
     * @brief The icon shown.
     *
     * Its image with the shadow may take a moment, @p sameItem says what's shown meanwhile: the
     * previous one if both are of the same item (e.g. a larger thumbnail), else nothing.
     */
    void setImage(std::shared_ptr<RImage> image, bool sameItem = false) noexcept;

    /// The image is always there at once, drawn by the GPU from the icon as it is (see
    /// Assets::shadowedIconNow()): for what can't be empty for a moment, e.g. a drag starting.
    void setImmediate(bool immediate) noexcept;

    /// The icon itself (without the shadow).
    std::shared_ptr<RImage> image() const noexcept { return m_image; }

    void setOpacity(SkScalar opacity) noexcept { frame.setOpacity(opacity); }

    AKImageFrame frame { this };

private:
    const ABShadow &m_shadow;
    std::shared_ptr<RImage> m_image;
    bool m_immediate { false };
};

#endif // ICONVIEW_H
