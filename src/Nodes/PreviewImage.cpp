#include <Nodes/PreviewImage.h>
#include <CZ/AssetBroker/ABCore.h>
#include <CZ/Core/Events/CZLayoutEvent.h>
#include <CZ/Ream/RImage.h>
#include <CZ/skia/core/SkCanvas.h>
#include <CZ/skia/core/SkImage.h>
#include <CZ/skia/core/SkRRect.h>
#include <algorithm>
#include <cmath>

static constexpr SkScalar CornerRadius { 5.f };
static constexpr SkScalar IconMax { 256.f }; // Icons aren't shown larger

PreviewImage::PreviewImage(Sizing sizing, AKNode *parent) noexcept : AKContainer(YGFlexDirectionColumn, true, parent), m_sizing(sizing)
{
    for (AKNode *node : { static_cast<AKNode*>(&m_picture), static_cast<AKNode*>(&m_icon) })
    {
        node->setPassive();
        node->setVisible(false);
        node->layout().setPositionType(YGPositionTypeAbsolute);
    }

    m_icon.setSizeMode(AKImageFrame::SizeMode::Contain);
}

void PreviewImage::Picture::draw(SkCanvas &canvas, const SkSize &size)
{
    const auto skImage { image ? image->skImage() : nullptr };

    if (!skImage)
    {
        setInvisible();
        return;
    }

    canvas.clipRRect(SkRRect::MakeRectXY(SkRect::MakeSize(size), CornerRadius, CornerRadius), true);
    canvas.drawImageRect(skImage, SkRect::MakeSize(size), SkSamplingOptions(SkFilterMode::kLinear));

    if (skImage->isOpaque())
        setOpaque(CornerRadius);
}

void PreviewImage::setEntry(const DeskEntry &entry, bool preview) noexcept
{
    const bool same { entry.path == m_entry.path && entry.modified == m_entry.modified && entry.mimeType == m_entry.mimeType && preview == m_preview };

    if (same)
        return;

    m_entry = entry;
    m_preview = preview;
    m_request.reset();
    m_requestPixels = 0;
    updateImage();
}

void PreviewImage::clear() noexcept
{
    m_entry = {};
    m_request.reset();
    m_requestPixels = 0;
    m_picture.image.reset();
    m_picture.setVisible(false);
    m_icon.setImage(nullptr);
    m_icon.setVisible(false);
}

bool PreviewImage::imageContains(const SkPoint &pos) const noexcept
{
    const AKNode &shown { m_picture.visible() ? static_cast<const AKNode&>(m_picture) : m_icon };
    return shown.visible() && SkRect::Make(shown.worldRect()).contains(pos.x(), pos.y());
}

Int32 PreviewImage::wantedPixels() const noexcept
{
    const SkScalar width { layout().calculatedWidth() };
    const SkScalar side { m_sizing == Sizing::Width ? width : std::max(width, layout().calculatedHeight()) };

    // Of a few sizes: not decoded again at every step while the window is resized
    Int32 pixels { 512 };

    while (pixels < 4096 && pixels < side * std::max(1, scale()))
        pixels *= 2;

    return pixels;
}

void PreviewImage::updateImage() noexcept
{
    // Not laid out yet, its size is NaN (see layoutEvent())
    if (m_entry.path.empty() || !(layout().calculatedWidth() > 0.f))
        return;

    auto &assets { GetDesk()->assets };

    if (m_preview && m_entry.kind == DeskEntry::Kind::File && !m_entry.launcher && Assets::HasThumbnail(m_entry.mimeType))
    {
        if (const Int32 pixels { wantedPixels() }; pixels > m_requestPixels)
        {
            const bool first { m_requestPixels == 0 };
            m_requestPixels = pixels;
            m_request = assets.preview(m_entry.path, pixels, [this](std::shared_ptr<RImage> image, ABError){
                if (image)
                    showPicture(std::move(image), false);
                else
                    showIcon(m_image.get(m_entry, Int32(IconMax), false)); // It can't be read
            });

            if (m_request && m_request->image())
                showPicture(m_request->image(), false);
            else if (auto thumbnail { first ? assets.cachedThumbnail(m_entry.path) : nullptr })
                showPicture(std::move(thumbnail), true);
            else if (first)
                m_picture.setVisible(false), m_icon.setVisible(false);
        }
        else if (m_icon.visible())
            showIcon(m_image.get(m_entry, Int32(IconMax), false)); // Its icon is ready

        return;
    }

    auto image { m_image.get(m_entry, Int32(IconMax), m_preview) };

    if (image && m_image.isThumbnail())
        showPicture(std::move(image), false);
    else
        showIcon(std::move(image));
}

void PreviewImage::showPicture(std::shared_ptr<RImage> image, bool standIn) noexcept
{
    m_standIn = standIn;
    m_picture.image = std::move(image);
    m_picture.redraw();
    m_picture.setVisible(true);
    m_icon.setVisible(false);
    place();
}

void PreviewImage::showIcon(std::shared_ptr<RImage> image) noexcept
{
    m_picture.setVisible(false);
    m_picture.image.reset();
    m_icon.setVisible(true);

    if (image)
        m_icon.setAsyncImageProvider(ABCore::AsyncSizedProvider(image));
    else
        m_icon.setImage(nullptr); // Being loaded (see ItemImage)

    place();
}

void PreviewImage::place() noexcept
{
    const bool picture { m_picture.visible() && m_picture.image };
    const SkScalar width { layout().calculatedWidth() };
    SkSize size { IconMax, IconMax };
    SkScalar maxHeight { layout().calculatedHeight() };

    if (picture)
    {
        const SkScalar pixel { 1.f / SkScalar(std::max(1, scale())) };
        size = SkSize::Make(m_picture.image->size().width() * pixel, m_picture.image->size().height() * pixel);

        if (m_standIn)
            size = SkSize::Make(size.width() * 100.f, size.height() * 100.f);
    }

    // Tall ones don't take the whole pane
    if (m_sizing == Sizing::Width)
        maxHeight = picture ? width * 1.3f : std::min(width, 160.f);

    if (!(width > 0.f) || !(maxHeight > 0.f) || size.isEmpty())
        return;

    const SkScalar fit { std::min({ 1.f, width / size.width(), maxHeight / size.height() }) };
    size = SkSize::Make(std::max(1.f, std::round(size.width() * fit)), std::max(1.f, std::round(size.height() * fit)));

    if (m_sizing == Sizing::Width)
    {
        layout().setHeight(size.height());
        maxHeight = size.height();
    }

    AKNode &node { picture ? static_cast<AKNode&>(m_picture) : m_icon };
    node.layout().setWidth(size.width());
    node.layout().setHeight(size.height());
    node.layout().setPosition(YGEdgeLeft, std::floor((width - size.width()) / 2.f));
    node.layout().setPosition(YGEdgeTop, std::floor((maxHeight - size.height()) / 2.f));
}

void PreviewImage::layoutEvent(const CZLayoutEvent &e)
{
    AKContainer::layoutEvent(e);

    if (e.changes.has(CZLayoutChangeSize) || e.changes.has(CZLayoutChangeScale))
    {
        // Shown for the first time, or larger now
        if (!m_picture.visible() || m_requestPixels > 0)
            updateImage();

        place();
    }
}
