#include <Nodes/ViewPopUp.h>
#include <CZ/AK/AKTheme.h>

ViewPopUp::ViewPopUp(AKNode *parent) noexcept :
    MPopUpButton({ "Grid", "List" }, parent)
{
    // The icon in place of the text
    label.setVisible(false);
    icon.insertBefore(&chevron); // Added last: before the chevron
    icon.setPassive();

    onSelected.subscribe(this, [this](size_t){ updateIcon(); });
    updateIcon();
}

void ViewPopUp::setListView(bool list) noexcept
{
    setSelectedIndex(list ? 1 : 0);
    updateIcon();
}

void ViewPopUp::updateIcon() noexcept
{
    icon.setColor(AKTheme::SecondaryLabel);
    icon.setIconFromName(selectedIndex() == 1 ? "view_list" : "grid_view");
}
