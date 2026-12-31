#pragma once

#include "viewer/core/Bytes.hpp"
#include "viewer/core/Error.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace viewer {

/// A vector (outline) font: each character's shape as closed contours of
/// straight and curved segments, with its spacing and the kerning between pairs.
/// Units are the font's own; y points up from below the baseline.
struct Font {
    /// A contour point, as fonts store them: a point on the outline, or the
    /// control point(s) of the curve leading to the next point on it.
    struct Point {
        enum class Kind : std::uint8_t {
            On,        ///< On the outline; a straight line leads to it.
            Quadratic, ///< Control point of a quadratic curve to the next point.
            Cubic,     ///< First of two control points of a cubic curve to the point after the next.
        };
        float x = 0;
        float y = 0;
        Kind kind = Kind::On;
    };
    struct Glyph {
        char32_t code = 0; ///< Unicode code point.
        float leftSpace = 0;
        float width = 0;
        float rightSpace = 0;
        std::vector<std::vector<Point>> contours; ///< x from 0 at the glyph's left edge.

        /// How far the pen moves on after drawing this character.
        [[nodiscard]] float advance() const noexcept { return leftSpace + width + rightSpace; }
    };
    struct Kerning {
        char32_t left = 0;
        char32_t right = 0;
        float amount = 0; ///< Added to the advance between `left` and `right`.
    };

    std::string name;
    float baseline = 0;   ///< Height of the baseline in font units.
    float lineHeight = 0; ///< Height of a line (the font's em box).
    std::vector<Glyph> glyphs;
    std::vector<Kerning> kerning;
    std::vector<std::string> notes;

    [[nodiscard]] const Glyph* find(char32_t code) const noexcept;
    [[nodiscard]] float kern(char32_t left, char32_t right) const noexcept;
};

/// Reads a font file.
class FontDecoder {
public:
    virtual ~FontDecoder() = default;
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
    [[nodiscard]] virtual bool canDecode(std::string_view extension, ByteSpan data) const = 0;
    [[nodiscard]] virtual Result<Font> decode(ByteSpan data) const = 0;

    /// The extension of the files that rebuild() writes ("pf"). Empty: it can't write any.
    [[nodiscard]] virtual std::string_view writes() const noexcept { return {}; }
    /// `font` as a file of this format. `original` is the file whose place it takes: the letters get its size and its
    /// baseline, and characters that only it has stay. Without one (empty), a new file called `name`. What the user should
    /// know goes into `notes`.
    [[nodiscard]] virtual Result<ByteBuffer> rebuild(ByteSpan original, const Font& font, std::string_view name,
                                                     std::vector<std::string>& notes) const
    {
        (void)original;
        (void)font;
        (void)name;
        (void)notes;
        return std::unexpected(Error{ErrorCode::Unsupported, "fonts of this kind can't be written"});
    }
};

/// Fonts whose letters are pictures on sheets: a table says where each of them stands, and the sheets are textures in a file
/// beside it.
class SheetFontFormat {
public:
    virtual ~SheetFontFormat() = default;

    /// A font in a table.
    struct Entry {
        std::string name;
        std::string about; ///< What the game uses it for: "titles". Empty when nobody knows.
    };
    /// The two files.
    struct Files {
        ByteBuffer table;
        ByteBuffer sheets;
    };

    [[nodiscard]] virtual bool canRead(std::string_view extension, ByteSpan table) const = 0;
    [[nodiscard]] virtual Result<std::vector<Entry>> list(ByteSpan table) const = 0;
    /// What the file with the sheets is called: "ui_font_eur.dat" -> "ui_font_eur.bpr".
    [[nodiscard]] virtual std::string sheetsOf(std::string_view table) const = 0;
    /// Both files with font `index` of the table drawn anew as `font`: as large as before and on the same line. Characters that
    /// only the old one has stay. What the user should know goes into `notes`.
    [[nodiscard]] virtual Result<Files> rebuild(ByteSpan table, ByteSpan sheets, std::size_t index, const Font& font,
                                                std::vector<std::string>& notes) const = 0;
};

namespace fonts {

/// Whether these are the first bytes of a font that other programs know: TrueType, OpenType, a collection of them, a web font
/// or a PostScript font.
[[nodiscard]] bool isFontFile(ByteSpan data) noexcept;

/// Reads such a file: all characters it has, and the kerning between those of Latin, Greek and Cyrillic writing. Of a
/// collection, the first font.
[[nodiscard]] Result<Font> read(ByteSpan data);

/// The font as a TrueType file (.ttf), which Windows, web browsers and font editors open. Curves of the third degree become
/// ones of the second that lie closer than the eye can see.
[[nodiscard]] Result<ByteBuffer> toTrueType(const Font& font);

/// How high the letters of a font are, by one that stands on the line and is as high as a capital.
struct Capital {
    char32_t code = 0;
    float foot = 0, top = 0; ///< In the font's units.
};
/// The first of H, E, I, N, 1 and 0 that `font` has (and that `isGood` for the caller, if that is asked). Nothing: it has none.
[[nodiscard]] std::optional<Capital> capitalOf(const Font& font, const std::function<bool(char32_t)>& isGood = {});

/// The characters that people write with: Western writing first, then what else of Latin, Cyrillic and Greek the font has.
[[nodiscard]] std::vector<char32_t> usualCharacters(const Font& font, std::size_t most);

/// A character as grey pixels.
struct Letter {
    int left = 0; ///< Where the first column is, from the pen.
    int top = 0;  ///< Where the first row is, upwards from the line that letters stand on.
    int width = 0, height = 0;
    std::vector<std::uint8_t> coverage; ///< 0 to 255, row by row from the top.
};
/// Draws characters with `scale` pixels to a unit of the font, one Letter for each glyph. `foot`: where the line is in the font.
[[nodiscard]] Result<std::vector<Letter>> draw(std::span<const Font::Glyph* const> glyphs, float scale, float foot);

/// Fonts that other programs know, for the viewer.
class OutlineFontDecoder final : public FontDecoder {
public:
    std::string_view name() const noexcept override { return "Font file"; }
    bool canDecode(std::string_view extension, ByteSpan data) const override
    {
        (void)extension;
        return isFontFile(data);
    }
    Result<Font> decode(ByteSpan data) const override { return read(data); }
};

} // namespace fonts

} // namespace viewer
