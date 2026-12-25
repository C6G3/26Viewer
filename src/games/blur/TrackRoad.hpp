#pragma once

#include "viewer/core/Error.hpp"
#include "viewer/core/Json.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace viewer::games::blur {

/// A place on the ground: x to the right, z forward (metres).
struct GroundPoint {
    double x = 0;
    double z = 0;
};

/// A cell of a square grid on the ground, and what is known for some of the cells.
using GridCell = std::pair<int, int>;
struct GridCellHash {
    std::size_t operator()(const GridCell& cell) const noexcept
    {
        const auto x = static_cast<std::uint32_t>(cell.first), z = static_cast<std::uint32_t>(cell.second);
        return std::hash<std::uint64_t>{}((std::uint64_t{x} << 32 | z) * 0x9E3779B97F4A7C15ull);
    }
};
template <typename T>
using Grid = std::unordered_map<GridCell, T, GridCellHash>;

/// A road of a custom track the way Blur Map Builder makes it from its maker's points: a smooth line through them,
/// known every 4 metres. Left and right are as seen when driving.
class TrackRoad {
public:
    static constexpr double kStep = 4.0;

    /// One of the points that the road is drawn through.
    struct Control {
        double x = 0;
        double z = 0;
        double width = 60;
        double height = 0;
        double corner = 0; ///< Above 0: an even bend with at least this radius instead of a smooth line.
        double tilt = 0;   ///< Degrees; above 0 the left side is up.
    };
    struct Sample {
        GroundPoint at;
        double width = 0;
        double height = 0;
        double heading = 0; ///< Radians from z towards x.
        double tilt = 0;    ///< Degrees, as its maker set it.
        double slope = 0;   ///< Metres up per metre to the left, as it is built.
    };
    /// Where the road meets itself: the later part goes over the earlier one.
    struct Crossing {
        std::size_t over = 0;
        std::size_t under = 0;
        double flat = 0; ///< So far from it the bridge is level (metres).
    };

    TrackRoad() = default;
    /// Fails when there are too few points, or the road would be longer than any game could take.
    static Result<TrackRoad> through(std::vector<Control> points, bool bridges, bool closed);

    [[nodiscard]] const std::vector<Sample>& samples() const noexcept { return m_samples; }
    [[nodiscard]] double length() const noexcept { return m_length; }
    [[nodiscard]] bool closed() const noexcept { return m_closed; } ///< Its end joins its start.
    [[nodiscard]] const std::vector<Crossing>& crossings() const noexcept { return m_crossings; }

    /// The road `distance` metres from its start, `left` metres beside its middle.
    [[nodiscard]] Sample at(double distance, double left = 0) const;
    /// How high its surface is `left` metres beside the middle of a sample.
    [[nodiscard]] double surface(std::size_t sample, double left) const;
    /// The direction to the left of a sample.
    [[nodiscard]] GroundPoint leftOf(std::size_t sample) const;
    /// The line along one side (1 left, -1 right), `beyond` metres outside of the road, without the loops that a
    /// tight bend would give it.
    [[nodiscard]] std::vector<GroundPoint> edge(int side, double beyond = 0) const;
    /// The nearest sample to a place, and how far to the left of it the place is.
    [[nodiscard]] std::pair<std::size_t, double> project(GroundPoint place) const;

private:
    friend class CustomTrack;

    void findCrossings();
    void makeBridge(const Crossing& crossing);
    /// Where between two samples a distance is: the first, the second and how far from one to the other.
    struct Between {
        std::size_t from = 0;
        std::size_t to = 0;
        double part = 0;
    };
    [[nodiscard]] Between between(double distance) const;

    std::vector<Sample> m_samples;
    std::vector<Crossing> m_crossings;
    double m_length = 0;
    bool m_closed = false;
};

/// Looks up quickly how deep inside a road a place is.
class RoadArea {
public:
    explicit RoadArea(const TrackRoad& road);
    struct Depth {
        double inside = -1e9; ///< Metres to the nearest side; below 0 outside.
        double height = 0;    ///< Of the road there.
    };
    [[nodiscard]] Depth at(GroundPoint place) const;

private:
    const TrackRoad& m_road;
    Grid<std::vector<std::size_t>> m_cells;
    int m_reach = 1;
};

/// The roads of a custom track: the main road, its branches and what divides its lanes.
class CustomTrack {
public:
    /// `map` is the "map.json" of a .blurmap file.
    static Result<CustomTrack> from(const json::Value& map);

    [[nodiscard]] const TrackRoad& road() const noexcept { return m_road; }
    [[nodiscard]] const std::vector<TrackRoad>& branches() const noexcept { return m_branches; }
    [[nodiscard]] const std::vector<TrackRoad>& dividers() const noexcept { return m_dividers; }
    using Span = std::pair<double, double>; ///< From one distance along the main road to another.
    /// Where the main road is divided into lanes.
    [[nodiscard]] const std::vector<Span>& splits() const noexcept { return m_splits; }
    /// The samples of the main road that the race starts and ends at (the same one for laps).
    [[nodiscard]] std::size_t start() const noexcept { return m_start; }
    [[nodiscard]] std::size_t finish() const noexcept { return m_finish; }
    [[nodiscard]] int laps() const noexcept { return m_laps; } ///< 0: from the start to the finish, once.
    /// Metres driven in a race: all laps together.
    [[nodiscard]] double raceLength() const noexcept;

private:
    [[nodiscard]] Span branchSpan(const json::Value& branch) const;
    [[nodiscard]] Span splitSpan(const json::Value& split) const;
    void placeRace(const json::Value& map);
    /// Gives the road the tilt its points ask for, but for the places where it has to meet something level.
    void tiltRoad(const json::Value& map);
    [[nodiscard]] Result<TrackRoad> branchFrom(const json::Value& branch) const;
    /// A branch leaves and joins the road at the road's own height.
    void levelEnds(TrackRoad& branch) const;
    void addDividers(const json::Value& split);

    TrackRoad m_road;
    std::vector<TrackRoad> m_branches;
    std::vector<TrackRoad> m_dividers;
    std::vector<Span> m_splits;
    std::size_t m_start = 0;
    std::size_t m_finish = 0;
    int m_laps = 0;
};

/// The hills of a custom track: heights every 8 metres, smoothed, and flat beside its roads.
class CustomHills {
public:
    static constexpr double kStep = 8.0;

    CustomHills(const json::Value& map, const CustomTrack& track);

    [[nodiscard]] bool empty() const noexcept { return m_heights.empty(); }
    [[nodiscard]] const Grid<double>& heights() const noexcept { return m_heights; }
    [[nodiscard]] double at(GroundPoint place) const;
    /// What the ground is made of where it is this steep (the upwards part of its normal): "grass", "rock"…
    [[nodiscard]] std::string ground(GroundPoint place, double up) const;

private:
    struct Beside {
        GroundPoint at;
        double halfWidth = 0;
    };
    Grid<double> m_heights;
    Grid<std::string> m_painted;
    Grid<std::vector<Beside>> m_roads; ///< By 32 m cells.
    std::string m_ground = "grass";
    bool m_bySlope = true;
};

/// "12,-7" → {12, -7}, as the map builder names the cells of its grids.
[[nodiscard]] std::optional<GridCell> gridCell(std::string_view name) noexcept;

} // namespace viewer::games::blur
