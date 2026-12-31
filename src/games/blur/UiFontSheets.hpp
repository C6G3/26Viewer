#pragma once

#include "viewer/core/Font.hpp"

namespace viewer::games::blur {

/// The fonts of most of Blur's texts: letters on sheets in ui_font_eur.bpr, and where they are in ui_font_eur.dat. Another font can
/// take the place of one. See docs/formats/blur.md.
class UiFontSheets final : public SheetFontFormat {
public:
    bool canRead(std::string_view extension, ByteSpan table) const override;
    Result<std::vector<Entry>> list(ByteSpan table) const override;
    std::string sheetsOf(std::string_view table) const override;
    Result<Files> rebuild(ByteSpan table, ByteSpan sheets, std::size_t index, const Font& font, std::vector<std::string>& notes) const override;
};

} // namespace viewer::games::blur
