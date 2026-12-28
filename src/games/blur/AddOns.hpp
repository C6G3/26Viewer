#pragma once

#include "viewer/core/AddOns.hpp"
#include "viewer/core/Bytes.hpp"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace viewer::games::blur {

/// Add-ons as the plugin BlurAddOns brings them into Blur (https://github.com/C6G3/BlurAddOns): what lies in the folder "addons"
/// next to Blur.exe, each in a folder of its own or in a .pak file.
class BlurAddOnTools final : public AddOnTools {
public:
    std::filesystem::path folder(const std::filesystem::path& install) const override { return install / "addons"; }
    std::string packedExtension() const override { return "pak"; }
    bool isAddOn(const std::vector<std::string>& names) const override;
    std::vector<AddOn> list(const std::filesystem::path& install) const override;
    std::optional<AddOn> look(const std::filesystem::path& place) const override;
    Result<AddOnResult> pack(const std::filesystem::path& from, const AddOnTarget& to, const Progress& progress) const override;
    Result<AddOnResult> unpack(const std::filesystem::path& from, const AddOnTarget& to, const Progress& progress) const override;

    std::vector<std::string> convertible() const override { return {"blurcar"}; }
    std::string aboutConverting() const override { return "Make an add-on from Map Builder's .blurcar vehicles"; }
    Result<AddOnResult> convert(const std::filesystem::path& install, const std::filesystem::path& from, const AddOnTarget& to,
                                const PortraitStyle& style, const Progress& progress) const override;
    Result<std::vector<AddOnStart>> starts(const std::filesystem::path& install) const override;
    Result<AddOnStart> asStart(const std::filesystem::path& place) const override;
    Result<AddOnResult> create(const std::filesystem::path& install, const std::string& start, const std::string& name,
                               const AddOnTarget& to, const Progress& progress) const override;
    bool hasPortraits() const noexcept override { return true; }
    Result<std::unique_ptr<AddOnPortrait>> portrait(const std::filesystem::path& install, const std::filesystem::path& place) const override;
    bool hasRevs() const noexcept override { return true; }
    Result<std::unique_ptr<AddOnRev>> rev(const std::filesystem::path& install, const std::filesystem::path& place) const override;
    Result<AudioClip> revOf(const std::filesystem::path& install, const std::string& from, RevStyle style) const override;
};

/// The files of a new add-on, before they are written.
struct AddOnFiles {
    std::vector<std::pair<std::string, ByteBuffer>> files; ///< Path in the add-on, with /.
    std::vector<std::string> notes;
};

/// Whether one called `name` can be written there: an error if there is one already. Asked before the work begins.
[[nodiscard]] Result<void> hasRoom(const std::string& name, const AddOnTarget& to);
/// Writes them as a folder or a .pak called `name`.
[[nodiscard]] Result<AddOnResult> writeAddOn(const AddOnFiles& files, const std::string& name, const AddOnTarget& to);

/// Everything in an add-on, wherever it is, with the paths the way add-ons write them.
[[nodiscard]] Result<AddOnFiles> readAddOn(const std::filesystem::path& place);

/// Writes files of an add-on anew, a folder or a .pak. With `keepsOld` the old ones are kept (AddOnPortrait::save), and it says
/// where. Files that a .pak doesn't have can't be put into it.
[[nodiscard]] Result<std::filesystem::path> changeAddOnFiles(const std::filesystem::path& install, const std::filesystem::path& place,
                                                             const AddOnFiles& changed, bool keepsOld = true);

/// Whether the file with this path is one of the add-on's data tables.
[[nodiscard]] bool isAddOnTable(const std::string& path);

/// What is in one is a car, and all of it under another name: the game can have both. An error says why it can't be used.
[[nodiscard]] Result<AddOnFiles> renamedAddOn(const class GameFiles& game, AddOnFiles from, const std::string& name);

/// The path of a file in a .pak, which has it in small letters, the way add-ons write it: "bluraddons.ini" -> "BlurAddOns.ini".
[[nodiscard]] std::string usualName(std::string_view path);

/// A name that a folder or a .pak can have and that the game can open: letters without accents.
[[nodiscard]] std::string plainAddOnName(std::string_view name);

} // namespace viewer::games::blur
