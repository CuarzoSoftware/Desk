#include <Nodes/PreviewPane.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/AK/AKScene.h>
#include <CZ/Core/CZKeymap.h>
#include <CZ/Core/Events/CZKeyboardKeyEvent.h>
#include <CZ/Core/Events/CZLayoutEvent.h>
#include <CZ/Core/Utils/CZStringUtils.h>
#include <algorithm>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <sys/stat.h>

static constexpr SkScalar Padding { 16.f };
static constexpr SkScalar SmallImage { 48.f }; // Style::Gallery
static constexpr SkScalar LabelWidth { 68.f };
static constexpr SkScalar RowGap { 8.f };

static void SetTextStyle(AKCoreTextEditor &text, SkScalar size, CZAdaptiveColor color, SkFontStyle weight = SkFontStyle::Normal()) noexcept
{
    skia::textlayout::TextStyle style { CZ::theme()->DefaultTextStyle };
    style.setFontSize(size);
    style.setFontStyle(weight);
    style.resetShadows();
    text.setTextStyle(style);
    text.setTextColor(color);
    text.setSelectionColor(AKTheme::SelectedTextBackground);
    text.layout().setFlexShrink(0.f);
}

PreviewPane::Row::Row(const std::string &text, AKNode *parent) noexcept :
    AKContainer(YGFlexDirectionColumn, false, parent),
    label(text, &line),
    separator(AKTheme::Separator, this)
{
    label.insertBefore(&value);
    layout().setFlexShrink(0.f);
    line.layout().setAlignItems(YGAlignFlexStart);
    line.layout().setGap(YGGutterColumn, RowGap);
    line.layout().setPadding(YGEdgeVertical, 5.f);
    separator.layout().setHeight(1.f);

    label.setPassive();
    label.setFontSize(11.f);
    label.setTextColor(AKTheme::SecondaryLabel);
    label.layout().setFlexShrink(0.f);
    label.layout().setWidth(LabelWidth);
    SetTextStyle(value, 11.f, AKTheme::Label);
    value.setTextAlign(skia::textlayout::TextAlign::kRight);
}

void PreviewPane::Row::setValue(const std::string &text) noexcept
{
    value.setText(text);
    setVisible(!text.empty());
}

PreviewPane::PreviewPane(Style style, AKNode *parent) noexcept : AKScroll(parent), m_style(style)
{
    setKeyboardScrolling(false);
    setScrollAxes(false, true);
    m_body.layout().setWidthPercent(100.f);
    m_body.layout().setFlexShrink(0.f);
    m_body.layout().setPadding(YGEdgeAll, Padding);

    m_image.layout().setFlexShrink(0.f);
    m_image.layout().setMargin(YGEdgeBottom, 14.f);

    if (m_style == Style::Gallery)
        m_image.layout().setWidth(SmallImage);

    const SkFontStyle bold { SkFontStyle::kBold_Weight, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant };

    SetTextStyle(m_name, 15.f, AKTheme::Label, bold);
    m_name.setMaxLines(3);
    SetTextStyle(m_kind, 12.f, AKTheme::SecondaryLabel);
    m_title.setPassive();
    m_title.setTextColor(AKTheme::Label);
    m_title.layout().setFlexShrink(0.f);
    m_title.layout().setAlignSelf(YGAlignFlexStart);
    m_kind.layout().setMargin(YGEdgeTop, 2.f);
    m_title.setFontSize(12.f);
    m_title.setFontStyle(bold);
    m_title.layout().setMargin(YGEdgeTop, 18.f);
    m_title.layout().setMargin(YGEdgeBottom, 2.f);
    m_body.setVisible(false);

    // A folder's items, a picture's size: read in the background
    GetDesk()->details->onInfoChanged.subscribe(this, [this](const std::filesystem::path &path){
        if (path == m_entry.path)
            updateInfo();
    });
}

void PreviewPane::layoutEvent(const CZLayoutEvent &e)
{
    AKScroll::layoutEvent(e);

    if (!e.changes.has(CZLayoutChangeSize))
        return;

    // The texts wrap at the pane's width
    const SkScalar width { std::max(1.f, layout().calculatedWidth() - 2.f * Padding) };
    m_name.setWrapWidth(width);
    m_kind.setWrapWidth(width);

    for (Row *row : { &m_created, &m_modified, &m_opened, &m_dimensions })
        row->value.setWrapWidth(std::max(1.f, width - LabelWidth - RowGap));
}

const AKCoreTextEditor *PreviewPane::focusedText() const noexcept
{
    for (const AKCoreTextEditor *text : { &m_name, &m_kind, &m_created.value, &m_modified.value, &m_opened.value, &m_dimensions.value })
        if (text->hasKeyboardFocus())
            return text;

    return nullptr;
}

bool PreviewPane::textFocused() const noexcept
{
    return focusedText() != nullptr;
}

bool PreviewPane::textOwnsKey(const CZKeyboardKeyEvent &e) const noexcept
{
    const auto *text { focusedText() };

    if (!text)
        return false;

    switch (e.code)
    {
    // Held for a shortcut
    case KEY_LEFTCTRL: case KEY_RIGHTCTRL: case KEY_LEFTSHIFT: case KEY_RIGHTSHIFT:
    case KEY_LEFTALT: case KEY_RIGHTALT: case KEY_LEFTMETA: case KEY_RIGHTMETA:
        return true;
    case KEY_A:
        return CZKeymap::CtrlHeld();
    case KEY_C:
        return CZKeymap::CtrlHeld() && text->hasSelection();
    // Extending the selection
    case KEY_LEFT: case KEY_RIGHT: case KEY_UP: case KEY_DOWN: case KEY_HOME: case KEY_END:
        return CZKeymap::ShiftHeld();
    default:
        return false;
    }
}

void PreviewPane::setEntry(const DeskEntry &entry, bool preview) noexcept
{
    m_image.setEntry(entry, preview);

    if (entry.path == m_entry.path && entry.modified == m_entry.modified && entry.size == m_entry.size && entry.kindName == m_entry.kindName && entry.name == m_entry.name)
        return;

    if (entry.path != m_entry.path)
        setOffset(0.f, 0.f);

    m_entry = entry;
    m_body.setVisible(true);
    m_name.setText(entry.name);
    updateInfo();

    struct statx st {};
    const UInt32 mask { STATX_BASIC_STATS | STATX_BTIME };

    // A broken link: its own dates
    if (statx(AT_FDCWD, entry.path.c_str(), 0, mask, &st) != 0 && statx(AT_FDCWD, entry.path.c_str(), AT_SYMLINK_NOFOLLOW, mask, &st) != 0)
        st = {};

    const auto date = [](std::int64_t time) { return time == 0 ? std::string {} : Desk::FormatDate(std::time_t(time)); };
    m_created.setValue(date((st.stx_mask & STATX_BTIME) ? st.stx_btime.tv_sec : 0));
    m_modified.setValue(date(st.stx_mtime.tv_sec));
    m_opened.setValue(date(st.stx_atime.tv_sec));
}

void PreviewPane::updateInfo() noexcept
{
    const bool folder { m_entry.isFolder() };
    const std::string info { GetDesk()->details->info(m_entry) };
    std::string text { m_entry.kindTitle() };

    if (const std::string size { folder ? info : m_entry.launcher ? std::string {} : CZStringUtils::FormatBytes(m_entry.size) }; !size.empty())
        text += " - " + size;

    m_kind.setText(text);
    m_dimensions.setValue(folder ? std::string {} : info);
}

void PreviewPane::clear() noexcept
{
    m_entry = {};
    m_image.clear();
    m_body.setVisible(false);
}
