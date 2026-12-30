#include <Nodes/ViewPopUp.h>
#include <CZ/AK/AKTheme.h>
#include <algorithm>
#include <iterator>

ViewPopUp::ViewPopUp(AKNode *parent) noexcept :
    MPopUpButton({ "Grid", "List", "Columns", "Gallery" }, parent)
{
    // The icon in place of the text
    label.setVisible(false);
    icon.insertBefore(&chevron); // Added last: before the chevron
    icon.setPassive();

    onSelected.subscribe(this, [this](size_t){ updateIcon(); });
    updateIcon();
}

void ViewPopUp::setBasic() noexcept
{
    setItems({ "Grid", "List" }, std::min<size_t>(selectedIndex(), 1));
    updateIcon();
}

void ViewPopUp::setView(View view) noexcept
{
    setSelectedIndex(size_t(view) - size_t(View::Icons));
    updateIcon();
}

void ViewPopUp::updateIcon() noexcept
{
    static constexpr const char *Icons[] { "grid_view", "view_list", "view_column", "video_label" };
    icon.setColor(AKTheme::SecondaryLabel);
    icon.setIconFromName(Icons[std::min(selectedIndex(), std::size(Icons) - 1)]);
}
