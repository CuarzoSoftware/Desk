#ifndef VIEWPOPUP_H
#define VIEWPOPUP_H

#include <Core/Types.h>
#include <Core/ViewOptions.h>
#include <CZ/Marco/Nodes/MPopUpButton.h>

/**
 * @brief The drop-down of a folder window's toolbar that switches how the files are shown.
 *
 * [icon of the view][up/down chevrons]
 *
 * A pop-up button like the settings' ones (e.g. Sound's Alert Sound), whose menu lists "Grid", "List",
 * "Columns" and "Gallery", but it shows the chosen one's icon instead of its name.
 */
class ViewPopUp final : public MPopUpButton
{
public:
    using View = FolderOptions::View;
    ViewPopUp(AKNode *parent = nullptr) noexcept;

    /// Only "Grid" and "List" (file choosers).
    void setBasic() noexcept;

    /// Shows @p view as chosen, without emitting onSelected.
    void setView(View view) noexcept;

    /// The one at @p index, as given by onSelected.
    static View ViewAt(size_t index) noexcept { return View(size_t(View::Icons) + index); }

    AKFontIcon icon { "grid_view", 16, this };

private:
    void updateIcon() noexcept;
};

#endif // VIEWPOPUP_H
