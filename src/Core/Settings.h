#ifndef SETTINGS_H
#define SETTINGS_H

#include <set>
#include <Core/Types.h>
#include <Core/ViewOptions.h>
#include <CZ/AK/AKPicture.h>
#include <CZ/AK/AKDesktopBackground.h>
#include <CZ/skia/core/SkPoint.h>
#include <filesystem>
#include <map>
#include <vector>
#include <optional>
#include <string>

/**
 * @brief Persistent Desk settings, stored in `$XDG_CONFIG_HOME/cz-desk/desk.conf`
 *        (`~/.config/cz-desk/desk.conf` by default).
 *
 * The file is watched: editing it by hand applies the changes right away.
 *
 * @code
 * [Background]
 * Picture=/usr/share/cz-desk/Wallpapers/Cuarzo_day.jpg
 * NightPicture=/usr/share/cz-desk/Wallpapers/Cuarzo_night.jpg
 * Appearance=Automatic
 * UsePicture=true
 * Fit=Cover
 * Color=#1F4E79
 *
 * [Icons]
 * Size=64
 * SortBy=Custom
 * GridSpacing=16
 * TextSize=13
 * Label=Bottom
 * ItemInfo=false
 * Preview=true
 *
 * [Windows]
 * View=Grid
 * NameOffset=-420
 * DateWidth=180
 * SizeWidth=84
 * KindWidth=150
 *
 * [IconView]
 * Size=64
 * Sort=Name
 *
 * [ListView]
 * IconSize=16
 * Columns=Date,Size,Kind
 *
 * [Folder %2Fhome%2Fuser%2FPictures]
 * AlwaysOpen=Icons
 * Browse=true
 * Icons.Size=128
 *
 * [Favorites]
 * 0=/home/user
 * 1=/home/user/Projects
 *
 * [Positions]
 * Notes.txt=0,2
 * @endcode
 *
 * The `[Background]` group is shared with Settings, the lock screen and Launchpad (see
 * CZ::AKDesktopBackground). `Picture` is a copy of the one chosen here (see StorePicture()), or a
 * wallpaper chosen in Settings, maybe with a `NightPicture` shown in dark mode (`Appearance`
 * `Automatic`), or always (`Night`; `Day`: never). `Fit` is `Cover` (fills the screen, cropping), `Contain` (whole picture, the color around it) or
 * `Fill` (stretched). `SortBy` is `Custom` (the positions below), `Name`, `Kind` or `Size`. `View` is how folder windows show the files: `Grid` or `List`, and the `*Width` keys the widths of the list's columns.
 *
 * How the files are shown (see ViewOptionsWindow): `[Icons]` on the desktop, `[IconView]` and
 * `[ListView]` in folder windows (the defaults). A `[Folder <percent-encoded path>]` has a folder's own
 * ones (`Icons.*`, `List.*`), and the view it always opens in (`AlwaysOpen`), and the folders in it too (`Browse`).
 * Positions are grid cells, columns counted from the right edge. Their keys are percent-encoded
 * item keys (see DeskEntry::key).
 */
class Settings
{
public:
    using Fit = CZ::AKPicture::Fit;
    using Appearance = CZ::AKDesktopBackground::Appearance;

    /// Icon order: Custom keeps the cells the user chose (positions), the others arrange every icon.
    enum class SortBy { Custom, Name, Kind, Size };

    void load() noexcept;
    void save() noexcept;

    /// Picture shown as the background (empty = none), by day. DefaultPicture() until one is chosen.
    std::filesystem::path picture;

    /// Shown instead of picture by night (see appearance). Empty: none, picture is always shown.
    std::filesystem::path nightPicture;

    /// Which of picture and nightPicture is shown: by night (dark mode) the night one, or always one.
    Appearance appearance { Appearance::Automatic };

    /// The picture shown in @p scheme (see appearance).
    const std::filesystem::path &pictureFor(CZ::CZColorScheme scheme) const noexcept
    {
        return CZ::AKDesktopBackground::PictureFor(picture, nightPicture, appearance, scheme);
    }

    /// Whether the picture is shown (false = solid color only).
    bool usePicture { true };

    Fit fit { Fit::Cover };

    /// Background color: behind the picture, or the whole background without one. Always opaque.
    SkColor color { DESK_DEFAULT_COLOR };

    /// How the desktop's icons are shown.
    IconOptions icons;

    /// How the files of folder windows are shown in each view, unless the folder has its own (see folders).
    IconViewOptions iconView;
    ListViewOptions listOptions;
    GalleryViewOptions galleryView;

    /// At the bottom of the folder windows: the route to the folder, and its items and free space.
    bool pathBar { true }, statusBar { true };

    /// As columns: every folder's.
    ColumnViewOptions columnView;
    Int32 columnWidth { DESK_COLUMN_WIDTH }; ///< Of the new columns: the one all were resized to last
    Int32 previewWidth { DESK_PREVIEW_WIDTH }; ///< Of the gallery's preview pane

    /// The folders with options of their own, by path (see FolderWindow::Normalized()).
    std::map<std::string, FolderOptions> folders;

    /// The options of @p dir (none of its own: nullptr).
    const FolderOptions *folderOptions(const std::filesystem::path &dir) const noexcept;

    /// The view @p dir is always shown in: its own, or that of the closest folder it's in with
    /// FolderOptions::browse. Any: none.
    FolderOptions::View alwaysOpenView(const std::filesystem::path &dir) const noexcept;

    SortBy sortBy { SortBy::Custom };

    /// How folder windows show the files. The last one chosen (never Any).
    FolderOptions::View view { FolderOptions::View::Icons };

    /**
     * @brief The list view's columns (resized from its header), shared by every window.
     *
     * Date, Size and Kind keep their width (points). The name's follows the window: chosen
     * (resized), it grows or shrinks by as much as the list's visible width does. Saved as its
     * difference from that width (listNameOffset: name = width + offset, at least
     * DESK_LIST_NAME_MIN); none (the default) fills the room the others leave (see FolderWindow).
     * listColumns.name itself isn't saved.
     */
    DeskListColumns listColumns;
    std::optional<Int32> listNameOffset;

    /// The sections collapsed in the info windows (see InfoWindow), remembered like Finder does:
    /// "General", "MoreInfo", "Name", "OpenWith", "Preview" or "Permissions".
    std::set<std::string> infoCollapsed { "Preview", "Permissions" };

    /// The folders in the Favorites of the folder windows' sidebars, in order (see Desk::favorites()).
    /// None saved yet: the defaults (home and the user folders).
    std::optional<std::vector<std::filesystem::path>> favorites;

    /// Grid cell of each item placed by the user (column from the right, row from the top).
    std::map<std::string, SkIPoint> positions;

    /// Whether the background shows the picture.
    bool showsPicture() const noexcept { return usePicture && !picture.empty(); }

    /**
     * @brief Copies @p source as the desktop picture kept with the settings
     *        (`cz-desk/wallpaper.<ext>` next to desk.conf), replacing the previous one.
     *
     * The background keeps showing even if the original is moved or deleted. Returns the copy's
     * path, or @p source if it couldn't be copied (logged).
     */
    static std::filesystem::path StorePicture(const std::filesystem::path &source) noexcept;

    /// Whether @p path is the copy made by StorePicture().
    static bool IsStoredPicture(const std::filesystem::path &path) noexcept;

    static std::filesystem::path FilePath() noexcept;

    /// The pictures installed with Desk (`<prefix>/share/cz-desk/Wallpapers/Cuarzo_day.jpg` and
    /// `_night`), shown until one is chosen (no `Picture` key, e.g. the first launch). Empty if not
    /// installed.
    static std::pair<std::filesystem::path, std::filesystem::path> DefaultPictures() noexcept;
};

#endif // SETTINGS_H
