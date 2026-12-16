#include <Nodes/OpenZoom.h>
#include <CZ/Core/CZEase.h>

OpenZoom::OpenZoom(MSurface &parent, std::shared_ptr<RImage> image, const SkRect &from) noexcept :
    MFlyingSurface(&parent),
    m_from(from),
    m_anim(DESK_OPEN_ZOOM_MS,
        [this](CZAnimation *a){ step(a->value()); },
        [this](CZAnimation*){ finish(); })
{
    // Relative to the window's content: kept over it if the decoration margins change
    setCoordinatesOrigin(CoordinatesOrigin::ParentContent);
    const SkIRect margins { parent.decorationMargins() };
    m_from.offset(-margins.fLeft, -margins.fTop);

    m_frame.setPassive();
    m_frame.setSizeMode(AKImageFrame::SizeMode::Contain); // Thumbnails keep their aspect, centered like in their cell
    m_frame.layout().setWidthPercent(100.f);
    m_frame.layout().setHeightPercent(100.f);
    m_frame.setImage(std::move(image));

    // Made last: above the window and its other subsurfaces
    step(0.0);
    setMapped(true);
    m_anim.start();
}

OpenZoom::~OpenZoom() noexcept
{
    m_anim.pause();
}

void OpenZoom::step(Float64 progress) noexcept
{
    // Larger in place (around its center), fading out: like the desktop's (see Background::animateOpening())
    const SkScalar e { SkScalar(CZEase::OutCubic(progress)) };
    const SkScalar s { 1.f + (DESK_OPEN_ZOOM_SCALE - 1.f) * e };
    const SkScalar w { m_from.width() * s }, h { m_from.height() * s };
    setRect(SkRect::MakeXYWH(m_from.centerX() - w * 0.5f, m_from.centerY() - h * 0.5f, w, h));

    // Fading out fast: mostly gone early, while still growing ((1 - t)^3)
    const SkScalar left { 1.f - SkScalar(progress) };
    m_frame.setOpacity(left * left * left);
}
