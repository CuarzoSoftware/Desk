#include <Nodes/IconView.h>
#include <Core/Desk.h>
#include <utility>

IconView::IconView(AKNode *parent, const ABShadow &shadow) noexcept :
    AKContainer(YGFlexDirectionColumn, false, parent),
    m_shadow(shadow)
{
    setPassive();
    frame.setPassive();

    // The pre-rendered image covers the icon plus the shadow margin around it (as a fraction of the
    // icon size, see Assets::shadowedIcon()).
    const float margin { 100.f * Assets::ShadowMargin(m_shadow) };
    frame.setSizeMode(AKImageFrame::SizeMode::Fill);
    frame.layout().setPositionType(YGPositionTypeAbsolute);
    frame.layout().positionPercent(YGEdgeLeft, -margin);
    frame.layout().positionPercent(YGEdgeTop, -margin);
    frame.layout().setWidthPercent(100.f + 2.f * margin);
    frame.layout().setHeightPercent(100.f + 2.f * margin);
}

void IconView::setImage(std::shared_ptr<RImage> image, bool sameItem) noexcept
{
    if (m_image == image)
        return;

    m_image = image;

    // Rendered for the size it's drawn at on each screen (the frame includes the shadow margin).
    if (!image)
        frame.setImage(nullptr);
    else if (m_immediate)
        frame.setImageProvider([this, image](Int32 pixels, Int32){ return GetDesk()->assets.shadowedIconNow(image, pixels, m_shadow); });
    else
        frame.setAsyncImageProvider([this, image](Int32 pixels, Int32, std::function<void(std::shared_ptr<RImage>)> done) -> std::shared_ptr<void>
        {
            auto request { GetDesk()->assets.shadowedIcon(image, pixels, m_shadow, [done](std::shared_ptr<RImage> shadowed, ABError){ done(std::move(shadowed)); }) };

            if (!request)
                done(image);
            else if (request->image() || !request->pending())
                done(request->image());

            return request;
        }, sameItem);
}

void IconView::setImmediate(bool immediate) noexcept
{
    if (m_immediate == immediate)
        return;

    m_immediate = immediate;
    setImage(std::exchange(m_image, nullptr), true);
}
