#include <Surfaces/ContextMenu.h>
#include <CZ/Core/Events/CZPointerButtonEvent.h>

ContextMenu::ContextMenu() noexcept = default;

void ContextMenu::open(MSurface &parent, const SkIPoint &pos, const CZPointerButtonEvent &event, const Builder &build) noexcept
{
    setMapped(false);
    clear();
    build(*this);
    popupAt(parent, SkPoint::Make(pos.x(), pos.y()), &event);
}
