// The course of custom tracks. A .blurmap file only has the points its maker set; how the road runs between them is up
// to the program. To show the same road, this follows Blur Map Builder's own code (csharp/src/Bmb.Core: Road.cs,
// Network.cs, GenAid.cs, Terrain.cs at https://github.com/MdPro64/blur-map-builder), which is under this licence:
//
//   MIT License. Copyright (c) 2026 MDPRO
//
//   Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
//   documentation files (the "Software"), to deal in the Software without restriction, including without limitation
//   the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and
//   to permit persons to whom the Software is furnished to do so, subject to the following conditions:
//
//   The above copyright notice and this permission notice shall be included in all copies or substantial portions of
//   the Software.
//
//   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
//   THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
//   AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF
//   CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
//   IN THE SOFTWARE.

#include "TrackRoad.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <numbers>

namespace viewer::games::blur {

namespace {

constexpr double kStep = TrackRoad::kStep;
constexpr double kPi = std::numbers::pi;
constexpr double kLongest = 200'000;  ///< Metres. The game takes about 5,000.
constexpr double kFarthest = 100'000; ///< From the middle of the world.

// Bridges
constexpr double kBridgeHeight = 9.0, kBridgeGrade = 0.07;
// Bends
constexpr double kSmallestCorner = 25.0;
// Tilt
constexpr double kMostTilt = 20.0, kTiltGrade = 0.06;
// Branches and lane splits
constexpr double kBranchLead = 40.0, kBranchWidth = 30.0, kShortestBranch = 120.0, kShortestSplit = 60.0;
constexpr double kSplitEase = 70.0, kDividerWidth = 1.0;
constexpr double kHeightHold = 20.0, kHeightEase = 40.0, kSteepest = 0.10;
constexpr int kOnRoadPoints = 12; ///< That an AI's way around a branch still follows the road for.
// Start and finish, in samples
constexpr int kStart = 42, kFinishFromEnd = 62;
constexpr double kEarliestStart = 110.0, kLatestFinish = 104.0, kShortestRace = 300.0;

/// The rest of a division, never below 0.
double wrap(double value, double size) noexcept
{
    const double rest = std::fmod(value, size);
    return rest < 0 ? rest + size : rest;
}

/// `to`, or as many laps later as it takes to come after `from`.
double after(double from, double to, double lap) noexcept
{
    if (to > from)
        return to;
    const double ahead = wrap(to - from, lap);
    return from + (ahead > 0 ? ahead : lap);
}

/// From `a` to `b` as `part` goes from 0 to 1, slowly at both ends.
double ease(double a, double b, double part) noexcept
{
    return a + (b - a) * part * part * (3 - 2 * part);
}

double mix(double a, double b, double part) noexcept
{
    return a + (b - a) * part;
}

double distance(GroundPoint a, GroundPoint b) noexcept
{
    return std::hypot(b.x - a.x, b.z - a.z);
}

int cellOf(double value, double size) noexcept
{
    return static_cast<int>(std::floor(value / size));
}

/// A number of the file, kept to what makes sense for a place or a size.
double number(const json::Value& value, double usual = 0) noexcept
{
    const double n = value.asNumber(usual);
    return std::isfinite(n) ? std::clamp(n, -kFarthest, kFarthest) : usual;
}

/// Python's idea of "there is something": what the map builder goes by.
bool isSet(const json::Value& value) noexcept
{
    return value.asBool() || value.asNumber() != 0 || (value.isString() && !value.asString().empty())
           || !value.asArray().empty() || !value.asObject().empty();
}

/// A smooth line from `b` to `c` that comes from `a` and goes on to `d` (centripetal Catmull-Rom), `count` points of it.
void addCurve(std::vector<GroundPoint>& out, GroundPoint a, GroundPoint b, GroundPoint c, GroundPoint d, int count)
{
    const auto next = [](double t, GroundPoint from, GroundPoint to) {
        return t + std::sqrt(std::max(distance(from, to), 1e-6));
    };
    const double t0 = 0, t1 = next(t0, a, b), t2 = next(t1, b, c), t3 = next(t2, c, d);
    const auto between = [](GroundPoint p, GroundPoint q, double from, double to, double t) {
        const double part = (t - from) / (to - from);
        return GroundPoint{mix(p.x, q.x, part), mix(p.z, q.z, part)};
    };
    for (int k = 0; k < count; ++k) {
        const double t = t1 + (t2 - t1) * k / count;
        const GroundPoint ab = between(a, b, t0, t1, t), bc = between(b, c, t1, t2, t), cd = between(c, d, t2, t3, t);
        out.push_back(between(between(ab, bc, t0, t2, t), between(bc, cd, t1, t3, t), t1, t2, t));
    }
}

/// A point the line goes through; `bend`: it is part of an even bend.
struct Knot : TrackRoad::Control {
    bool bend = false;
};

/// The points, with those that ask for an even bend replaced by one.
std::vector<Knot> withBends(const std::vector<TrackRoad::Control>& points)
{
    std::vector<Knot> out;
    for (std::size_t k = 0; k < points.size(); ++k) {
        const TrackRoad::Control& p = points[k];
        if (k > 0 && k + 1 < points.size() && p.corner > 0) {
            GroundPoint in{p.x - points[k - 1].x, p.z - points[k - 1].z}, on{points[k + 1].x - p.x, points[k + 1].z - p.z};
            const double before = std::hypot(in.x, in.z), after = std::hypot(on.x, on.z);
            if (before > 1e-6 && after > 1e-6) {
                in = {in.x / before, in.z / before};
                on = {on.x / after, on.z / after};
                const double turn = std::atan2(in.x * on.z - in.z * on.x, in.x * on.x + in.z * on.z);
                if (std::abs(turn) > 1e-3) {
                    const double half = std::tan(std::abs(turn) / 2);
                    const double wanted = std::max({p.corner, kSmallestCorner, p.width / 2 + 10});
                    const double lead = std::min({wanted * half, 0.45 * before, 0.45 * after});
                    const double radius = lead / half;
                    const double side = turn > 0 ? 1 : -1;
                    const GroundPoint first{p.x - in.x * lead, p.z - in.z * lead};
                    const GroundPoint centre{first.x - in.z * side * radius, first.z + in.x * side * radius};
                    const double angle = std::atan2(first.x - centre.x, first.z - centre.z);
                    const int steps = std::max(2, static_cast<int>(std::abs(turn) * radius / 2));
                    for (int i = 0; i <= steps; ++i) {
                        const double a = angle - turn * i / steps;
                        Knot knot{p, true};
                        knot.x = centre.x + radius * std::sin(a);
                        knot.z = centre.z + radius * std::cos(a);
                        out.push_back(knot);
                    }
                    continue;
                }
            }
        }
        out.push_back({p, false});
    }
    return out;
}

/// A line beside a road doubles back on itself in a tight bend. Points nearer to the road than they should be are
/// put in a straight line between those that are right.
std::vector<GroundPoint> withoutLoops(const std::vector<GroundPoint>& line, const std::vector<double>& away,
                                      const std::vector<TrackRoad::Sample>& road)
{
    constexpr double kCell = 30.0;
    Grid<std::vector<std::size_t>> cells;
    for (std::size_t k = 0; k < road.size(); ++k)
        cells[{cellOf(road[k].at.x, kCell), cellOf(road[k].at.z, kCell)}].push_back(k);
    const auto isRight = [&](std::size_t i) {
        const double need = std::max(std::abs(away[i]) - 1.0, 0.0);
        const int reach = static_cast<int>(std::floor(need / kCell)) + 1;
        const int cx = cellOf(line[i].x, kCell), cz = cellOf(line[i].z, kCell);
        for (int x = cx - reach; x <= cx + reach; ++x)
            for (int z = cz - reach; z <= cz + reach; ++z)
                if (const auto cell = cells.find({x, z}); cell != cells.end())
                    for (const std::size_t k : cell->second) {
                        const double dx = road[k].at.x - line[i].x, dz = road[k].at.z - line[i].z;
                        if (dx * dx + dz * dz < need * need)
                            return false;
                    }
        return true;
    };
    std::vector<bool> right(line.size());
    for (std::size_t i = 0; i < line.size(); ++i)
        right[i] = isRight(i);
    if (std::ranges::find(right, true) == right.end())
        return line;
    std::vector<GroundPoint> out = line;
    for (std::size_t i = 0; i < line.size();) {
        if (right[i]) {
            ++i;
            continue;
        }
        std::size_t end = i;
        while (end < line.size() && !right[end])
            ++end;
        for (std::size_t m = i; m < end; ++m) {
            if (i == 0) {
                out[m] = line[end];
            } else if (end == line.size()) {
                out[m] = line[i - 1];
            } else {
                const double part = static_cast<double>(m - i + 1) / static_cast<double>(end - i + 1);
                out[m] = {mix(line[i - 1].x, line[end].x, part), mix(line[i - 1].z, line[end].z, part)};
            }
        }
        i = end;
    }
    return out;
}

/// A point of the file: {"x", "z", "w", "h", "corner", "tilt"}, or [x, z].
std::optional<TrackRoad::Control> controlFrom(const json::Value& value, double width)
{
    TrackRoad::Control p;
    p.width = width;
    if (const auto& pair = value.asArray(); pair.size() >= 2) {
        p.x = number(pair[0]);
        p.z = number(pair[1]);
        return p;
    }
    if (!value.isObject())
        return std::nullopt;
    p.x = number(value["x"]);
    p.z = number(value["z"]);
    if (isSet(value["w"]))
        p.width = number(value["w"]);
    p.height = number(value["h"]);
    p.corner = number(value["corner"]);
    p.tilt = number(value["tilt"]);
    return p;
}

} // namespace

std::optional<GridCell> gridCell(std::string_view name) noexcept
{
    GridCell cell;
    const char* const end = name.data() + name.size();
    const auto first = std::from_chars(name.data(), end, cell.first);
    if (first.ec != std::errc{} || first.ptr == end || *first.ptr != ',')
        return std::nullopt;
    const auto second = std::from_chars(first.ptr + 1, end, cell.second);
    return second.ec == std::errc{} && second.ptr == end ? std::optional(cell) : std::nullopt;
}

// ---- TrackRoad -------------------------------------------------------------------------------------------

Result<TrackRoad> TrackRoad::through(std::vector<Control> points, bool bridges, bool closed)
{
    if (points.size() < (closed ? 3u : 2u))
        return fail(ErrorCode::InvalidFormat, "the road has only {} point(s)", points.size());
    if (closed) { // it ends where it starts, and that isn't a corner
        points.front().corner = 0;
        points.push_back(points.front());
    }
    const std::vector<Knot> knots = withBends(points);
    double rough = 0;
    for (std::size_t i = 0; i + 1 < knots.size(); ++i)
        rough += std::hypot(knots[i + 1].x - knots[i].x, knots[i + 1].z - knots[i].z);
    if (rough > kLongest)
        return fail(ErrorCode::InvalidFormat, "the road would be {:.0f} km long", rough / 1000);

    // The line, about every metre.
    const auto at = [&](std::size_t i) { return GroundPoint{knots[i].x, knots[i].z}; };
    const auto beyond = [](GroundPoint from, GroundPoint to, double times) { // as far again past `to`
        return GroundPoint{to.x + (to.x - from.x) * times, to.z + (to.z - from.z) * times};
    };
    const std::size_t last = knots.size() - 1;
    std::vector<Sample> line;
    std::vector<GroundPoint> piece;
    for (std::size_t i = 0; i < last; ++i) {
        const Knot &from = knots[i], &to = knots[i + 1];
        const double size = distance(at(i), at(i + 1));
        const int count = std::max(static_cast<int>(size), 2);
        piece.clear();
        if (from.bend && to.bend) {
            for (int k = 0; k < count; ++k)
                piece.push_back({mix(from.x, to.x, static_cast<double>(k) / count),
                                 mix(from.z, to.z, static_cast<double>(k) / count)});
        } else {
            GroundPoint before = i > 0 ? at(i - 1) : closed ? at(last - 1) : beyond(at(1), at(0), 1);
            GroundPoint after = i + 2 <= last ? at(i + 2) : closed ? at(1) : beyond(at(last - 1), at(last), 1);
            // Next to an even bend the line goes on in the bend's own direction, as far as this piece is long.
            if (from.bend && i > 0)
                before = beyond(at(i), at(i - 1), size / std::max(distance(at(i - 1), at(i)), 1e-9) - 1);
            if (to.bend && i + 2 <= last)
                after = beyond(at(i + 1), at(i + 2), size / std::max(distance(at(i + 1), at(i + 2)), 1e-9) - 1);
            addCurve(piece, before, at(i), at(i + 1), after, count);
        }
        for (int k = 0; k < count; ++k) {
            const double part = static_cast<double>(k) / count;
            line.push_back({.at = piece[static_cast<std::size_t>(k)],
                            .width = ease(from.width, to.width, part),
                            .height = ease(from.height, to.height, part),
                            .tilt = ease(from.tilt, to.tilt, part)});
        }
    }
    line.push_back({.at = at(last), .width = knots[last].width, .height = knots[last].height, .tilt = knots[last].tilt});

    // The same line every 4 metres.
    TrackRoad road;
    road.m_closed = closed;
    std::vector<double> way(line.size(), 0.0);
    for (std::size_t i = 1; i < line.size(); ++i)
        way[i] = way[i - 1] + distance(line[i - 1].at, line[i].at);
    road.m_length = way.back();
    if (road.m_length > kLongest)
        return fail(ErrorCode::InvalidFormat, "the road would be {:.0f} km long", road.m_length / 1000);
    auto& samples = road.m_samples;
    const auto count = static_cast<std::size_t>(std::floor(road.m_length / kStep)) + 1;
    for (std::size_t i = 0, j = 0; i < count; ++i) {
        const double s = static_cast<double>(i) * kStep;
        while (j + 2 < way.size() && way[j + 1] < s)
            ++j;
        const double part = (s - way[j]) / std::max(way[j + 1] - way[j], 1e-9);
        const Sample &a = line[j], &b = line[j + 1];
        samples.push_back({.at = {mix(a.at.x, b.at.x, part), mix(a.at.z, b.at.z, part)},
                           .width = mix(a.width, b.width, part),
                           .height = mix(a.height, b.height, part),
                           .tilt = mix(a.tilt, b.tilt, part)});
    }
    if (closed && samples.size() > 2 && distance(samples.back().at, samples.front().at) < kStep * 0.5)
        samples.pop_back();
    if (samples.size() < 2)
        return fail(ErrorCode::InvalidFormat, "the road is only {:.1f} m long", road.m_length);
    const std::size_t n = samples.size();
    for (std::size_t i = 0; i < n; ++i) {
        const GroundPoint a = samples[i > 0 ? i - 1 : closed ? n - 1 : 0].at;
        const GroundPoint b = samples[i + 1 < n ? i + 1 : closed ? 0 : n - 1].at;
        samples[i].heading = std::atan2(b.x - a.x, b.z - a.z);
    }
    road.findCrossings();
    if (bridges)
        for (const Crossing& crossing : road.m_crossings)
            road.makeBridge(crossing);
    return road;
}

void TrackRoad::findCrossings()
{
    constexpr double kCell = 60.0;
    const auto n = static_cast<int>(m_samples.size());
    const auto sample = [this](int i) -> const Sample& { return m_samples[static_cast<std::size_t>(i)]; };
    Grid<std::vector<int>> cells;
    for (int i = 0; i < n; i += 2)
        cells[{cellOf(sample(i).at.x, kCell), cellOf(sample(i).at.z, kCell)}].push_back(i);
    for (int j = 0; j < n; j += 2) {
        const Sample& here = sample(j);
        double nearest = 0;
        int under = -1;
        for (int x = cellOf(here.at.x, kCell) - 1; x <= cellOf(here.at.x, kCell) + 1; ++x)
            for (int z = cellOf(here.at.z, kCell) - 1; z <= cellOf(here.at.z, kCell) + 1; ++z) {
                const auto cell = cells.find({x, z});
                if (cell == cells.end())
                    continue;
                for (const int i : cell->second) {
                    const double widths = sample(i).width + here.width;
                    const int apart = std::max(60, static_cast<int>(widths * 2 / kStep)); // along the road
                    if (j - i < apart || (m_closed && n - (j - i) < apart))
                        continue;
                    const double limit = widths / 2 + 8, dx = here.at.x - sample(i).at.x, dz = here.at.z - sample(i).at.z;
                    const double away = dx * dx + dz * dz;
                    if (away < limit * limit && (under < 0 || away < nearest)) {
                        nearest = away;
                        under = i;
                    }
                }
            }
        if (under < 0)
            continue;
        if (!m_crossings.empty()) { // still the same one?
            const Crossing& before = m_crossings.back();
            if (distance(here.at, m_samples[before.over].at) < 2.5 * std::max(sample(under).width, here.width)
                && std::abs(static_cast<int>(before.under) - under) < 60)
                continue;
        }
        const double angle = std::abs(std::sin(sample(under).heading - here.heading));
        m_crossings.push_back({static_cast<std::size_t>(j), static_cast<std::size_t>(under),
                               (sample(under).width / 2 + 14) / std::max(angle, 0.35)});
    }
}

void TrackRoad::makeBridge(const Crossing& crossing)
{
    constexpr double kRamp = 1.5 * kBridgeHeight / kBridgeGrade;
    for (std::size_t k = 0; k < m_samples.size(); ++k) {
        const double away = std::abs(static_cast<double>(k) - static_cast<double>(crossing.over)) * kStep;
        if (away > crossing.flat + kRamp)
            continue;
        const double height =
            away <= crossing.flat ? kBridgeHeight : ease(kBridgeHeight, 0, (away - crossing.flat) / kRamp);
        m_samples[k].height = std::max(m_samples[k].height, height);
    }
}

TrackRoad::Between TrackRoad::between(double distance) const
{
    const std::size_t n = m_samples.size();
    if (m_closed) {
        distance = wrap(distance, m_length);
        const std::size_t i = std::min(static_cast<std::size_t>(distance / kStep), n - 1);
        const double start = static_cast<double>(i) * kStep;
        if (i == n - 1)
            return {i, 0, (distance - start) / std::max(m_length - start, 1e-9)};
        return {i, i + 1, (distance - start) / kStep};
    }
    distance = std::clamp(distance, 0.0, m_length);
    const std::size_t i = std::min(static_cast<std::size_t>(distance / kStep), n - 2);
    return {i, i + 1, (distance - static_cast<double>(i) * kStep) / kStep};
}

TrackRoad::Sample TrackRoad::at(double distance, double left) const
{
    const Between b = between(distance);
    const Sample &from = m_samples[b.from], &to = m_samples[b.to];
    Sample out;
    const double turn = wrap(to.heading - from.heading + kPi, 2 * kPi) - kPi;
    out.heading = from.heading + turn * b.part;
    out.at = {mix(from.at.x, to.at.x, b.part) - std::cos(out.heading) * left,
              mix(from.at.z, to.at.z, b.part) + std::sin(out.heading) * left};
    out.width = mix(from.width, to.width, b.part);
    out.height = mix(from.height, to.height, b.part);
    out.tilt = mix(from.tilt, to.tilt, b.part);
    out.slope = mix(from.slope, to.slope, b.part);
    return out;
}

double TrackRoad::surface(std::size_t sample, double left) const
{
    return m_samples[sample].height + left * m_samples[sample].slope;
}

GroundPoint TrackRoad::leftOf(std::size_t sample) const
{
    const double heading = m_samples[sample].heading;
    return {-std::cos(heading), std::sin(heading)};
}

std::vector<GroundPoint> TrackRoad::edge(int side, double beyond) const
{
    std::vector<GroundPoint> line;
    std::vector<double> away;
    for (std::size_t i = 0; i < m_samples.size(); ++i) {
        const double left = side * (m_samples[i].width / 2 + beyond);
        const GroundPoint direction = leftOf(i);
        line.push_back({m_samples[i].at.x + direction.x * left, m_samples[i].at.z + direction.z * left});
        away.push_back(left);
    }
    return withoutLoops(line, away, m_samples);
}

std::pair<std::size_t, double> TrackRoad::project(GroundPoint place) const
{
    std::size_t nearest = 0;
    double best = -1;
    for (std::size_t i = 0; i < m_samples.size(); ++i) {
        const double dx = m_samples[i].at.x - place.x, dz = m_samples[i].at.z - place.z;
        if (const double away = dx * dx + dz * dz; best < 0 || away < best) {
            best = away;
            nearest = i;
        }
    }
    const GroundPoint left = leftOf(nearest);
    return {nearest, (place.x - m_samples[nearest].at.x) * left.x + (place.z - m_samples[nearest].at.z) * left.z};
}

// ---- RoadArea --------------------------------------------------------------------------------------------

namespace {
constexpr double kAreaCell = 40.0;
}

RoadArea::RoadArea(const TrackRoad& road) : m_road(road)
{
    double widest = 0;
    for (std::size_t i = 0; i < road.samples().size(); ++i) {
        const TrackRoad::Sample& s = road.samples()[i];
        m_cells[{cellOf(s.at.x, kAreaCell), cellOf(s.at.z, kAreaCell)}].push_back(i);
        widest = std::max(widest, s.width);
    }
    m_reach = static_cast<int>(std::ceil(widest / 2 / kAreaCell)) + 1;
}

RoadArea::Depth RoadArea::at(GroundPoint place) const
{
    Depth best;
    const int cx = cellOf(place.x, kAreaCell), cz = cellOf(place.z, kAreaCell);
    for (int x = cx - m_reach; x <= cx + m_reach; ++x)
        for (int z = cz - m_reach; z <= cz + m_reach; ++z) {
            const auto cell = m_cells.find({x, z});
            if (cell == m_cells.end())
                continue;
            for (const std::size_t i : cell->second) {
                const TrackRoad::Sample& s = m_road.samples()[i];
                const GroundPoint left = m_road.leftOf(i);
                const double dx = place.x - s.at.x, dz = place.z - s.at.z;
                if (std::abs(dx * left.z - dz * left.x) > kStep * 0.75) // along the road
                    continue;
                const double aside = dx * left.x + dz * left.z;
                if (const double inside = s.width / 2 - std::abs(aside); inside > best.inside)
                    best = {inside, m_road.surface(i, aside)};
            }
        }
    return best;
}

// ---- CustomTrack -----------------------------------------------------------------------------------------

Result<CustomTrack> CustomTrack::from(const json::Value& map)
{
    const double width = number(map["width"], 60);
    std::vector<TrackRoad::Control> points;
    for (const json::Value& value : map["points"].asArray())
        if (const auto point = controlFrom(value, width))
            points.push_back(*point);
    CustomTrack track;
    const bool bridges = map["auto_bridges"].isNull() || isSet(map["auto_bridges"]);
    auto road = TrackRoad::through(std::move(points), bridges, isSet(map["laps"]));
    if (!road)
        return std::unexpected(road.error());
    track.m_road = std::move(*road);
    if (track.m_road.closed())
        track.m_laps = std::max(1, static_cast<int>(number(map["laps"], 1)));
    track.placeRace(map);
    track.tiltRoad(map);
    for (const json::Value& branch : map["branches"].asArray())
        if (auto made = track.branchFrom(branch)) // (one that can't be made isn't there in the game either)
            track.m_branches.push_back(std::move(*made));
    for (const json::Value& split : map["splits"].asArray())
        track.addDividers(split);
    return track;
}

double CustomTrack::raceLength() const noexcept
{
    return m_laps > 0 ? m_laps * m_road.length() : static_cast<double>(m_finish - m_start) * kStep;
}

void CustomTrack::placeRace(const json::Value& map)
{
    const auto n = static_cast<int>(m_road.samples().size());
    const auto sampleAt = [&](const char* name, int usual) { // (halves go to the even number, as in the map builder)
        return map[name].isNull() ? usual : static_cast<int>(std::nearbyint(number(map[name]) / kStep));
    };
    int start = sampleAt("start_m", kStart), finish = sampleAt("finish_m", n - kFinishFromEnd);
    if (m_road.closed()) {
        m_start = m_finish = static_cast<std::size_t>(wrap(start, n));
        return;
    }
    const int first = static_cast<int>(std::ceil(kEarliestStart / kStep));
    const int last = n - 1 - static_cast<int>(std::ceil(kLatestFinish / kStep));
    const int shortest = static_cast<int>(kShortestRace / kStep);
    start = std::max(std::min(start, last - shortest), std::min(first, kStart));
    finish = std::min(std::max(finish, start + shortest), last);
    if (finish <= start) {
        start = kStart;
        finish = n - kFinishFromEnd;
    }
    m_start = static_cast<std::size_t>(std::clamp(start, 0, n - 1));
    m_finish = std::max(m_start, static_cast<std::size_t>(std::clamp(finish, 0, n - 1)));
}

CustomTrack::Span CustomTrack::branchSpan(const json::Value& branch) const
{
    const double length = m_road.length();
    double from = number(branch["from_m"]), to = branch["to_m"].isNull() ? from + 400 : number(branch["to_m"]);
    if (m_road.closed()) {
        from = wrap(from, length);
        to = after(from, to, length);
        return {from, std::min(to, from + length - 2 * kBranchLead)};
    }
    from = std::max(0.0, std::min(from, length - kShortestBranch - 10));
    return {from, std::max(from + kShortestBranch, std::min(to, length - 5))};
}

CustomTrack::Span CustomTrack::splitSpan(const json::Value& split) const
{
    const double length = m_road.length();
    double from = number(split["from_m"]), to = split["to_m"].isNull() ? from + 200 : number(split["to_m"]);
    if (m_road.closed()) {
        from = wrap(from, length);
        to = after(from, to, length);
        return {from, std::min(to, from + length - 50)};
    }
    from = std::max(0.0, std::min(from, length - kShortestSplit));
    return {from, std::max(from + kShortestSplit, std::min(to, length))};
}

void CustomTrack::tiltRoad(const json::Value& map)
{
    auto& samples = m_road.m_samples;
    if (std::ranges::all_of(samples, [](const TrackRoad::Sample& s) { return s.tilt == 0; }))
        return;
    // Level: where the race starts and ends, at branches, lane splits and crossings.
    std::vector<Span> level;
    const double clear = std::max(kOnRoadPoints * kStep, kSplitEase) + 20;
    for (const json::Value& branch : map["branches"].asArray())
        if (const Span s = branchSpan(branch); branch.isObject())
            level.emplace_back(s.first - clear, s.second + clear);
    for (const json::Value& split : map["splits"].asArray())
        if (const Span s = splitSpan(split); split.isObject())
            level.emplace_back(s.first - clear, s.second + clear);
    for (const std::size_t line : {m_start, m_finish})
        level.emplace_back(static_cast<double>(line) * kStep - 160, static_cast<double>(line) * kStep + 110);
    for (const TrackRoad::Crossing& c : m_road.m_crossings)
        for (const std::size_t at : {c.over, c.under})
            level.emplace_back(static_cast<double>(at) * kStep - c.flat, static_cast<double>(at) * kStep + c.flat);
    const double length = m_road.length();
    const auto toLevel = [&](double s) {
        double nearest = 1e9;
        for (const auto& [from, to] : level)
            for (const double lap : {0.0, length, -length}) {
                if (lap != 0 && !m_road.closed())
                    continue;
                const double at = s + lap;
                nearest = std::min(nearest, at < from ? from - at : at > to ? at - to : 0.0);
            }
        return nearest;
    };

    // The sides may only climb gently, and the change of the tilt has no corners.
    constexpr int kReach = 7;
    const auto n = static_cast<int>(samples.size());
    const auto index = [&](int i) {
        return static_cast<std::size_t>(m_road.closed() ? static_cast<int>(wrap(i, n)) : std::clamp(i, 0, n - 1));
    };
    const auto evened = [&](const std::vector<double>& values) {
        std::vector<double> out(values.size());
        for (int i = 0; i < n; ++i) {
            double sum = 0;
            for (int k = -kReach; k <= kReach; ++k)
                sum += values[index(i + k)];
            out[static_cast<std::size_t>(i)] = sum / (2 * kReach + 1);
        }
        return out;
    };
    std::vector<double> slope(samples.size());
    std::vector<bool> pinned(samples.size());
    for (std::size_t i = 0; i < samples.size(); ++i) {
        pinned[i] = toLevel(static_cast<double>(i) * kStep) < 4 * kReach * kStep;
        slope[i] = pinned[i] ? 0 : std::tan(std::clamp(samples[i].tilt, -kMostTilt, kMostTilt) * kPi / 180);
    }
    const auto follow = [&](std::size_t i, std::size_t before) {
        if (pinned[i])
            return;
        const double most = kTiltGrade * kStep / samples[i].width;
        slope[i] = std::clamp(slope[i], slope[before] - most, slope[before] + most);
    };
    const int around = m_road.closed() ? 1 : 0;
    for (int pass = 0; pass < 6; ++pass) {
        for (int k = 1; k < n + around; ++k)
            follow(index(k), index(k - 1));
        for (int k = n - 2 + around; k >= 0; --k)
            follow(index(k), index(k + 1));
    }
    slope = evened(evened(slope));
    // The low side stays above the ground: the road rises as far as that needs.
    std::vector<double> rise(samples.size(), 0.0);
    for (int i = 0; i < n; ++i)
        for (int k = -kReach; k <= kReach; ++k) {
            const std::size_t beside = index(i + k);
            rise[static_cast<std::size_t>(i)] = std::max(
                rise[static_cast<std::size_t>(i)], (samples[beside].width / 2 + 1) * std::abs(slope[beside]));
        }
    rise = evened(rise);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i].slope = std::abs(slope[i]) < 1e-6 ? 0 : slope[i];
        samples[i].height = std::max(samples[i].height, rise[i] < 1e-6 ? 0 : rise[i]);
    }
}

Result<TrackRoad> CustomTrack::branchFrom(const json::Value& branch) const
{
    if (!branch.isObject())
        return fail(ErrorCode::InvalidFormat, "not a branch");
    const auto& through = branch["points"].asArray();
    // It leaves the road on the side of its first point.
    const double side =
        through.empty() || m_road.project({number(through[0]["x"]), number(through[0]["z"])}).second >= 0 ? 1 : -1;
    const double width = branch["width"].isNull() ? kBranchWidth : number(branch["width"]);
    const auto [from, to] = branchSpan(branch);
    const double lead = std::min(kBranchLead, (to - from) / 4);
    const auto onRoad = [&](double s) {
        const double road = m_road.at(s).width;
        const double own = std::min(width, std::max(8.0, road - 6.0));
        const TrackRoad::Sample place = m_road.at(s, side * std::max(road / 2 - own / 2 - 2.0, 0.0));
        return TrackRoad::Control{.x = place.at.x, .z = place.at.z, .width = own, .height = place.height};
    };
    std::vector<TrackRoad::Control> points{onRoad(from), onRoad(from + lead / 2), onRoad(from + lead)};
    for (const json::Value& value : through)
        if (value.isObject())
            if (auto point = controlFrom(value, width)) {
                point->tilt = 0;
                points.push_back(*point);
            }
    for (const double s : {to - lead, to - lead / 2, to})
        points.push_back(onRoad(s));
    auto road = TrackRoad::through(std::move(points), /*bridges=*/false, /*closed=*/false);
    if (road)
        levelEnds(*road);
    return road;
}

void CustomTrack::levelEnds(TrackRoad& branch) const
{
    auto& samples = branch.m_samples;
    const auto n = static_cast<int>(samples.size());
    const RoadArea area(m_road);
    const auto sample = [&](int i) -> TrackRoad::Sample& { return samples[static_cast<std::size_t>(i)]; };
    const auto roadHeight = [&](int i) {
        const RoadArea::Depth depth = area.at(sample(i).at);
        if (depth.inside >= -1e8)
            return depth.height;
        return m_road.at(static_cast<double>(m_road.project(sample(i).at).first) * kStep).height;
    };
    const auto isNear = [&](int i) { return area.at(sample(i).at).inside > -(sample(i).width / 2 + 3.0); };
    constexpr int kHold = static_cast<int>(kHeightHold / kStep), kEase = static_cast<int>(kHeightEase / kStep);
    for (const bool fromEnd : {false, true}) {
        const auto index = [&](int k) { return fromEnd ? n - 1 - k : k; };
        int lastNear = 0;
        for (int k = 0; k < n; ++k) {
            if (isNear(index(k)))
                lastNear = k;
            else if (k - lastNear > kHold + kEase)
                break;
        }
        for (int k = 0; k < std::min(n, lastNear + kHold + kEase + 1); ++k) {
            TrackRoad::Sample& s = sample(index(k));
            const double road = roadHeight(index(k));
            s.height = k <= lastNear + kHold ? road
                                             : ease(road, s.height, static_cast<double>(k - lastNear - kHold) / kEase);
        }
    }
    // Nowhere steeper than a car can take, but at the road's height beside the road.
    std::vector<std::pair<int, double>> pinned;
    for (int i = 0; i < n; ++i)
        if (isNear(i))
            pinned.emplace_back(i, sample(i).height);
    constexpr double kMost = kSteepest * kStep;
    const auto pin = [&] {
        for (const auto& [i, height] : pinned)
            sample(i).height = height;
    };
    for (int pass = 0; pass < 4; ++pass) {
        for (int i = 1; i < n; ++i)
            sample(i).height = std::clamp(sample(i).height, sample(i - 1).height - kMost, sample(i - 1).height + kMost);
        pin();
        for (int i = n - 2; i >= 0; --i)
            sample(i).height = std::clamp(sample(i).height, sample(i + 1).height - kMost, sample(i + 1).height + kMost);
        pin();
    }
}

void CustomTrack::addDividers(const json::Value& split)
{
    if (!split.isObject())
        return;
    const auto [from, to] = splitSpan(split);
    m_splits.emplace_back(from, to);
    const int lanes = number(split["lanes"], 2) >= 3 ? 3 : 2;
    for (int k = 1; k < lanes; ++k) {
        std::vector<TrackRoad::Control> points;
        for (double s = from;; s = std::min(s + 8.0, to)) {
            const double left = m_road.at(s).width * (static_cast<double>(k) / lanes - 0.5);
            const TrackRoad::Sample place = m_road.at(s, left);
            points.push_back({.x = place.at.x, .z = place.at.z, .width = kDividerWidth, .height = place.height});
            if (s >= to)
                break;
        }
        if (auto divider = TrackRoad::through(std::move(points), /*bridges=*/false, /*closed=*/false))
            m_dividers.push_back(std::move(*divider));
    }
}

// ---- CustomHills -----------------------------------------------------------------------------------------

namespace {

constexpr double kRoadCell = 32.0;
constexpr double kRoadClear = 4.0, kRoadBlend = 26.0; ///< Beside a road it is flat for the first, then rises along the second.
constexpr double kHighest = 1000.0;

} // namespace

CustomHills::CustomHills(const json::Value& map, const CustomTrack& track)
{
    const json::Value& land = map["land"];
    for (const auto& [name, height] : land["h"].asObject())
        if (const auto cell = gridCell(name); cell && height.asNumber() > 0.01)
            m_heights[*cell] = std::min(height.asNumber(), kHighest);
    if (m_heights.empty())
        return;
    for (const auto& [name, kind] : land["paint"].asObject())
        if (const auto cell = gridCell(name); cell && kind.isString())
            m_painted[*cell] = kind.asString();
    m_ground = land["ground"].asString(m_ground);
    m_bySlope = land["auto_tex"].isNull() || isSet(land["auto_tex"]);
    const auto addRoad = [this](const TrackRoad& road) {
        for (const TrackRoad::Sample& s : road.samples())
            m_roads[{cellOf(s.at.x, kRoadCell), cellOf(s.at.z, kRoadCell)}].push_back({s.at, s.width / 2});
    };
    addRoad(track.road());
    for (const TrackRoad& branch : track.branches())
        addRoad(branch);
}

double CustomHills::at(GroundPoint place) const
{
    // A smooth surface that the heights pull at (cubic B-spline).
    const auto weights = [](double t) {
        const double t2 = t * t, t3 = t2 * t;
        return std::array{(1 - t) * (1 - t) * (1 - t) / 6, (3 * t3 - 6 * t2 + 4) / 6, (-3 * t3 + 3 * t2 + 3 * t + 1) / 6,
                          t3 / 6};
    };
    const int i = cellOf(place.x, kStep), j = cellOf(place.z, kStep);
    const auto across = weights(place.x / kStep - i), along = weights(place.z / kStep - j);
    double height = 0;
    for (int a = 0; a < 4; ++a)
        for (int b = 0; b < 4; ++b)
            if (const auto known = m_heights.find({i - 1 + a, j - 1 + b}); known != m_heights.end())
                height += across[static_cast<std::size_t>(a)] * along[static_cast<std::size_t>(b)] * known->second;
    if (height < 0.01)
        return 0;
    constexpr int kReach = static_cast<int>((kRoadClear + kRoadBlend + 8) / kRoadCell) + 2;
    double nearest = 1e9; // to the side of a road
    const int cx = cellOf(place.x, kRoadCell), cz = cellOf(place.z, kRoadCell);
    for (int x = cx - kReach; x <= cx + kReach; ++x)
        for (int z = cz - kReach; z <= cz + kReach; ++z)
            if (const auto cell = m_roads.find({x, z}); cell != m_roads.end())
                for (const Beside& road : cell->second)
                    nearest = std::min(nearest, distance(road.at, place) - road.halfWidth);
    return height * ease(0, 1, std::clamp((nearest - kRoadClear) / kRoadBlend, 0.0, 1.0));
}

std::string CustomHills::ground(GroundPoint place, double up) const
{
    if (const auto painted = m_painted.find({cellOf(place.x, kStep), cellOf(place.z, kStep)}); painted != m_painted.end())
        return painted->second;
    if (!m_bySlope || up >= 0.90)
        return m_ground;
    if (up < 0.74)
        return "rock";
    return m_ground == "grass" || m_ground == "drygrass" ? "dirt" : m_ground == "rock" ? "roughdirt" : m_ground;
}

} // namespace viewer::games::blur
