#include <Window/FilePicker.h>
#include <Core/Log.h>
#include <CZ/AssetBroker/ABCore.h>
#include <tuple>
#include <CZ/AK/AKTheme.h>
#include <CZ/Core/CZKeymap.h>
#include <CZ/Core/Events/CZKeyboardKeyEvent.h>
#include <CZ/XDG/XDGMimeDatabase.h>
#include <linux/input-event-codes.h>
#include <fnmatch.h>
#include <algorithm>

namespace fs = std::filesystem;

static constexpr SkScalar FooterPadding { 16.f };
static constexpr SkScalar ButtonMinWidth { 84.f };

static std::string Lowercase(std::string text) noexcept
{
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c){ return std::tolower(c); });
    return text;
}

fs::path FilePicker::InitialFolder(const Options &options) noexcept
{
    std::error_code ec;

    if (!options.folder.empty() && fs::is_directory(options.folder, ec))
        return options.folder;

    return GetDesk()->xdgkit->homeDir();
}

// The themed icon of a folder: special ones (home, Documents, the disk) have their own
static std::vector<std::string> FolderIconNames(const fs::path &dir) noexcept
{
    const Desk *desk { GetDesk() };

    if (dir == dir.root_path())
        return { "drive-harddisk-system", "drive-harddisk", "folder" };

    if (dir == fs::path(desk->xdgkit->homeDir()))
        return { "user-home", "folder-home", "folder" };

    for (const auto &[key, fallback, icon] : {
            std::tuple { "DESKTOP", "Desktop", "user-desktop" },
            std::tuple { "DOCUMENTS", "Documents", "folder-documents" },
            std::tuple { "DOWNLOAD", "Downloads", "folder-download" },
            std::tuple { "PICTURES", "Pictures", "folder-pictures" },
            std::tuple { "MUSIC", "Music", "folder-music" },
            std::tuple { "VIDEOS", "Videos", "folder-videos" } })
        if (dir == desk->userDir(key, fallback))
            return { icon, "folder" };

    return { "folder" };
}

FilePicker::FilePicker(Options options, std::function<void(std::optional<Result>)> done) noexcept :
    FolderWindow(InitialFolder(options), Mode::Picker),
    m_options(std::move(options)),
    m_done(std::move(done))
{
    const bool saving { m_options.kind == Kind::Save };
    const bool folders { m_options.directory || m_options.kind == Kind::SaveFiles };

    if (m_options.title.empty())
        m_options.title = saving ? "Save" : folders ? "Choose Folder" : "Open";

    setTitle(m_options.title);

    /* Toolbar: back, forward, Grid/List, the folder (centered), search (like macOS's panels) */

    content.title.setVisible(false);
    content.viewSwitch.insertAfter(&content.forward);
    content.viewSwitch.layout().setMargin(YGEdgeLeft, 8.f);
    // As wide as the folder's name (up to a limit), centered: not a wide bar when pressed
    pathPopUp.layout().setMaxWidth(260.f);
    pathPopUp.layout().setFlexShrink(1.f);
    pathPopUp.label.setTruncates(true);
    pathPopUp.label.layout().setFlexShrink(1.f);
    pathSpacerLeft.setPassive();
    pathSpacerLeft.layout().setFlex(1.f);
    pathSpacer.setPassive();
    pathSpacer.layout().setFlex(1.f);
    search.layout().setWidth(180.f);
    search.layout().setMinWidth(100.f);
    search.layout().setFlexShrink(1.f);
    search.onTextChanged.subscribe(this, [this](const std::string &){ refilter(); });

    // Escape: clears the search, then cancels
    search.editor.onCancel.subscribe(this, [this]{
        if (search.text().empty())
            cancel();
        else
            search.clear();
    });

    pathPopUp.onSelected.subscribe(this, [this](size_t index){
        if (index < m_pathDirs.size())
            go(m_pathDirs[index]);
    });

    /* Footer */

    footerLine.setPassive();
    footerLine.layout().setHeight(1.f);
    footerLine.layout().setFlexShrink(0.f);

    footer.layout().setFlexShrink(0.f);
    footer.layout().setPadding(YGEdgeAll, FooterPadding);
    footer.layout().setGap(YGGutterRow, 12.f);

    for (AKContainer *row : { &nameRow, &optionsRow, &buttonsRow })
    {
        row->layout().setAlignItems(YGAlignCenter);
        row->layout().setGap(YGGutterColumn, 8.f);
    }

    for (AKText *label : { &nameLabel, &filterLabel })
    {
        label->setFontSize(13.f);
        label->setTextColor(AKTheme::Label);
        label->setPassive();
    }

    // Saving: "Save As: [name]", the name selected without its extension (like macOS)
    nameRow.setVisible(saving);
    nameRow.layout().setJustifyContent(YGJustifyCenter);
    nameField.layout().setWidth(280.f);
    nameField.layout().setFlexShrink(1.f);
    nameField.onTextChanged.subscribe(this, [this](const std::string &){ m_updateTimer.start(0); });
    nameField.onSubmit.subscribe(this, [this](const std::string &){ accept(); });
    nameField.onCancel.subscribe(this, [this]{ cancel(); });

    if (saving)
    {
        nameField.setText(m_options.name);
        const size_t dot { m_options.name.rfind('.') };
        nameField.editor.setSelection(0, dot == std::string::npos || dot == 0 ? m_options.name.size() : dot);
    }

    // Filters (a pop-up when the app gave some to choose from) and the app's choices
    m_filter = m_options.filters.empty() ? std::nullopt : std::optional<size_t>(m_options.filter.value_or(0));
    const bool filterPopUpShown { m_options.filterPopUp && !m_options.filters.empty() && !folders };
    filterLabel.setText(saving ? "Format:" : "Show:");
    filterLabel.setVisible(filterPopUpShown);
    filterPopUp.setVisible(filterPopUpShown);

    if (filterPopUpShown)
    {
        std::vector<std::string> names;

        for (const auto &filter : m_options.filters)
            names.emplace_back(filter.name.empty() ? "Untitled Filter" : filter.name);

        filterPopUp.setItems(names, *m_filter);
        filterPopUp.onSelected.subscribe(this, [this](size_t index){
            m_filter = index;
            refilter();
        });
    }

    for (const auto &choice : m_options.choices)
    {
        auto &view { m_choiceViews.emplace_back() };

        // No values: on or off
        if (choice.values.empty())
        {
            view.checkBox = std::make_unique<AKCheckBox>(choice.label, choice.value == "true", &optionsRow);
            view.checkBox->layout().setMargin(YGEdgeLeft, 8.f);
            continue;
        }

        view.label = std::make_unique<AKText>(choice.label.empty() ? choice.id : choice.label + ":", &optionsRow);
        view.label->setFontSize(13.f);
        view.label->setTextColor(AKTheme::Label);
        view.label->setPassive();
        view.label->layout().setMargin(YGEdgeLeft, 8.f);

        std::vector<std::string> labels;
        size_t selected { 0 };

        for (size_t i = 0; i < choice.values.size(); i++)
        {
            labels.emplace_back(choice.values[i].second);

            if (choice.values[i].first == choice.value)
                selected = i;
        }

        view.popUp = std::make_unique<MPopUpButton>(labels, &optionsRow);
        view.popUp->setSelectedIndex(selected);
    }

    optionsRow.layout().setFlexWrap(YGWrapWrap);
    optionsRow.layout().setJustifyContent(YGJustifyCenter);
    optionsRow.layout().setGap(YGGutterRow, 8.f);
    optionsRow.setVisible(filterPopUpShown || !m_choiceViews.empty());

    // [New Folder]                    [Cancel] [Open]
    newFolderButton.setVisible(saving || folders);
    newFolderButton.onClick.subscribe(this, [this](const auto &){ newFolder(); });
    buttonsSpacer.setPassive();
    buttonsSpacer.layout().setFlex(1.f);

    for (AKButton *button : { &newFolderButton, &cancelButton, &acceptButton })
    {
        button->layout().setMinWidth(ButtonMinWidth);
        button->layout().setFlexShrink(0.f);
    }

    acceptButton.textNode().setText(!m_options.acceptLabel.empty() ? m_options.acceptLabel :
                                    saving ? "Save" : m_options.kind == Kind::SaveFiles || m_options.directory ? "Select" : "Open");
    // The default button with the accent color, the others light gray
    acceptButton.setStyle(AKButton::Style::Accent);

    for (AKButton *button : { &newFolderButton, &cancelButton })
    {
        button->setStyle(AKButton::Style::Secondary);
    }
    acceptButton.onClick.subscribe(this, [this](const auto &){ accept(); });
    cancelButton.onClick.subscribe(this, [this](const auto &){ cancel(); });

    // Closed from its close button or the compositor: cancelled
    onMappedChanged.subscribe(this, [this]{
        if (!mapped())
            cancel();
    });

    m_updateTimer.setCallback([this](CZTimer*){ update(); });
    setMinSize(SkISize::Make(minSize().width(), DESK_WINDOW_MIN_HEIGHT + 100));

    if (!m_options.appId.empty())
        setAppId(m_options.appId);

    makeMenus();
    update();
}

FilePicker::~FilePicker() noexcept
{
    // Unmapped while destroyed: not a cancel anymore
    m_finished = true;
    m_done = nullptr;
    m_updateTimer.stop();
}

/* ---------------------------------------- Files shown ---------------------------------------- */

bool FilePicker::IsFolder(const DeskEntry &entry) noexcept
{
    return entry.kind == DeskEntry::Kind::Volume || (!entry.launcher && entry.mimeType == "inode/directory");
}

bool FilePicker::matchesFilter(const DeskEntry &entry) const noexcept
{
    if (!m_filter || *m_filter >= m_options.filters.size())
        return true;

    auto &mime { GetDesk()->xdgkit->mimeDatabase() };
    const std::string name { entry.path.filename().string() };

    for (const auto &[type, pattern] : m_options.filters[*m_filter].patterns)
    {
        if (type == 0)
        {
            if (fnmatch(pattern.c_str(), name.c_str(), FNM_CASEFOLD) == 0)
                return true;
        }
        else if (pattern.find('*') != std::string::npos)
        {
            if (fnmatch(pattern.c_str(), entry.mimeType.c_str(), 0) == 0)
                return true;
        }
        // e.g. "text/plain" includes C sources (text/x-csrc)
        else if (entry.mimeType == pattern || mime.inherits(entry.mimeType, pattern))
            return true;
    }

    return false;
}

bool FilePicker::showsEntry(const DeskEntry &entry) const noexcept
{
    // Names containing what's searched
    if (!search.text().empty() && Lowercase(entry.name).find(Lowercase(search.text())) == std::string::npos)
        return false;

    // Folders are always shown (they're gone into), files only when choosing files
    if (IsFolder(entry))
        return true;

    if (m_options.directory || m_options.kind == Kind::SaveFiles)
        return false;

    return matchesFilter(entry);
}

bool FilePicker::allowsMultipleSelection() const noexcept
{
    return m_options.kind == Kind::Open && m_options.multiple;
}

/* ----------------------------------------- Controls ----------------------------------------- */

void FilePicker::stateChanged() noexcept
{
    // Called before the change is made: the controls follow it later
    if (!m_finished)
        m_updateTimer.start(0);
}

void FilePicker::update() noexcept
{
    if (m_finished)
        return;

    // The window's title stays the app's (navigating sets the folder's name)
    if (title() != m_options.title)
        setTitle(m_options.title);

    if (folder() != m_shownDir)
    {
        m_shownDir = folder();
        updatePathPopUp();

        // A search is within a folder
        if (!search.text().empty())
            search.clear();
    }

    const auto selected { selectedEntries() };

    // Saving: clicking a file copies its name (folders are gone into)
    if (m_options.kind == Kind::Save && selected.size() == 1 && !IsFolder(*selected.front()))
    {
        const std::string name { selected.front()->path.filename().string() };

        if (name != m_nameFrom)
        {
            m_nameFrom = name;
            nameField.setText(name);
        }
    }
    else if (selected.empty())
        m_nameFrom.clear();

    bool enabled { !stale() };

    switch (m_options.kind)
    {
    case Kind::Open:
        if (!m_options.directory)
            enabled = enabled && !selected.empty();
        break;
    case Kind::Save:
        enabled = enabled && typedName().has_value();
        break;
    case Kind::SaveFiles:
        break;
    }

    acceptButton.setEnabled(enabled);
}

void FilePicker::updatePathPopUp() noexcept
{
    // The folder shown, then its parents (like macOS's)
    m_pathDirs.clear();
    std::vector<std::string> names;
    fs::path dir { folder() };

    while (true)
    {
        m_pathDirs.emplace_back(dir);
        names.emplace_back(GetDesk()->displayName(dir));

        if (!dir.has_parent_path() || dir.parent_path() == dir)
            break;

        dir = dir.parent_path();
    }

    pathPopUp.setItems(names, 0);

    // Their icons (the button shows the folder's, the menu all of them), like macOS's
    std::vector<AKImageFrame::ImageProvider> icons;

    for (const fs::path &d : m_pathDirs)
        if (auto image { GetDesk()->assets.themedIcon(FolderIconNames(d)) })
            icons.emplace_back(ABCore::SizedProvider(image));
        else
            icons.emplace_back();

    pathPopUp.setItemIcons(std::move(icons));
}

std::optional<std::string> FilePicker::typedName() const noexcept
{
    const std::string &name { nameField.text() };

    if (name.empty() || name == "." || name == ".." || name.find('/') != std::string::npos ||
        std::all_of(name.begin(), name.end(), [](unsigned char c){ return std::isspace(c); }))
        return std::nullopt;

    return name;
}

void FilePicker::focusInitial() noexcept
{
    if (m_options.kind == Kind::Save)
        nameField.focus();
    else
        setKeyboardFocus(true);
}

bool FilePicker::typing() const noexcept
{
    return nameField.editor.hasKeyboardFocus() || search.editor.hasKeyboardFocus();
}

/* ------------------------------------------ Actions ------------------------------------------ */

void FilePicker::openSelection(bool /*newWindow*/) noexcept
{
    const auto selected { selectedEntries() };

    if (selected.size() == 1 && IsFolder(*selected.front()))
    {
        go(selected.front()->path);
        return;
    }

    // Double clicking a file chooses it (saving: replaces it, once confirmed)
    if (!selected.empty())
        accept();
}

void FilePicker::accept() noexcept
{
    if (m_finished || stale())
        return;

    const auto selected { selectedEntries() };
    const bool oneFolder { selected.size() == 1 && IsFolder(*selected.front()) };
    std::error_code ec;

    switch (m_options.kind)
    {
    case Kind::Open:
    {
        // Folders: the one selected, else the one shown
        if (m_options.directory)
        {
            finish(std::vector<fs::path> { oneFolder ? selected.front()->path : folder() });
            return;
        }

        // A folder selected: shown (like Open in macOS's panels)
        if (oneFolder)
        {
            go(selected.front()->path);
            return;
        }

        std::vector<fs::path> files;

        for (const DeskEntry *e : selected)
            if (!IsFolder(*e))
                files.emplace_back(e->path);

        if (!files.empty())
            finish(std::move(files));
        return;
    }
    case Kind::Save:
    {
        // A folder selected (and no name copied from a file): gone into
        if (oneFolder && m_nameFrom.empty() && nameField.text() != selected.front()->path.filename().string())
        {
            go(selected.front()->path);
            return;
        }

        const auto name { typedName() };

        if (!name)
            return;

        const fs::path file { folder() / *name };

        // The name of a folder: shown
        if (fs::is_directory(file, ec))
        {
            go(file);
            return;
        }

        if (fs::exists(fs::symlink_status(file, ec)))
            confirmReplace({ file }, { file });
        else
            finish(std::vector<fs::path> { file });
        return;
    }
    case Kind::SaveFiles:
    {
        const fs::path dir { oneFolder ? selected.front()->path : folder() };
        std::vector<fs::path> files, existing;

        for (const auto &name : m_options.files)
        {
            files.emplace_back(dir / fs::path(name).filename());

            if (fs::exists(fs::symlink_status(files.back(), ec)))
                existing.emplace_back(files.back());
        }

        if (existing.empty())
            finish(std::move(files));
        else
            confirmReplace(existing, std::move(files));
        return;
    }
    }
}

void FilePicker::confirmReplace(const std::vector<fs::path> &existing, std::vector<fs::path> files) noexcept
{
    const std::string where { GetDesk()->displayName(existing.front().parent_path()) };
    std::string title, message;

    if (existing.size() == 1)
    {
        title = "“" + existing.front().filename().string() + "” already exists. Do you want to replace it?";
        message = "A file with the same name already exists in “" + where + "”. Replacing it will overwrite its current contents.";
    }
    else
    {
        title = std::to_string(existing.size()) + " files already exist. Do you want to replace them?";
        message = "Files with the same names already exist in “" + where + "”. Replacing them will overwrite their current contents.";
    }

    m_replaceDialog = std::make_unique<MDialog>(title, message);
    m_replaceDialog->setIcon("warning", AKTheme::SystemOrange);
    m_replaceDialog->addButton("Cancel", MDialog::Role::Cancel);
    m_replaceDialog->addButton("Replace", MDialog::Role::Default, [this, files = std::move(files)]{
        finish(files);
        return true;
    });
    m_replaceDialog->open(*this);
}

void FilePicker::cancel() noexcept
{
    finish(std::nullopt);
}

void FilePicker::finish(std::optional<std::vector<fs::path>> files) noexcept
{
    if (m_finished)
        return;

    m_finished = true;
    m_updateTimer.stop();

    std::optional<Result> result;

    if (files)
    {
        result.emplace();
        result->files = std::move(*files);
        result->filter = m_filter;
        result->choices = m_options.choices;

        for (size_t i = 0; i < m_choiceViews.size() && i < result->choices.size(); i++)
        {
            auto &choice { result->choices[i] };
            const auto &view { m_choiceViews[i] };

            if (view.checkBox)
                choice.value = view.checkBox->checked() ? "true" : "false";
            else if (view.popUp && view.popUp->selectedIndex() < choice.values.size())
                choice.value = choice.values[view.popUp->selectedIndex()].first;
        }
    }

    Log(CZInfo, CZLN, "File chooser {}", result ? "accepted" : "cancelled");

    // The callback may destroy the picker (later, see FileChooserPortal): nothing after it but unmapping
    auto done { std::move(m_done) };

    if (m_replaceDialog)
        m_replaceDialog->close();

    setMapped(false);

    if (done)
        done(std::move(result));
}

/* ------------------------------------------- Input ------------------------------------------- */

void FilePicker::keyboardKeyEvent(const CZKeyboardKeyEvent &e)
{
    // Typing a name, a search or a file's new name: the keys are the field's (Enter and Escape are
    // handled by them, not Open and Cancel)
    if (typing() || renameOwnsKey(e))
    {
        MToplevel::keyboardKeyEvent(e);
        return;
    }

    if (e.isPressed && !e.isRepeat)
    {
        switch (e.code)
        {
        case KEY_ESC:
            cancel();
            return;
        case KEY_ENTER:
        case KEY_KPENTER:
            accept();
            return;
        case KEY_W:
            if (CZKeymap::CtrlHeld())
            {
                cancel();
                return;
            }
            break;
        default:
            break;
        }
    }

    FolderWindow::keyboardKeyEvent(e);
}
