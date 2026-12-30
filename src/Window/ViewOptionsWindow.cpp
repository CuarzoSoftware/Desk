#include <Window/ViewOptionsWindow.h>
#include <Window/FolderWindow.h>
#include <Core/Desk.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/Core/CZKeymap.h>
#include <CZ/Core/Events/CZKeyboardKeyEvent.h>
#include <linux/input-event-codes.h>
#include <algorithm>
#include <cmath>
#include <iterator>

namespace fs = std::filesystem;
using BackgroundKind = IconViewOptions::Background;

// Sort By, in the order they're listed
static constexpr DeskSortColumn FolderSorts[] { DeskSortColumn::Name, DeskSortColumn::Kind, DeskSortColumn::Date, DeskSortColumn::Size };
static constexpr Settings::SortBy DesktopSorts[] { Settings::SortBy::Custom, Settings::SortBy::Name, Settings::SortBy::Kind, Settings::SortBy::Size };

template<class T, size_t N>
static size_t IndexOf(const T (&values)[N], T value) noexcept
{
    const auto it { std::find(std::begin(values), std::end(values), value) };
    return it == std::end(values) ? AKPopUpButton::None : size_t(it - std::begin(values));
}

/* ---------------------------------------- Controls ---------------------------------------- */

ViewOptionsWindow::Section::Section(AKNode *parent) noexcept :
    AKContainer(YGFlexDirectionColumn, false, parent),
    line(AKTheme::Separator, this)
{
    layout().setFlexShrink(0.f);
    line.setPassive();
    line.layout().setHeight(1.f);
    line.layout().setMargin(YGEdgeHorizontal, Padding - 6.f);
    rows.layout().setPadding(YGEdgeHorizontal, Padding);
    rows.layout().setPadding(YGEdgeVertical, 10.f);
    rows.layout().setGap(YGGutterRow, 8.f);
}

ViewOptionsWindow::Row::Row(const std::string &text, AKNode *parent) noexcept : AKContainer(YGFlexDirectionRow, false, parent)
{
    layout().setAlignItems(YGAlignCenter);
    layout().setGap(YGGutterColumn, 10.f);
    layout().setFlexShrink(0.f);
    label.setText(text);
    label.setFontSize(13.f);
    label.setTextColor(AKTheme::Label);
    label.layout().setFlexShrink(0.f);
}

ViewOptionsWindow::SliderRow::SliderRow(const std::string &text, const char *icon, AKNode *parent) noexcept :
    AKContainer(YGFlexDirectionColumn, false, parent),
    header(text, this),
    small(icon, 14, &row),
    large(icon, 24, &row)
{
    small.insertBefore(&slider);
    layout().setFlexShrink(0.f);
    layout().setGap(YGGutterRow, 4.f);
    value.setFontSize(13.f);
    value.setTextColor(AKTheme::SecondaryLabel);
    row.layout().setAlignItems(YGAlignCenter);
    row.layout().setGap(YGGutterColumn, 8.f);

    for (AKFontIcon *end : { &small, &large })
    {
        end->setPassive();
        end->setColor(AKTheme::SecondaryLabel);
        end->layout().setFlexShrink(0.f);
    }

    slider.setStyle(AKSlider::Style::Linear);
    slider.setFillColor(CZAdaptiveColor(0x00000000, 0x00000000));
    slider.setSnapsToTicks(true);
    slider.layout().setFlex(1.f);
    slider.layout().setHeight(20.f);

    // Seen while it's dragged, saved once released
    const auto changed = [this](SkScalar v, bool done){
        if (m_values.empty())
            return;

        const Int32 value { m_values[size_t(std::lround(v * SkScalar(m_values.size() - 1)))] };

        if (value == m_value && !done)
            return;

        m_value = value;

        if (onChanged)
            onChanged(value, done);
    };

    slider.onValueChanged.subscribe(this, [changed](SkScalar v){ changed(v, false); });
    slider.onReleased.subscribe(this, [changed](SkScalar v){ changed(v, true); });
}

void ViewOptionsWindow::SliderRow::setValues(const std::vector<Int32> &values, Int32 value) noexcept
{
    if (values != m_values)
    {
        m_values = values;
        slider.setTickCount(UInt32(values.size()));
    }

    m_value = value;

    const auto closest { std::min_element(values.begin(), values.end(), [value](Int32 a, Int32 b){
        return std::abs(a - value) < std::abs(b - value); }) };
    slider.setValue(SkScalar(closest - values.begin()) / SkScalar(std::max<size_t>(1, values.size() - 1)));
}

/* ----------------------------------------- Window ----------------------------------------- */

ViewOptionsWindow::ViewOptionsWindow() noexcept
{
    layout().setWidth(Width);
    m_body.layout().setFlexShrink(0.f);
    setClosesOnEscape(true);

    auto *desk { GetDesk() };
    m_open.line.setVisible(false); // The first one (see refresh())

    /* Always open in…, Browse in… */

    m_browse.layout().setMargin(YGEdgeLeft, 20.f);
    m_open.rows.layout().setAlignItems(YGAlignFlexStart);
    const auto openChanged = [this](bool){
        if (m_window)
            m_window->setAlwaysOpen(!m_always.checked() ? FolderOptions::View::Any :
                                    m_window->shownView(), m_browse.checked());
    };
    m_always.onToggled.subscribe(this, [openChanged](bool on){ openChanged(on); });
    m_browse.onToggled.subscribe(this, [openChanged](bool on){ openChanged(on); });

    /* Sort By */

    for (MPopUpButton *popUp : { &m_sortBy, &m_textSize })
        popUp->layout().setJustifyContent(YGJustifySpaceBetween);

    m_sortBy.layout().setFlex(1.f);
    m_textSize.layout().setWidth(70.f);

    // Like clicking the column's title: dates and sizes start with the newest and the largest
    m_sortBy.onSelected.subscribe(this, [this, desk](size_t index){
        if (m_mode == Mode::Desktop)
            desk->setSortBy(DesktopSorts[std::min(index, std::size(DesktopSorts) - 1)]);
        else if (m_window)
        {
            const DeskSortColumn column { FolderSorts[std::min(index, std::size(FolderSorts) - 1)] };
            const bool ascending { column == DeskSortColumn::Name || column == DeskSortColumn::Kind };

            if (m_mode == Mode::List)
                changeList([&](ListViewOptions &o){ o.sort = column; o.ascending = ascending; });
            else if (m_mode == Mode::Columns)
                changeColumns([&](ColumnViewOptions &o){ o.sort = column; o.ascending = ascending; });
            else if (m_mode == Mode::Gallery)
                changeGallery([&](GalleryViewOptions &o){ o.sort = column; o.ascending = ascending; });
            else
                changeIconView([&](IconViewOptions &o){ o.sort = column; o.ascending = ascending; });
        }
    });

    /* Sizes */

    m_iconSize.onChanged = [this](Int32 size, bool done){ changeIcons([size](IconOptions &o){ o.iconSize = size; }, done); };
    m_thumbnailSize.onChanged = [this](Int32 size, bool done){ changeGallery([size](GalleryViewOptions &o){ o.thumbnailSize = size; }, done); };
    m_gridSpacing.onChanged = [this](Int32 spacing, bool done){ changeIcons([spacing](IconOptions &o){ o.gridSpacing = spacing; }, done); };
    m_listIconSize.onSelected.subscribe(this, [this](size_t index){
        changeList([index](ListViewOptions &o){ o.iconSize = index == 0 ? DESK_LIST_ICON_SIZE : DESK_LIST_LARGE_ICON_SIZE; });
    });

    /* Text */

    std::vector<std::string> sizes;

    for (const Int32 size : DESK_LABEL_FONT_SIZES)
        sizes.emplace_back(std::to_string(size));

    m_textSize.setItems(sizes);
    m_textSize.onSelected.subscribe(this, [this](size_t index){
        const Int32 size { DESK_LABEL_FONT_SIZES[std::min(index, std::size(DESK_LABEL_FONT_SIZES) - 1)] };

        if (m_mode == Mode::List)
            changeList([size](ListViewOptions &o){ o.textSize = size; });
        else if (m_mode == Mode::Columns)
            changeColumns([size](ColumnViewOptions &o){ o.textSize = size; });
        else
            changeIcons([size](IconOptions &o){ o.textSize = size; });
    });

    m_label.layout().setGap(YGGutterRow, 6.f);
    m_labelRow.layout().setGap(YGGutterColumn, 18.f);
    m_labelRow.layout().setPadding(YGEdgeLeft, 4.f);
    m_labelPosition.onSelected.subscribe(this, [this](size_t index){ changeIcons([index](IconOptions &o){ o.labelRight = index == 1; }); });

    /* Columns and what's shown */

    for (Section *section : { &m_columns, &m_show, &m_background })
        section->rows.layout().setAlignItems(YGAlignFlexStart);

    const auto listOption = [this](AKCheckBox &box, bool ListViewOptions::*option){
        box.onToggled.subscribe(this, [this, option](bool on){ changeList([option, on](ListViewOptions &o){ o.*option = on; }); });
    };

    listOption(m_dateColumn, &ListViewOptions::dateColumn);
    listOption(m_sizeColumn, &ListViewOptions::sizeColumn);
    listOption(m_kindColumn, &ListViewOptions::kindColumn);
    listOption(m_relativeDates, &ListViewOptions::relativeDates);
    listOption(m_calculateSizes, &ListViewOptions::calculateSizes);

    for (AKCheckBox *box : { &m_dateColumn, &m_sizeColumn, &m_kindColumn })
        box->layout().setMargin(YGEdgeLeft, 4.f);

    m_itemInfo.onToggled.subscribe(this, [this](bool on){ changeIcons([on](IconOptions &o){ o.itemInfo = on; }); });
    m_preview.onToggled.subscribe(this, [this](bool on){
        if (m_mode == Mode::List)
            changeList([on](ListViewOptions &o){ o.preview = on; });
        else if (m_mode == Mode::Columns)
            changeColumns([on](ColumnViewOptions &o){ o.preview = on; });
        else if (m_mode == Mode::Gallery)
            changeGallery([on](GalleryViewOptions &o){ o.preview = on; });
        else
            changeIcons([on](IconOptions &o){ o.preview = on; });
    });
    m_icons.onToggled.subscribe(this, [this](bool on){ changeColumns([on](ColumnViewOptions &o){ o.icons = on; }); });
    m_names.onToggled.subscribe(this, [this](bool on){ changeGallery([on](GalleryViewOptions &o){ o.names = on; }); });
    m_previewColumn.onToggled.subscribe(this, [this](bool on){
        changeColumns([on](ColumnViewOptions &o){ o.previewColumn = on; });
        changeGallery([on](GalleryViewOptions &o){ o.previewPane = on; });
    });

    /* Background */

    m_defaultBackground.layout().setMargin(YGEdgeLeft, 4.f);

    for (AKContainer *row : { &m_colorRow, &m_pictureRow })
    {
        row->layout().setAlignItems(YGAlignCenter);
        row->layout().setHeight(MColorWell::Height);
        row->layout().setGap(YGGutterColumn, 10.f);
        row->layout().setMargin(YGEdgeLeft, 4.f);
    }

    m_color.setShowsAlpha(false);
    m_color.onColorChanged.subscribe(this, [this](const SkColor4f &color){
        changeIconView([&color](IconViewOptions &o){
            o.background = BackgroundKind::Color;
            o.color = color.toSkColor() | 0xFF000000;
        });
    });

    m_choosePicture.setStyle(AKButton::Style::Secondary);
    m_choosePicture.textNode().setFontSize(12.f);
    m_choosePicture.onClick.subscribe(this, [this](const auto &){ choosePicture(); });

    m_backgroundKind.onSelected.subscribe(this, [this](size_t index){
        // None chosen yet: asked for first (none in the end: as it was)
        if (index == 2 && m_window && m_window->iconOptions().picture.empty())
        {
            choosePicture();
            return;
        }

        changeIconView([index](IconViewOptions &o){ o.background = index == 0 ? BackgroundKind::Default : index == 1 ? BackgroundKind::Color : BackgroundKind::Picture; });
    });

    /* Use as Defaults */

    m_defaults.rows.layout().setAlignItems(YGAlignCenter);
    m_defaults.rows.layout().setPadding(YGEdgeVertical, 14.f);
    m_useAsDefaults.setStyle(AKButton::Style::Secondary);
    m_useAsDefaults.layout().setWidth(150.f);
    m_useAsDefaults.onClick.subscribe(this, [this](const auto &){
        if (m_window)
            m_window->useOptionsAsDefaults();
    });

    // The desktop's, changed from here or its menus
    desk->onIconsChanged.subscribe(this, [this]{ if (m_desktop) refresh(); });
    desk->onEntriesChanged.subscribe(this, [this]{ if (m_desktop) refresh(); }); // Its order
    refresh();
}

void ViewOptionsWindow::setTarget(FolderWindow *window) noexcept
{
    if (m_window.get() != window)
    {
        // The listener goes with its window
        if (m_window)
            delete m_listener;

        m_window.reset(window);
        setParentToplevel(window); // Always above it
        m_listener = window ? window->onViewChanged.subscribe(this, [this]{ refresh(); }) : nullptr;
    }

    m_desktop = !window;
    refresh();
}

void ViewOptionsWindow::targetsChanged() noexcept
{
    if (!m_desktop && !m_window)
        setTarget(nullptr);
}

void ViewOptionsWindow::changeIcons(const std::function<void(IconOptions &options)> &change, bool save) noexcept
{
    if (m_mode == Mode::Desktop)
    {
        IconOptions options { GetDesk()->settings.icons };
        change(options);
        GetDesk()->setIconOptions(options, save);
    }
    else
        changeIconView(change, save);
}

void ViewOptionsWindow::changeIconView(const std::function<void(IconViewOptions &options)> &change, bool save) noexcept
{
    if (!m_window || m_mode != Mode::Icons)
        return;

    IconViewOptions options { m_window->iconOptions() };
    change(options);
    m_window->setIconOptions(options, save);
}

void ViewOptionsWindow::changeList(const std::function<void(ListViewOptions &options)> &change) noexcept
{
    if (!m_window || m_mode != Mode::List)
        return;

    ListViewOptions options { m_window->listOptions() };
    change(options);
    m_window->setListOptions(options);
}

void ViewOptionsWindow::changeColumns(const std::function<void(ColumnViewOptions &options)> &change) noexcept
{
    if (!m_window || m_mode != Mode::Columns)
        return;

    ColumnViewOptions options { m_window->columnOptions() };
    change(options);
    m_window->setColumnOptions(options);
}

void ViewOptionsWindow::changeGallery(const std::function<void(GalleryViewOptions &options)> &change, bool save) noexcept
{
    if (!m_window || m_mode != Mode::Gallery)
        return;

    GalleryViewOptions options { m_window->galleryOptions() };
    change(options);
    m_window->setGalleryOptions(options, save);
}

void ViewOptionsWindow::choosePicture() noexcept
{
    if (!m_window || m_chooser.busy())
        return;

    MFileChooser::Options options;
    options.title = "Choose a Picture";
    options.acceptLabel = "Choose";
    options.filters = { { "Pictures", {}, { "image/png", "image/jpeg", "image/webp", "image/svg+xml", "image/bmp", "image/gif" } } };

    // For the window it's about now, even if it's about another one by then
    const bool asked { m_chooser.open(this, options, [this, window = m_window](const std::vector<fs::path> &files, size_t){
        if (window && !files.empty())
        {
            IconViewOptions icons { window->iconOptions() };
            icons.background = BackgroundKind::Picture;
            icons.picture = files.front();
            window->setIconOptions(icons);
        }

        refresh();
    }) };

    if (!asked)
        refresh();
}

void ViewOptionsWindow::refresh() noexcept
{
    auto *desk { GetDesk() };
    const Settings &settings { desk->settings };

    // Its window was closed: about to be told (see targetsChanged())
    if (!m_desktop && !m_window)
        return;

    m_mode = Mode::Desktop;
    const char *viewName { "" };

    if (!m_desktop)
        switch (m_window->shownView())
        {
        case FolderOptions::View::List:    m_mode = Mode::List;    viewName = "list";    break;
        case FolderOptions::View::Columns: m_mode = Mode::Columns; viewName = "column";  break;
        case FolderOptions::View::Gallery: m_mode = Mode::Gallery; viewName = "gallery"; break;
        default:                           m_mode = Mode::Icons;   viewName = "icon";    break;
        }

    const bool list { m_mode == Mode::List }, columns { m_mode == Mode::Columns }, gallery { m_mode == Mode::Gallery };
    const bool folder { m_mode != Mode::Desktop }, grid { m_mode == Mode::Desktop || m_mode == Mode::Icons };
    const IconViewOptions *iconView { folder ? &m_window->iconOptions() : nullptr };
    const IconOptions &icons { iconView ? *iconView : settings.icons };
    const ListViewOptions listOptions { folder ? m_window->listOptions() : ListViewOptions {} };
    const ColumnViewOptions columnOptions { folder ? m_window->columnOptions() : ColumnViewOptions {} };
    const GalleryViewOptions galleryOptions { folder ? m_window->galleryOptions() : GalleryViewOptions {} };

    setPanelTitle(folder ? desk->displayName(m_window->folder()) : "Desktop");

    m_open.setVisible(folder);
    m_sort.line.setVisible(folder);
    m_sizes.setVisible(!columns);
    m_iconSize.setVisible(grid);
    m_gridSpacing.setVisible(grid);
    m_listIconRow.setVisible(list);
    m_thumbnailSize.setVisible(gallery);
    m_text.setVisible(!gallery);
    m_label.setVisible(grid);
    m_columns.setVisible(list);
    m_relativeDates.setVisible(list);
    m_calculateSizes.setVisible(list);
    m_itemInfo.setVisible(grid);
    m_icons.setVisible(columns);
    m_previewColumn.setVisible(columns || gallery);
    m_names.setVisible(gallery);
    m_background.setVisible(m_mode == Mode::Icons);
    m_defaults.setVisible(folder && !columns); // The columns' are every folder's

    if (folder)
    {
        const auto *own { settings.folderOptions(m_window->folder()) };
        const bool always { own && own->alwaysOpen == m_window->shownView() };
        m_always.setLabel(std::string("Always open in ") + viewName + " view");
        m_browse.setLabel(std::string("Browse in ") + viewName + " view");
        m_always.setChecked(always);
        m_browse.setChecked(always && own->browse);
        m_browse.setEnabled(always);
        m_sortBy.setItems({ "Name", "Kind", "Date Modified", "Size" }, IndexOf(FolderSorts, list ? listOptions.sort : columns ? columnOptions.sort : gallery ? galleryOptions.sort : iconView->sort));
    }
    else
        m_sortBy.setItems({ "None", "Name", "Kind", "Size" }, IndexOf(DesktopSorts, settings.sortBy));

    m_textSize.setSelectedIndex(IndexOf(DESK_LABEL_FONT_SIZES, list ? listOptions.textSize : columns ? columnOptions.textSize : icons.textSize));
    m_preview.setChecked(list ? listOptions.preview : columns ? columnOptions.preview : gallery ? galleryOptions.preview : icons.preview);
    m_previewColumn.setChecked(columns ? columnOptions.previewColumn : galleryOptions.previewPane);

    if (list)
    {
        m_listIconSize.setSelectedIndex(listOptions.iconSize > DESK_LIST_ICON_SIZE ? 1 : 0);
        m_dateColumn.setChecked(listOptions.dateColumn);
        m_sizeColumn.setChecked(listOptions.sizeColumn);
        m_kindColumn.setChecked(listOptions.kindColumn);
        m_relativeDates.setChecked(listOptions.relativeDates);
        m_calculateSizes.setChecked(listOptions.calculateSizes);
    }
    else if (columns)
        m_icons.setChecked(columnOptions.icons);
    else if (gallery)
    {
        static const std::vector<Int32> sizes(std::begin(DESK_GALLERY_THUMBNAIL_SIZES), std::end(DESK_GALLERY_THUMBNAIL_SIZES));
        const std::string size { std::to_string(galleryOptions.thumbnailSize) };
        m_thumbnailSize.value.setText(size + " × " + size);
        m_thumbnailSize.setValues(sizes, galleryOptions.thumbnailSize);
        m_names.setChecked(galleryOptions.names);
    }
    else
    {
        static const std::vector<Int32> desktopSizes(std::begin(DESK_ICON_SIZES), std::end(DESK_ICON_SIZES));
        static const std::vector<Int32> windowSizes(std::begin(DESK_WINDOW_ICON_SIZES), std::end(DESK_WINDOW_ICON_SIZES));
        static const std::vector<Int32> spacings { []{
            std::vector<Int32> out;

            for (Int32 s = 0; s <= DESK_GRID_SPACING_MAX; s += DESK_GRID_SPACING_STEP)
                out.emplace_back(s);

            return out;
        }() };

        const std::string size { std::to_string(icons.iconSize) };
        m_iconSize.value.setText(size + " × " + size);
        m_iconSize.setValues(folder ? windowSizes : desktopSizes, icons.iconSize);
        m_gridSpacing.setValues(spacings, icons.gridSpacing);
        m_labelPosition.setSelectedIndex(icons.labelRight ? 1 : 0);
        m_itemInfo.setChecked(icons.itemInfo);
    }

    if (m_mode == Mode::Icons)
    {
        m_backgroundKind.setSelectedIndex(iconView->background == BackgroundKind::Color ? 1 : iconView->background == BackgroundKind::Picture ? 2 : 0);
        m_color.setVisible(iconView->background == BackgroundKind::Color);
        m_color.setColor(SkColor4f::FromColor(iconView->color));
        m_choosePicture.setVisible(iconView->background == BackgroundKind::Picture);
    }

    fit();
}

void ViewOptionsWindow::fit() noexcept
{
    rootNode()->layout().calculate();
    const Int32 height { Int32(std::ceil(TitleBarHeight + m_body.layout().calculatedHeight())) };
    layout().setHeight(height);

    // Not resized by the user
    setMinSize(SkISize::Make(Int32(Width), height));
    setMaxSize(SkISize::Make(Int32(Width), height));
}

void ViewOptionsWindow::keyboardKeyEvent(const CZKeyboardKeyEvent &e)
{
    MPanelWindow::keyboardKeyEvent(e);

    // The shortcut that shows it hides it too
    if (e.isPressed && (e.code == KEY_J || e.code == KEY_W) && CZKeymap::CtrlHeld())
        setMapped(false);
}
