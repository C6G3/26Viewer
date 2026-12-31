#pragma once

#include "viewer/core/ContentRegistry.hpp"

namespace viewer::games::blur {

/// What the places in a font table are parts of, in pixels: `slots` are the 28 bytes for each character of a font whose sheet is so
/// large. The tool that made the game's own table divided by one pixel too few (511 for 512), so that the letters far to the right and
/// down are drawn up to a pixel beside where they are. (Later tables have pixels in them; Blur.exe divides those by the whole size.)
struct SheetUnits {
    float x = 1, y = 1;
};
[[nodiscard]] SheetUnits sheetUnits(ByteSpan slots, std::uint32_t width, std::uint32_t height);

/// Blur's font tables (ui/data/ui_font_*.dat): for each font drawn from an
/// atlas texture (in the matching .bpr), where every character sits in the
/// atlas, its spacing, and the kerning pairs — shown as text.
class UiFontTableDecompiler final : public TextDecompiler {
public:
    std::string_view name() const noexcept override { return "Blur font table"; }
    bool canDecompile(std::string_view extension, ByteSpan data) const override;
    Result<std::string> decompile(ByteSpan data) const override;
    /// Names, sizes, the atlas rectangles, spacing and kerning can be edited.
    bool canRecompile() const noexcept override { return true; }
    Result<ByteBuffer> recompile(ByteSpan original, std::string_view text, const DecompileContext& context) const override;
};

} // namespace viewer::games::blur
