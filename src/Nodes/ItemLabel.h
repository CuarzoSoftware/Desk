#ifndef ITEMLABEL_H
#define ITEMLABEL_H

#include <Core/Types.h>
#include <Core/ViewOptions.h>
#include <CZ/AK/Nodes/AKContainer.h>
#include <CZ/AK/Nodes/AKImageFrame.h>
#include <CZ/skia/modules/skparagraph/include/Paragraph.h>
#include <memory>
#include <string>
#include <vector>

/**
 * @brief The name under a desktop (or folder window) icon, like Finder's.
 *
 * Centered, up to DESK_LABEL_LINES lines (ellipsized). On the desktop (Style::Desktop) it's white
 * with a soft shadow so it reads over any picture. In a folder window (Style::Window) it has the
 * label color of the color scheme. Selected, each line gets a blue rounded highlight (gray, keeping
 * the label color, while a window isn't active).
 *
 * It can be at the right of the icon instead (left aligned), have another text size, and a line of
 * item info below the name (see IconOptions).
 *
 * Both looks are pre-rendered into images (the selected one the first time it's needed), at the
 * scale of the screen it's shown on (never a 2x image scaled down on a 1x screen), and kept
 * until the text, width or scale changes: selecting just swaps the image shown, without laying the text
 * out or blurring its shadow again (which is costly with many items, e.g. a rubber band selection).
 *
 * Its width is fixed (setWidth()), its height follows the text.
 */
class ItemLabel final : public AKContainer
{
public:
    enum class Style { Desktop, Window };

    /// What's behind it in a folder window (see IconViewOptions::background).
    enum class Backdrop
    {
        Default, ///< The window's background: the label color of the color scheme
        Light,   ///< A light color: dark text
        Dark,    ///< A dark color: light text
        Picture  ///< Like the desktop: white with a shadow
    };

    ItemLabel(AKNode *parent = nullptr, Style style = Style::Desktop) noexcept;

    void setText(const std::string &text) noexcept;
    const std::string &text() const noexcept { return m_text; }

    void setWidth(Int32 width) noexcept;

    /// The size, the alignment and whether there's item info (see setInfo()).
    void setOptions(const IconOptions &options) noexcept;

    /// The line below the name (shown with IconOptions::itemInfo).
    void setInfo(const std::string &info) noexcept;

    void setBackdrop(Backdrop backdrop) noexcept;

    void setSelected(bool selected) noexcept;
    bool selected() const noexcept { return m_selected; }

    void setOpacity(SkScalar opacity) noexcept { m_frame.setOpacity(opacity); }

    /// Its size (as wide as setWidth(), as tall as the text), known before it's laid out.
    SkISize size() const noexcept { return m_size; }

    /// Bounds of the visible text (the highlighted area), in node coordinates.
    SkRect textBounds() const noexcept;

protected:
    void colorSchemeEvent(const CZColorSchemeEvent &e) override;
    void windowStateEvent(const CZWindowStateEvent &e) override;

private:
    /// Index in m_looks of the look shown now.
    int lookIndex() const noexcept;
    SkScalar fontSize() const noexcept;
    SkFontStyle fontStyle() const noexcept;
    void dropLooks() noexcept;

    /// Lays the text out again (text or width changed) and drops the rendered looks.
    void update() noexcept;

    /// Shows the look for selected(), rendering it if needed.
    void showLook() noexcept;
    std::shared_ptr<RImage> renderLook(int look) noexcept;
    std::unique_ptr<skia::textlayout::Paragraph> buildParagraph(int look) const noexcept;
    std::unique_ptr<skia::textlayout::Paragraph> buildInfo() const noexcept;

    /// White with a shadow (the desktop, or a window with a picture).
    bool overPicture() const noexcept { return m_style == Style::Desktop || m_backdrop == Backdrop::Picture; }

    /// The color scheme of its text (see Backdrop).
    CZColorScheme textScheme() const noexcept;

    /// The highlight rect of each line (node coordinates), including the ellipsis.
    std::vector<SkRect> lineRects() const noexcept;

    // Shows the looks; checks the screen's scale right before its image is laid out each frame.
    class LookFrame final : public AKImageFrame
    {
    public:
        LookFrame(ItemLabel &label) noexcept : AKImageFrame(&label), label(label) {}
        ItemLabel &label;
    protected:
        void onSceneBegin() override;
    };

    /// Re-renders the looks if the screen's scale (@p scale) isn't the one they're for.
    void checkScale(Int32 scale) noexcept;

    LookFrame m_frame { *this };
    std::shared_ptr<RImage> m_looks[3];  // Normal, selected, selected in an inactive window
    Int32 m_looksScale { 0 };
    SkScalar m_ellipsisWidth { 0.f };
    std::unique_ptr<skia::textlayout::Paragraph> m_paragraph; // Layout (line metrics)
    SkISize m_size {};
    std::string m_text, m_info;
    IconOptions m_options;
    Backdrop m_backdrop { Backdrop::Default };
    Int32 m_infoY { 0 }; // The item info's line
    Int32 m_width { 96 };
    bool m_selected { false };
    Style m_style;
};

#endif // ITEMLABEL_H
