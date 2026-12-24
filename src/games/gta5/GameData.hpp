#pragma once

#include "viewer/core/ContentRegistry.hpp"

namespace viewer::games::gta5 {

/// The game's binary data files as XML, the way CodeWalker writes them: resources with their own description
/// ("META": .ymap, .ytyp, many .ymt), "PSO" files (.ymt, .ymf, .meta) and "RBF" files. Numbers, names, choices
/// and switches can be changed and written back.
class GameDataDecompiler final : public TextDecompiler {
public:
    std::string_view name() const noexcept override { return "GTA V game data"; }
    bool canDecompile(std::string_view extension, ByteSpan data) const override;
    Result<std::string> decompile(ByteSpan data) const override;
    bool canRecompile() const noexcept override { return true; }
    Result<ByteBuffer> recompile(ByteSpan original, std::string_view text, const DecompileContext& context) const override;
    std::string_view editHint() const noexcept override
    {
        return "Numbers, names (hashes), choices and switches can be changed. Texts, and what is there at all, must "
               "stay as it is.";
    }
    TextSyntax syntax() const noexcept override { return TextSyntax::Xml; }
};

/// Texts (.gxt2), one per line: "0x1A2B3C4D = Adder", or with the text's name where it is known. Texts can be
/// changed, added and removed.
class TextTableDecompiler final : public TextDecompiler {
public:
    std::string_view name() const noexcept override { return "GTA V texts"; }
    bool canDecompile(std::string_view extension, ByteSpan data) const override;
    Result<std::string> decompile(ByteSpan data) const override;
    bool canRecompile() const noexcept override { return true; }
    Result<ByteBuffer> recompile(ByteSpan original, std::string_view text, const DecompileContext& context) const override;
    std::string_view editHint() const noexcept override
    {
        return "One text per line: name = text. Add lines for new texts; a car's name in the game is the text called "
               "like its gameName in vehicles.meta.";
    }
    TextSyntax syntax() const noexcept override { return TextSyntax::Ini; }
};

} // namespace viewer::games::gta5
