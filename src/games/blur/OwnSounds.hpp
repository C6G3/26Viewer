#pragma once

#include "GameFiles.hpp"

#include "viewer/core/Audio.hpp"

#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace viewer::games::blur {

/// Recordings that take the place of a car's sounds: its engine, and what else Blur Map Builder lets one change.
struct Recordings {
    std::map<std::string, AudioClip> clips; ///< By kind, as in a .blurcar: "engine", "turbo_bov", "tyre_skid"...
    double revs = 3000;                     ///< At which the engine was recorded, per minute.
};

/// What makes a car sound like that, in its add-on.
struct OwnSounds {
    std::vector<std::pair<std::string, ByteBuffer>> files; ///< By path.
    std::set<std::uint32_t> records;                       ///< The numbers of the records in them.
    json::Value fields;                                    ///< For the car's record.
    std::set<std::string> used;                            ///< The kinds that the car has a sound for.
};

/// The game puts the sound of a car together from many short ones: an engine from loops for several revs, for example. This copies
/// all that belongs to the sounds that change, and makes the new ones as long and as loud as those of the game. `car` holds the values
/// of its AmaxVehicle, and `key` is what its files are called.
[[nodiscard]] Result<OwnSounds> ownSounds(const GameFiles& game, const json::Value& car, const Recordings& recordings, const std::string& key);

/// A loop made of a recording, `most` samples long at most, that ends where it begins. It is read `speed` times as fast as it was
/// recorded. (In the header for the tests.)
[[nodiscard]] std::vector<float> loopOf(const AudioClip& recording, double speed, std::size_t most);

} // namespace viewer::games::blur
