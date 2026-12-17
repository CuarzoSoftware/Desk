#ifndef FILEPICKER_H
#define FILEPICKER_H

#include <Window/FolderWindow.h>
#include <CZ/Marco/Nodes/MPopUpButton.h>
#include <CZ/AK/Nodes/AKSearchField.h>
#include <CZ/AK/Nodes/AKTextInput.h>
#include <CZ/AK/Nodes/AKCheckBox.h>
#include <functional>
#include <optional>

/**
 * @brief A file chooser: a folder window (FolderWindow in Mode::Picker) with the controls of an
 *        open or save panel, like macOS's. Shown by the FileChooser portal (see FileChooserPortal).
 *
 * [sidebar][toolbar: back, forward, Grid/List, the folder and its parents (pop-up), search]
 *          [the files (icons or list), only those of the chosen filter]
 *          [Save As: name (saving)]
 *          [filter pop-up, the app's choices (check boxes and pop-ups)]
 *          [New Folder (saving, choosing folders)            Cancel, Open/Save]
 *
 * Opening (Kind::Open): double clicking a folder (or Enter, or Open, with one selected) shows it,
 * double clicking a file chooses it. With Options::directory only folders are shown, and Open
 * chooses the one selected (or the one shown, if none is). Saving (Kind::Save): the file goes into
 * the folder shown, with the name typed (clicking a file copies its name); replacing a file is
 * confirmed first. Kind::SaveFiles chooses a folder for the app's files (replacing confirmed too).
 *
 * Files and folders are renamed like in folder windows (clicking the name of the one selected, F2
 * or the right click menu), and New Folder starts with its name being edited.
 *
 * The search field shows the files of the folder whose names contain what's typed. Escape, the
 * window's close button or Cancel cancel it.
 *
 * The result is given once (see the constructor's callback), then the window unmaps itself: its
 * owner destroys it later.
 */
class FilePicker final : public FolderWindow
{
public:
    enum class Kind { Open, Save, SaveFiles };

    /// A filter: a name and its patterns (globs like "*.png", or MIME types like "image/png", "image/*").
    struct Filter
    {
        std::string name;
        std::vector<std::pair<UInt32, std::string>> patterns; ///< 0: glob, 1: MIME type
    };

    /// An option of the app (a check box if it has no values, else a pop-up).
    struct Choice
    {
        std::string id, label;
        std::vector<std::pair<std::string, std::string>> values; ///< Id and label each
        std::string value; ///< The chosen one's id ("true"/"false" for check boxes)
    };

    struct Options
    {
        Kind kind { Kind::Open };
        std::string appId;              ///< The app it's for (empty: Desk): it counts as its window
        std::string title;              ///< Of the window
        std::string acceptLabel;        ///< Empty: Open, Select or Save
        bool multiple { false };        ///< Several files can be chosen (opening)
        bool directory { false };       ///< Folders are chosen (opening)
        std::vector<Filter> filters;
        std::optional<size_t> filter;   ///< The one chosen at first (index into filters)
        bool filterPopUp { true };      ///< The filters can be chosen (false: the only one applies)
        std::vector<Choice> choices;
        std::filesystem::path folder;   ///< Shown at first (empty: the user's home)
        std::string name;               ///< Suggested name (saving)
        std::vector<std::string> files; ///< Names of the files saved (Kind::SaveFiles)
    };

    struct Result
    {
        std::vector<std::filesystem::path> files;
        std::vector<Choice> choices;  ///< With the values chosen
        std::optional<size_t> filter; ///< The one chosen (index into Options::filters)
    };

    /// @p done gets the result (nullopt: cancelled) once, then the window unmaps itself.
    FilePicker(Options options, std::function<void(std::optional<Result>)> done) noexcept;
    ~FilePicker() noexcept;

    /// Cancelled (e.g. the app closed the request): @p done gets nullopt, unless it already got the result.
    void cancel() noexcept;

    /// What Open/Save does (see the class description).
    void accept() noexcept;

    const Options &options() const noexcept { return m_options; }

    /// Gives the keyboard to the name field (saving) or to the files (once mapped).
    void focusInitial() noexcept;

    /* Toolbar */
    AKContainer pathSpacerLeft { YGFlexDirectionRow, false, &content.toolbar }; ///< Centers the pop-up
    MPopUpButton pathPopUp { {}, &content.toolbar }; ///< The folder shown and its parents
    AKContainer pathSpacer { YGFlexDirectionRow, false, &content.toolbar }; ///< Centers the pop-up
    AKSearchField search { "Search", &content.toolbar };

    /* Below the files */
    AKSolidColor footerLine { AKTheme::Separator, &content };
    AKContainer footer { YGFlexDirectionColumn, false, &content };
    AKContainer nameRow { YGFlexDirectionRow, false, &footer };      ///< Saving
    AKText nameLabel { "Save As:", &nameRow };
    AKTextInput nameField { "Name", &nameRow };
    AKContainer optionsRow { YGFlexDirectionRow, false, &footer };   ///< Filters and choices
    AKText filterLabel { "Show:", &optionsRow };
    MPopUpButton filterPopUp { {}, &optionsRow };
    AKContainer buttonsRow { YGFlexDirectionRow, false, &footer };
    AKButton newFolderButton { "New Folder", &buttonsRow };
    AKContainer buttonsSpacer { YGFlexDirectionRow, false, &buttonsRow };
    AKButton cancelButton { "Cancel", &buttonsRow };
    AKButton acceptButton { "Open", &buttonsRow };

protected:
    bool showsEntry(const DeskEntry &entry) const noexcept override;
    bool allowsMultipleSelection() const noexcept override;
    void stateChanged() noexcept override;
    void openSelection(bool newWindow = false) noexcept override;
    void keyboardKeyEvent(const CZKeyboardKeyEvent &e) override;

private:
    static std::filesystem::path InitialFolder(const Options &options) noexcept;
    static bool IsFolder(const DeskEntry &entry) noexcept;
    bool matchesFilter(const DeskEntry &entry) const noexcept;
    bool typing() const noexcept; // In the name or search field

    /// The controls follow the folder and the selection (later: see stateChanged()).
    void update() noexcept;
    void updatePathPopUp() noexcept;

    /// The name typed, if it's a valid file name (saving).
    std::optional<std::string> typedName() const noexcept;

    /// Asks before replacing @p existing (then finishes with @p files).
    void confirmReplace(const std::vector<std::filesystem::path> &existing, std::vector<std::filesystem::path> files) noexcept;
    void finish(std::optional<std::vector<std::filesystem::path>> files) noexcept;

    /// The dialog's commands, named after the app (see FolderWindowMenus.cpp).
    void makeMenus() noexcept;

    Options m_options;
    std::function<void(std::optional<Result>)> m_done;
    bool m_finished { false };
    std::optional<size_t> m_filter;

    // The app's choices: a check box, or a label and a pop-up each (owned here: nodes don't own their children)
    struct ChoiceView
    {
        std::unique_ptr<AKCheckBox> checkBox;
        std::unique_ptr<AKText> label;
        std::unique_ptr<MPopUpButton> popUp;
    };
    std::vector<ChoiceView> m_choiceViews;

    CZTimer m_updateTimer;
    std::filesystem::path m_shownDir;          // The folder the path pop-up shows
    std::vector<std::filesystem::path> m_pathDirs; // The path pop-up's items
    std::string m_nameFrom;                    // The file whose name was copied into the name field
    std::unique_ptr<MDialog> m_replaceDialog;
};

#endif // FILEPICKER_H
