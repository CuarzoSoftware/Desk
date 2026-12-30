#ifndef PREVIEWIMAGE_H
#define PREVIEWIMAGE_H

#include <Core/Desk.h>
#include <Nodes/ItemImage.h>
#include <CZ/AssetBroker/ABRequest.h>
#include <CZ/AK/Nodes/AKCanvas.h>
#include <CZ/AK/Nodes/AKContainer.h>
#include <CZ/AK/Nodes/AKImageFrame.h>
#include <memory>

/**
 * @brief A file seen large, centered in the node: the picture itself (never enlarged, its corners
 *        rounded), a video's thumbnail, or the icon of the others.
 *
 * Pictures are decoded in the background for the size they're shown at, and only kept while they're
 * shown (see Assets::preview()). Meanwhile, their thumbnail if there's one.
 */
class PreviewImage final : public AKContainer
{
public:
    enum class Sizing
    {
        Fill, ///< As large as its parent makes it
        Width ///< As wide as its parent makes it, as tall as the image needs
    };

    PreviewImage(Sizing sizing, AKNode *parent = nullptr) noexcept;

    /// Shows @p entry, or its icon if not @p preview.
    void setEntry(const DeskEntry &entry, bool preview) noexcept;

    /// Shows nothing, and lets the image go.
    void clear() noexcept;

    /// Whether @p pos (surface coordinates) is over the image.
    bool imageContains(const SkPoint &pos) const noexcept;

protected:
    void layoutEvent(const CZLayoutEvent &e) override;

private:
    // With rounded corners
    struct Picture final : public AKCanvas
    {
        using AKCanvas::AKCanvas;
        std::shared_ptr<RImage> image;
    protected:
        void draw(SkCanvas &canvas, const SkSize &size) override;
    };

    void updateImage() noexcept;
    void showPicture(std::shared_ptr<RImage> image, bool standIn) noexcept;
    void showIcon(std::shared_ptr<RImage> image) noexcept;
    void place() noexcept;
    Int32 wantedPixels() const noexcept;

    Sizing m_sizing;
    Picture m_picture { this };
    AKImageFrame m_icon { this };
    DeskEntry m_entry;
    bool m_preview { true };
    bool m_standIn { false }; // A thumbnail, until the picture is decoded: as large as it can be
    ItemImage m_image { [this]{ updateImage(); } };
    std::shared_ptr<ABRequest> m_request;
    Int32 m_requestPixels { 0 };
};

#endif // PREVIEWIMAGE_H
