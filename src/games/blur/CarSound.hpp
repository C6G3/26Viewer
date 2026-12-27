#pragma once

#include "GameFiles.hpp"

#include "viewer/core/Audio.hpp"

#include <map>
#include <string>
#include <string_view>

namespace viewer::games::blur {

/// The engine that one of the game's cars sounds like, as people write it: "Dodge V10". `car` holds the values of its
/// AmaxVehicle. Empty when the game doesn't say.
[[nodiscard]] std::string engineOf(const GameFiles& game, const json::Value& car);

/// How that car revs when it is chosen in the showroom: its engine and its exhaust together, each as loud as it is there.
[[nodiscard]] Result<AudioClip> showroomRev(const GameFiles& game, const json::Value& car);

/// The start of a recording, as long as a car revs in the showroom, and quiet at the end.
[[nodiscard]] AudioClip shortRev(const AudioClip& recording);

/// Other names for sounds, so that two cars can have them: banks (.baf) and what plays them (.dat) go by their names. They stay
/// as long as they were, because they stand in the middle of these files.
class SoundNames {
public:
    /// `key`: what the car is called that the sounds are for.
    explicit SoundNames(std::string key) : m_key(std::move(key)) {}

    /// Gives a name without its ending ("Dodge_V10_engine") another one. Names that begin with `common` begin alike afterwards, too.
    void add(std::string_view name, std::string_view common);
    /// The new name of a file, a bank or a graph, or the same when it has none.
    [[nodiscard]] std::string of(std::string_view name) const;
    /// The same for a file with its ending: "Dodge_V10.baf".
    [[nodiscard]] std::string ofFile(std::string_view file) const;

    /// Puts the new names into a bank, a graph (.dat), and a list of banks (.wbl).
    void putIntoBank(ByteBuffer& bank) const;
    void putIntoGraph(ByteBuffer& graph) const;
    [[nodiscard]] std::string putIntoList(std::string_view list) const;

private:
    /// Letters that nobody else has: the start of the key, then some that depend on all of it.
    [[nodiscard]] std::string likeKey(std::size_t length, std::string_view salt) const;

    std::string m_key;
    std::map<std::string, std::string> m_names; ///< In small letters -> new.
};

} // namespace viewer::games::blur
