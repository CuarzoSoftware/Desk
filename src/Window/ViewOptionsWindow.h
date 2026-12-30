#ifndef VIEWOPTIONSWINDOW_H
#define VIEWOPTIONSWINDOW_H

#include <Core/Types.h>
#include <Core/ViewOptions.h>
#include <Core/Settings.h>
#include <CZ/Marco/Roles/MPanelWindow.h>
#include <CZ/Marco/Nodes/MPopUpButton.h>
#include <CZ/Marco/Nodes/MColorWell.h>
#include <CZ/Marco/MFileChooser.h>
#include <CZ/AK/Nodes/AKButton.h>
#include <CZ/AK/Nodes/AKCheckBox.h>
#include <CZ/AK/Nodes/AKFontIcon.h>
#include <CZ/AK/Nodes/AKRadioButton.h>
#include <CZ/AK/Nodes/AKSlider.h>
#include <CZ/AK/Nodes/AKSolidColor.h>
#include <CZ/Core/CZWeak.h>
#include <functional>
#include <string>
#include <vector>

class FolderWindow;

/**
 * @brief The View Options window, like Finder's (⌃J): how the files of the folder window used last
 *        are shown, or the desktop's icons.
 *
 * One for the whole app: it follows the window the user is on (setTarget()), its title is the
 * folder's name. Changes are seen right away.
 *
 * - The desktop: Sort By, icon size, grid spacing, text size, label position, item info and
 *   preview. They're only the desktop's.
 * - A folder as icons: the same and the background (a color or a picture). As a list: icon and
 *   text sizes, the columns shown, relative dates, folder sizes and preview. As a gallery: the
 *   thumbnails' size, names and preview, and whether the details are shown. In all of them,
 *   whether the folder always opens in that view (and the folders in it).
 * - As columns: text size, icons, preview and the preview column. They're every folder's.
 *
 * What's changed for a folder is only for it (not the columns'). Use as Defaults makes it the options
 * of all the folders without their own.
 */
class ViewOptionsWindow final : public MPanelWindow
{
public:
    static constexpr SkScalar Width { 262.f };
    static constexpr SkScalar Padding { 18.f };

    ViewOptionsWindow() noexcept;

    /// The folder window it's about (nullptr: the desktop).
    void setTarget(FolderWindow *window) noexcept;

    /// Folder windows were closed: if it was about one of them, it's about the desktop now.
    void targetsChanged() noexcept;

protected:
    void keyboardKeyEvent(const CZKeyboardKeyEvent &e) override;

private:
    enum class Mode { Desktop, Icons, List, Columns, Gallery };

    // Controls with a line below them (hidden with them)
    struct Section : public AKContainer
    {
        Section(AKNode *parent) noexcept;
        AKSolidColor line;
        AKContainer rows { YGFlexDirectionColumn, false, this };
    };

    // [label][control]
    struct Row : public AKContainer
    {
        Row(const std::string &text, AKNode *parent) noexcept;
        AKText label { "", this };
    };

    // "Icon size: 64 × 64" over a slider between two icons (a small one and a large one)
    struct SliderRow : public AKContainer
    {
        SliderRow(const std::string &text, const char *icon, AKNode *parent) noexcept;

        /// The values it goes through, @p value the current one (or the closest).
        void setValues(const std::vector<Int32> &values, Int32 value) noexcept;

        Row header;
        AKText value { "", &header };
        AKContainer row { YGFlexDirectionRow, false, this };
        AKFontIcon small;
        AKSlider slider { &row };
        AKFontIcon large;

        /// The user chose another value. @p done: released (else still dragging).
        std::function<void(Int32 value, bool done)> onChanged;

    private:
        std::vector<Int32> m_values;
        Int32 m_value { 0 };
    };

    /// The options shown in the controls.
    void refresh() noexcept;

    /// As tall as the controls shown.
    void fit() noexcept;

    /// Changes the options of the icons shown (the desktop's or the folder's).
    void changeIcons(const std::function<void(IconOptions &options)> &change, bool save = true) noexcept;
    void changeIconView(const std::function<void(IconViewOptions &options)> &change, bool save = true) noexcept;
    void changeList(const std::function<void(ListViewOptions &options)> &change) noexcept;
    void changeColumns(const std::function<void(ColumnViewOptions &options)> &change) noexcept;
    void changeGallery(const std::function<void(GalleryViewOptions &options)> &change, bool save = true) noexcept;
    void choosePicture() noexcept;

    CZWeak<FolderWindow> m_window;
    CZListener *m_listener { nullptr }; // Of its onViewChanged
    bool m_desktop { true };
    Mode m_mode { Mode::Desktop };
    MFileChooser m_chooser;

    AKContainer m_body { YGFlexDirectionColumn, false, this };

    Section m_open { &m_body };
    AKCheckBox m_always { "", false, &m_open.rows };
    AKCheckBox m_browse { "", false, &m_open.rows };

    Section m_sort { &m_body };
    Row m_sortRow { "Sort By:", &m_sort.rows };
    MPopUpButton m_sortBy { {}, &m_sortRow };

    Section m_sizes { &m_body };
    SliderRow m_iconSize { "Icon size:", "image", &m_sizes.rows };
    SliderRow m_thumbnailSize { "Thumbnail size:", "image", &m_sizes.rows };
    SliderRow m_gridSpacing { "Grid spacing:", "grid_on", &m_sizes.rows };
    AKRadioButton::Group m_listIconSize;
    Row m_listIconRow { "Icon size:", &m_sizes.rows };
    AKRadioButton m_smallIcons { "Small", m_listIconSize, &m_listIconRow };
    AKRadioButton m_largeIcons { "Large", m_listIconSize, &m_listIconRow };

    Section m_text { &m_body };
    Row m_textRow { "Text size:", &m_text.rows };
    MPopUpButton m_textSize { {}, &m_textRow };
    AKContainer m_label { YGFlexDirectionColumn, false, &m_text.rows };
    Row m_labelTitle { "Label position:", &m_label };
    AKContainer m_labelRow { YGFlexDirectionRow, false, &m_label };
    AKRadioButton::Group m_labelPosition;
    AKRadioButton m_labelBottom { "Bottom", m_labelPosition, &m_labelRow };
    AKRadioButton m_labelRight { "Right", m_labelPosition, &m_labelRow };

    Section m_columns { &m_body };
    Row m_columnsTitle { "Show Columns:", &m_columns.rows };
    AKCheckBox m_dateColumn { "Date Modified", false, &m_columns.rows };
    AKCheckBox m_sizeColumn { "Size", false, &m_columns.rows };
    AKCheckBox m_kindColumn { "Kind", false, &m_columns.rows };

    Section m_show { &m_body };
    AKCheckBox m_relativeDates { "Use relative dates", false, &m_show.rows };
    AKCheckBox m_calculateSizes { "Calculate all sizes", false, &m_show.rows };
    AKCheckBox m_itemInfo { "Show item info", false, &m_show.rows };
    AKCheckBox m_icons { "Show icons", false, &m_show.rows };
    AKCheckBox m_preview { "Show icon preview", false, &m_show.rows };
    AKCheckBox m_previewColumn { "Show preview column", false, &m_show.rows };
    AKCheckBox m_names { "Show filename", false, &m_show.rows };

    Section m_background { &m_body };
    Row m_backgroundTitle { "Background:", &m_background.rows };
    AKRadioButton::Group m_backgroundKind;
    AKRadioButton m_defaultBackground { "Default", m_backgroundKind, &m_background.rows };
    AKContainer m_colorRow { YGFlexDirectionRow, false, &m_background.rows };
    AKRadioButton m_colorBackground { "Color", m_backgroundKind, &m_colorRow };
    MColorWell m_color { SkColors::kWhite, &m_colorRow };
    AKContainer m_pictureRow { YGFlexDirectionRow, false, &m_background.rows };
    AKRadioButton m_pictureBackground { "Picture", m_backgroundKind, &m_pictureRow };
    AKButton m_choosePicture { "Choose…", &m_pictureRow };

    Section m_defaults { &m_body };
    AKButton m_useAsDefaults { "Use as Defaults", &m_defaults.rows };
};

#endif // VIEWOPTIONSWINDOW_H
