#pragma once

#include "viewer/core/Audio.hpp"
#include "viewer/core/Environment.hpp"
#include "viewer/core/Error.hpp"
#include "viewer/core/Image.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace viewer {

/// Something new for a game that takes no file of the game away: a folder of its own, or the same in a single file. A plugin
/// brings it into the game.
struct AddOn {
    std::filesystem::path path;
    std::string name;      ///< Its folder's, or its file's without the ending.
    std::string about;     ///< What it brings, if that can be read: "My Roadster".
    bool isPacked = false; ///< A single file.
    bool isOff = false;    ///< Switched off: the game leaves it out.
    std::uint64_t size = 0;
    std::size_t files = 0;
};

/// Takes an add-on away. Says what went wrong, or nothing.
using AddOnRemover = std::function<std::string(const std::filesystem::path&)>;

/// Where a new add-on goes.
struct AddOnTarget {
    std::filesystem::path folder;
    bool packed = false; ///< As a single file.
    /// For one that is there already under the same name, in either form: it goes when the new one is complete. Without this,
    /// that is an error (ErrorCode::Exists).
    AddOnRemover replace;
};

struct AddOnResult {
    std::filesystem::path path;
    std::vector<std::string> notes; ///< What is worth knowing about it, one line each.
    bool isComplete = true;         ///< Everything that the original has is in it.
};

/// Something of the game that a new add-on can start as.
struct AddOnStart {
    std::string id;    ///< For AddOnTools::create().
    std::string name;  ///< "Dodge Viper ACR"
    std::string group; ///< "Class A"
};

/// The colour of a car in a picture (0xRRGGBB). Nothing: the one it has.
using AddOnPaint = std::optional<std::uint32_t>;

/// How a game's menus can show a car.
enum class PortraitKind {
    Photo,      ///< The car itself, as in a photo.
    Silhouette, ///< Its outline in one colour, seen from the side. It has no paint, and mirrors nothing.
};

/// How the picture of a car for the game's menus is taken.
struct PortraitStyle {
    AddOnPaint paint = {};
    std::shared_ptr<const Environment> around = {}; ///< What paint, glass and chrome mirror. Nothing: Environment::street().
    PortraitKind kind = PortraitKind::Photo;
    bool isMatt = false; ///< They mirror nothing at all, and `around` doesn't count.
};

/// An add-on that has its picture for the game's menus taken again.
class AddOnPortrait {
public:
    virtual ~AddOnPortrait() = default;
    /// The picture that the game shows now.
    [[nodiscard]] virtual const Image& now() const noexcept = 0;
    /// The colour it has in the game at first. Nothing: it can't be painted there, its colours are a part of it.
    [[nodiscard]] virtual AddOnPaint ownPaint() const noexcept = 0;
    /// A new picture. This takes a moment, and the add-on stays as it is.
    [[nodiscard]] virtual Image take(const PortraitStyle& style) const = 0;
    /// Puts a picture into the add-on, in the place of the one it has.
    [[nodiscard]] virtual Result<void> save(const Image& picture) = 0;
};

/// How a car revs in the showroom of the game, when somebody chooses it there.
enum class RevStyle {
    AsIs,     ///< What is there already: the sound of an add-on, a .wav file, or the game's recording.
    Recorded, ///< The game's recording of this engine, from its showroom. A new add-on starts with it.
    Once,     ///< Made of what the engine plays in a race: one touch of the pedal,
    Twice,    ///< two of them,
    Full,     ///< or all the way up.
};

/// An add-on whose car gets another sound for the showroom.
class AddOnRev {
public:
    virtual ~AddOnRev() = default;
    /// What one hears now. Without samples: it isn't known.
    [[nodiscard]] virtual const AudioClip& now() const noexcept = 0;
    /// What the add-on itself has that a sound can be made of: its engine, and recordings. For AddOnTools::revOf().
    [[nodiscard]] virtual const std::vector<AddOnStart>& own() const noexcept = 0;
    /// Puts a sound into the add-on, in the place of the one it has.
    [[nodiscard]] virtual Result<void> save(const AudioClip& sound) = 0;
};

/// What can be done with the add-ons of one game (Game::addOnTools). Every function leaves what it reads as it is.
class AddOnTools {
public:
    using Progress = std::function<void(const std::string& what)>;

    virtual ~AddOnTools() = default;

    /// Where the game's plugin looks for add-ons.
    [[nodiscard]] virtual std::filesystem::path folder(const std::filesystem::path& install) const = 0;
    /// The ending of an add-on in a single file, without the dot: "pak".
    [[nodiscard]] virtual std::string packedExtension() const = 0;
    /// Whether a folder or an archive is an add-on, by the names of what is directly in it. This is quick, for a menu; look()
    /// reads it.
    [[nodiscard]] virtual bool isAddOn(const std::vector<std::string>& names) const = 0;
    /// Everything that lies there, by name.
    [[nodiscard]] virtual std::vector<AddOn> list(const std::filesystem::path& install) const = 0;
    /// What is known about the add-on at this place, wherever that is. Nothing: it is none.
    [[nodiscard]] virtual std::optional<AddOn> look(const std::filesystem::path& place) const = 0;

    /// Makes a single file of an add-on in a folder, and checks that everything is in it.
    [[nodiscard]] virtual Result<AddOnResult> pack(const std::filesystem::path& from, const AddOnTarget& to,
                                                   const Progress& progress = {}) const = 0;
    /// Makes a folder of an add-on in a single file.
    [[nodiscard]] virtual Result<AddOnResult> unpack(const std::filesystem::path& from, const AddOnTarget& to,
                                                     const Progress& progress = {}) const = 0;

    /// The endings of files that can be made into add-ons, without the dot.
    [[nodiscard]] virtual std::vector<std::string> convertible() const { return {}; }
    /// What that is, in a sentence for the user.
    [[nodiscard]] virtual std::string aboutConverting() const { return {}; }
    /// Makes an add-on of such a file, under its name. The game has to be there: parts of it can be the game's. `style` is for
    /// its picture in the menus.
    [[nodiscard]] virtual Result<AddOnResult> convert(const std::filesystem::path& install, const std::filesystem::path& from,
                                                      const AddOnTarget& to, const PortraitStyle& style = {}, const Progress& progress = {}) const
    {
        (void)install, (void)from, (void)to, (void)style, (void)progress;
        return fail(ErrorCode::Unsupported, "this game's add-ons can't be made of other files");
    }

    /// What a new add-on can start as: things of the game, and its add-ons.
    [[nodiscard]] virtual Result<std::vector<AddOnStart>> starts(const std::filesystem::path& install) const
    {
        (void)install;
        return std::vector<AddOnStart>();
    }
    /// The same for an add-on that lies anywhere. An error says why none can start as this one.
    [[nodiscard]] virtual Result<AddOnStart> asStart(const std::filesystem::path& place) const
    {
        (void)place;
        return fail(ErrorCode::Unsupported, "add-ons for this game can't be started here");
    }
    /// A new add-on called `name`: `start` as the game has it, and a file or a description for everything one can add. `style` is
    /// for its picture in the menus. One that starts as another add-on gets all that is in there, its picture too, under names of
    /// its own.
    [[nodiscard]] virtual Result<AddOnResult> create(const std::filesystem::path& install, const std::string& start,
                                                     const std::string& name, const AddOnTarget& to, const PortraitStyle& style = {},
                                                     const Progress& progress = {}) const
    {
        (void)install, (void)start, (void)name, (void)to, (void)style, (void)progress;
        return fail(ErrorCode::Unsupported, "add-ons for this game can't be started here");
    }

    /// Whether the game shows a picture of each add-on in its menus.
    [[nodiscard]] virtual bool hasPortraits() const noexcept { return false; }
    /// Opens the add-on at this place, wherever that is, to take its picture again.
    [[nodiscard]] virtual Result<std::unique_ptr<AddOnPortrait>> portrait(const std::filesystem::path& install, const std::filesystem::path& place) const
    {
        (void)install, (void)place;
        return fail(ErrorCode::Unsupported, "this game's add-ons have no pictures");
    }

    /// Whether one hears the cars in the game's showroom.
    [[nodiscard]] virtual bool hasRevs() const noexcept { return false; }
    /// Opens the add-on at this place, wherever that is, to give it another sound for that.
    [[nodiscard]] virtual Result<std::unique_ptr<AddOnRev>> rev(const std::filesystem::path& install, const std::filesystem::path& place) const
    {
        (void)install, (void)place;
        return fail(ErrorCode::Unsupported, "one doesn't hear this game's add-ons in a showroom");
    }
    /// Such a sound, made of something in starts() or AddOnRev::own(), or of an add-on or a .wav file anywhere (its path).
    [[nodiscard]] virtual Result<AudioClip> revOf(const std::filesystem::path& install, const std::string& from, RevStyle style) const
    {
        (void)install, (void)from, (void)style;
        return fail(ErrorCode::Unsupported, "one doesn't hear this game's add-ons in a showroom");
    }
};

/// Turns an add-on into its other form, a folder into a file and a file into a folder. There is one of it afterwards: the new one
/// goes into the game's folder for add-ons, and an original that lies in there is given to `remove`. An original anywhere else
/// stays. Without a game (`install` is empty) the new one goes next to it. With `replace`, `remove` gets another one of the same
/// name, too. When something can't be taken away, a note says so.
[[nodiscard]] Result<AddOnResult> changeForm(const AddOnTools& tools, const std::filesystem::path& install, const std::filesystem::path& place,
                                             bool replace, const AddOnRemover& remove, const AddOnTools::Progress& progress = {});

} // namespace viewer
