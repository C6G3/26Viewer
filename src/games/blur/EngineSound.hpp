#pragma once

#include "viewer/core/Audio.hpp"
#include "viewer/core/Bytes.hpp"
#include "viewer/core/Error.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace viewer::games::blur {

/// What somebody does with the pedal of a car that stands still. Between two points it goes in a straight line.
struct Revving {
    struct Point {
        float at = 0; ///< In seconds.
        float value = 0;
    };
    std::vector<Point> revs;     ///< 1 stands for 10,000 a minute, or for the highest of this engine if `isToLimit`.
    std::vector<Point> throttle; ///< From 0 to 1.
    std::vector<Point> volume;
    bool isToLimit = false;
};

/// The engine of a car as the game plays it in a race: short loops for steady revs, faster or slower and faded into each other, by
/// what its two graphs say (audio/dat/*.dat, see AudioEntity.hpp). This plays them for any revs. Pops, the blow-off and damage are
/// left out.
class EngineSound {
public:
    /// Gives a file of the game or of an add-on by its path: "audio/dat/Dodge_V10_engine.dat".
    using Read = std::function<Result<ByteBuffer>(const std::string& path)>;

    /// `engine` and `exhaust` are the files of the graphs: "Dodge_V10_engine.dat".
    [[nodiscard]] static Result<EngineSound> open(const std::string& engine, const std::string& exhaust, const Read& read);

    /// As one hears it in the showroom: the exhaust in front, the engine far behind it, as loud as the game's own cars.
    [[nodiscard]] Result<AudioClip> inShowroom(const Revving& how) const;
    /// The highest revs that it has a loop for, per minute.
    [[nodiscard]] float highestRevs() const noexcept;

private:
    struct Parts;
    std::shared_ptr<const Parts> m_parts;
};

/// A recording as loud as the game's cars are in the showroom, which are all alike to the ear. A lone peak gets rounded, not cut.
[[nodiscard]] AudioClip asLoudAsInShowroom(const AudioClip& recording);

} // namespace viewer::games::blur
