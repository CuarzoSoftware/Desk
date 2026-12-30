#ifndef PREVIEWPANE_H
#define PREVIEWPANE_H

#include <Core/Desk.h>
#include <Nodes/PreviewImage.h>
#include <CZ/AK/Nodes/AKCoreTextEditor.h>
#include <CZ/AK/Nodes/AKScroll.h>
#include <CZ/AK/Nodes/AKSolidColor.h>
#include <CZ/AK/Nodes/AKText.h>

/**
 * @brief The details of a file, like Finder's preview column: its name, kind, size, dates and
 *        dimensions, as text that can be selected and copied.
 *
 * Under a large image of it as the last column of the column view (see ColumnsView), or next to a small
 * one at the side of the gallery, which shows it large already (see GalleryView).
 */
class PreviewPane final : public AKScroll
{
public:
    enum class Style { Column, Gallery };

    PreviewPane(Style style, AKNode *parent = nullptr) noexcept;

    /// Shows @p entry (@p preview: its thumbnail instead of its type's icon).
    void setEntry(const DeskEntry &entry, bool preview) noexcept;

    /// Shows nothing.
    void clear() noexcept;

    /// Whether @p pos (surface coordinates) is over the file's image.
    bool imageContains(const SkPoint &pos) const noexcept { return m_image.imageContains(pos); }

    /// Whether one of its texts has the keyboard (it was clicked).
    bool textFocused() const noexcept;

    /// Whether that text uses @p e (e.g. ⌃C with something selected).
    bool textOwnsKey(const CZKeyboardKeyEvent &e) const noexcept;

protected:
    void layoutEvent(const CZLayoutEvent &e) override;

private:
    // [label][value], a line below
    struct Row final : public AKContainer
    {
        Row(const std::string &text, AKNode *parent) noexcept;
        void setValue(const std::string &text) noexcept;
        AKContainer line { YGFlexDirectionRow, false, this };
        AKText label;
        AKCoreTextEditor value { "", &line };
        AKSolidColor separator;
    };

    const AKCoreTextEditor *focusedText() const noexcept;
    void updateInfo() noexcept;

    Style m_style;
    DeskEntry m_entry;
    AKContainer m_body { YGFlexDirectionColumn, false, this };
    PreviewImage m_image { PreviewImage::Sizing::Width, &m_body };
    AKCoreTextEditor m_name { "", &m_body };
    AKCoreTextEditor m_kind { "", &m_body };
    AKText m_title { "Information", &m_body };
    Row m_created { "Created", &m_body };
    Row m_modified { "Modified", &m_body };
    Row m_opened { "Last opened", &m_body };
    Row m_dimensions { "Dimensions", &m_body };
};

#endif // PREVIEWPANE_H
