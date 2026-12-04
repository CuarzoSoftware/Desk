#ifndef OPENZOOM_H
#define OPENZOOM_H

#include <Core/Types.h>
#include <CZ/Marco/Roles/MSubsurface.h>
#include <CZ/AK/Nodes/AKImageFrame.h>
#include <CZ/Core/CZLinearAnimation.h>
#include <memory>

namespace CZ { class RImage; }

/**
 * @brief A file or app opened from a folder window: its icon grows in place while fading out, like
 *        the desktop's (see Background::animateOpening()).
 *
 * A subsurface of the window, so it isn't clipped by it (the icon grows DESK_OPEN_ZOOM_SCALE times
 * its size, past the window's edges). It starts as soon as it's made, then unmaps itself: its owner
 * destroys it later (see finished()).
 *
 * It's placed relative to the window's content (MSubsurface::CoordinatesOrigin::ParentContent), which
 * moves within its surface when the decoration margins change (e.g. the shadow shrinks when the
 * window is deactivated, like when the app opened takes over): Marco keeps it over the content.
 */
class OpenZoom final : public MSubsurface
{
public:
    /// @p from: where the icon is, in @p parent's surface coordinates.
    OpenZoom(MSurface &parent, std::shared_ptr<RImage> image, const SkRect &from) noexcept;
    ~OpenZoom() noexcept;

    /// The animation ended (it's unmapped).
    bool finished() const noexcept { return m_finished; }

private:
    void step(Float64 progress) noexcept;
    AKImageFrame m_frame { this };
    SkRect m_from; // Relative to the parent's content
    bool m_finished { false };
    CZLinearAnimation m_anim;
};

#endif // OPENZOOM_H
