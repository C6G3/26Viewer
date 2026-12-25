// Custom tracks as a model. The file says where things are; what they look like is put together here:
//
//   roads      a surface with white lines, and the raised edges that keep cars on it
//   hills      a grid over the heights, coloured by what the ground is made of
//   objects    {"id", "x", "z", "h", "turn"} and what was changed about them later, in "edits" ("obj:3"):
//              "import:car.glb" is in the file, "ramp:jump" is made of its measures, and "scenery:…", "movable:…",
//              "animated:…", "breakable:…" are records of the game's table of objects, gamedata/xt/amax.bin
//
// Left out: what the map builder adds by itself when it builds a track (street lamps, arrow boards, arches).

#include "TrackModel.hpp"

#include "FlaskTable.hpp"
#include "MapBuilder.hpp"
#include "MeshBuilder.hpp"
#include "ModelDecoder.hpp"
#include "TrackRoad.hpp"

#include "viewer/core/FileTypes.hpp"
#include "viewer/core/Gltf.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <map>
#include <memory>
#include <numbers>
#include <unordered_map>
#include <utility>

namespace viewer::games::blur {

namespace {

constexpr double kGround = 1.0; ///< Heights in the file that aren't above the ground count from here.
constexpr std::uint32_t kLine = 0xE4E6EA, kEdge = 0x2B303B, kNeon = 0x00DCFF, kStart = 0x35E05A, kFinish = 0xFF5A3C;
constexpr std::uint32_t kPowerUp = 0xFFD23B, kWall = 0xC27AA8;

struct Ground {
    std::string_view key;
    std::string_view name;
    std::uint32_t color;
};
constexpr Ground kGrounds[] = {
    {"tarmac", "Asphalt", 0x565C66},      {"dirt", "Dirt", 0x8A6A42},        {"roughdirt", "Rough dirt", 0x6C5234},
    {"gravel", "Gravel", 0x9A9286},       {"grass", "Grass", 0x4F7D3A},      {"sand", "Wet sand", 0xC2A878},
    {"water", "Shallow water", 0x3A78A8}, {"deepwater", "Deep water", 0x1E4A7A}, {"rock", "Rock", 0x7D766C},
    {"drygrass", "Dry grass", 0xA88A52},  {"concrete", "Concrete", 0x8C8C88}};

const Ground& groundOf(std::string_view key) noexcept
{
    const auto it = std::ranges::find(kGrounds, key, &Ground::key);
    return it == std::end(kGrounds) ? kGrounds[0] : *it;
}

double number(const json::Value& value, double usual = 0) noexcept
{
    const double n = value.asNumber(usual);
    return std::isfinite(n) ? std::clamp(n, -1e6, 1e6) : usual;
}

/// Turned about its own x, then z, then the upright axis (radians), and moved; scaled along its own axes first.
Matrix43 placement(const std::array<double, 3>& at, double turn, double rx, double rz, const std::array<double, 3>& scale)
{
    const double c = std::cos(turn), s = std::sin(turn), ca = std::cos(rx), sa = std::sin(rx), cb = std::cos(rz),
                 sb = std::sin(rz);
    const auto image = [&](double x, double y, double z, double size) {
        const double y1 = ca * y - sa * z, z1 = sa * y + ca * z;
        const double x2 = cb * x - sb * y1, y2 = sb * x + cb * y1;
        return std::array{static_cast<float>((c * x2 + s * z1) * size), static_cast<float>(y2 * size),
                          static_cast<float>((-s * x2 + c * z1) * size)};
    };
    const auto x = image(1, 0, 0, scale[0]), y = image(0, 1, 0, scale[1]), z = image(0, 0, 1, scale[2]);
    return {x[0], x[1], x[2], y[0], y[1], y[2], z[0], z[1], z[2],
            static_cast<float>(at[0]), static_cast<float>(at[1]), static_cast<float>(at[2])};
}

/// The game's table of objects: which model each of them has.
class GameObjects {
public:
    explicit GameObjects(const DecompileContext& context) : m_context(context) {}

    /// The model of "scenery:011AFD8D", or null when it isn't in the open game.
    const Mesh* model(std::string_view id)
    {
        const std::size_t colon = id.find(':');
        std::uint32_t record = 0;
        const char* const end = id.data() + id.size();
        if (colon == std::string_view::npos
            || std::from_chars(id.data() + colon + 1, end, record, 16).ptr != end)
            return nullptr;
        const std::string path = modelPath(record);
        if (path.empty())
            return nullptr;
        const auto [known, isNew] = m_models.try_emplace(path);
        if (isNew)
            known->second = read(path);
        return known->second.get();
    }

    [[nodiscard]] bool isGameOpen()
    {
        open();
        return m_table.has_value();
    }

private:
    void open()
    {
        if (std::exchange(m_opened, true) || !m_context.findFile)
            return;
        if (auto file = m_context.findFile("amax.bin")) {
            m_bytes = std::move(file->data); // (the table points into it)
            if (auto table = readFlask(m_bytes))
                m_table = std::move(*table);
        }
        if (m_table)
            for (const FlaskPack::Record& r : m_table->records)
                m_records.emplace(r.id, &r);
    }

    /// "models/objects/usa_la_longbeachdocks/containers/containerdarkred.model"
    std::string modelPath(std::uint32_t id)
    {
        open();
        for (int step = 0; step < 2; ++step) { // an object names its model, a model its file
            const auto record = m_records.find(id);
            if (record == m_records.end())
                return {};
            if (const auto file = flaskText(*m_table, *record->second, "Filename")) {
                std::string path = toLower(*file);
                std::ranges::replace(path, '\\', '/');
                return path;
            }
            id = flaskReference(*m_table, *record->second, "Model").value_or(0);
        }
        return {};
    }

    std::unique_ptr<Mesh> read(const std::string& path) const
    {
        // Several places of the game have models of the same name.
        for (const DecompileContext::File& file : m_context.findFiles(path.substr(path.rfind('/') + 1)))
            if (toLower(file.path).ends_with(path))
                if (auto mesh = ModelDecoder().decode(file.data))
                    return std::make_unique<Mesh>(std::move(*mesh));
        return nullptr;
    }

    const DecompileContext& m_context;
    bool m_opened = false;
    ByteBuffer m_bytes;
    std::optional<FlaskPack> m_table;
    std::unordered_map<std::uint32_t, const FlaskPack::Record*> m_records;
    std::map<std::string, std::unique_ptr<Mesh>> m_models;
};

class TrackBuilder {
public:
    TrackBuilder(const MapBuilderFile& file, const DecompileContext& context, CustomTrack track)
        : m_file(file), m_map(file.content), m_track(std::move(track)), m_hills(m_map, m_track), m_objects(context)
    {
        m_areas.reserve(1 + m_track.branches().size());
        m_areas.emplace_back(m_track.road());
        for (const TrackRoad& branch : m_track.branches())
            m_areas.emplace_back(branch);
    }

    Mesh build()
    {
        const int road = m_builder.addNode("Road");
        addRoad(0, road);
        addDirection(road);
        for (std::size_t i = 0; i < m_track.branches().size(); ++i)
            addRoad(i + 1, m_builder.addNode(std::format("Branch {}", i + 1)));
        addDividers();
        addPaintedGround();
        addHills();
        addPowerUps();
        addObjects();
        addWalls();
        return std::move(m_builder.mesh());
    }

private:
    [[nodiscard]] const TrackRoad& road(std::size_t index) const
    {
        return index == 0 ? m_track.road() : m_track.branches()[index - 1];
    }

    // ---- roads ---------------------------------------------------------------------------------------------

    /// Bands along a road. Each sample has a row of points across it, from left to right; between two rows there is a
    /// quad for each two neighbours. `sheetFor(sample, band)` says which sheet that quad is for (null: none).
    template <typename SheetFor>
    static void addBands(const std::vector<std::vector<std::array<double, 3>>>& rows, bool closed, const SheetFor& sheetFor)
    {
        const std::size_t count = rows.size() - (closed ? 0 : 1);
        std::map<std::pair<Sheet*, std::size_t>, std::array<std::uint32_t, 2>> last; // the points of the row before
        for (std::size_t i = 0; i < count; ++i) {
            const auto &from = rows[i], &to = rows[(i + 1) % rows.size()];
            for (std::size_t band = 0; band + 1 < from.size(); ++band) {
                Sheet* sheet = sheetFor(i, band);
                if (!sheet)
                    continue;
                const auto point = [&](const std::array<double, 3>& p) { return sheet->point(p[0], p[1], p[2]); };
                // Points are shared along the road, so that it looks smooth, but not across: its edges stay sharp.
                const auto known = last.find({sheet, band});
                std::array<std::uint32_t, 2> start{};
                if (known != last.end() && endsAt(known->second, *sheet, from[band]))
                    start = known->second;
                else
                    start = {point(from[band]), point(from[band + 1])};
                const std::array<std::uint32_t, 2> end{point(to[band]), point(to[band + 1])};
                sheet->quad(start[0], end[0], end[1], start[1]);
                last[{sheet, band}] = end;
            }
        }
    }
    /// Whether the quad before ended where the next one starts.
    static bool endsAt(const std::array<std::uint32_t, 2>& end, const Sheet& sheet, const std::array<double, 3>& start)
    {
        const std::size_t at = 3 * std::size_t{end[0]};
        return sheet.positions[at] == static_cast<float>(start[0]) && sheet.positions[at + 1] == static_cast<float>(start[1])
               && sheet.positions[at + 2] == static_cast<float>(start[2]);
    }

    void addRoad(std::size_t index, int node)
    {
        const TrackRoad& way = road(index);
        const auto& samples = way.samples();
        const auto left = way.edge(1), right = way.edge(-1);
        constexpr double kLineWidth = 0.7;
        constexpr double kSink = 0.3; // a branch lies under the road where the two overlap
        std::vector<std::vector<std::array<double, 3>>> rows(samples.size());
        for (std::size_t i = 0; i < samples.size(); ++i) {
            const double half = samples[i].width / 2, line = std::min(kLineWidth / std::max(samples[i].width, 0.1), 0.25);
            for (const double part : {0.0, line, 1 - line, 1.0}) {
                const GroundPoint at{std::lerp(left[i].x, right[i].x, part), std::lerp(left[i].z, right[i].z, part)};
                const bool under = index > 0 && m_areas[0].at(at).inside > kSink;
                rows[i].push_back({at.x, way.surface(i, half * (1 - 2 * part)) - (under ? kSink : 0), at.z});
            }
        }
        Sheet surface, lines, start, finish;
        const bool hasLines = m_map["surface"]["lines"].isNull() || m_map["surface"]["lines"].asBool();
        addBands(rows, way.closed(), [&](std::size_t i, std::size_t band) {
            if (index == 0 && i == m_track.start())
                return &start;
            if (index == 0 && i == m_track.finish())
                return &finish;
            return hasLines && band != 1 ? &lines : &surface;
        });
        const Ground& kind = groundOf(m_map["surface"]["road"].asString("tarmac"));
        m_builder.add(surface, "Surface", node, kind.color);
        m_builder.add(lines, "Lines", node, kLine);
        m_builder.add(start, m_track.laps() > 0 ? "Start and finish" : "Start", node, kStart);
        m_builder.add(finish, "Finish", node, kFinish);
        if (m_map["road_walls"].isNull() || m_map["road_walls"].asBool())
            addEdges(index, node);
    }

    /// The raised edges of a road, open where another road joins it.
    void addEdges(std::size_t index, int node)
    {
        constexpr std::array<std::array<double, 2>, 4> kProfile{{{0, 0}, {0.9, 0.45}, {1.6, 1.2}, {2.2, 2.0}}}; // out, up
        const TrackRoad& way = road(index);
        const auto& samples = way.samples();
        Sheet edge, neon;
        for (const int side : {1, -1}) {
            std::vector<std::vector<std::array<double, 3>>> rows(samples.size());
            for (std::size_t p = 0; p < kProfile.size(); ++p) {
                const auto& [out, up] = kProfile[side > 0 ? kProfile.size() - 1 - p : p]; // from left to right
                const auto line = way.edge(side, out);
                for (std::size_t i = 0; i < samples.size(); ++i)
                    rows[i].push_back({line[i].x, way.surface(i, side * samples[i].width / 2) + up, line[i].z});
            }
            const auto near = way.edge(side, 1.0);
            std::vector<bool> open(samples.size());
            for (std::size_t i = 0; i < samples.size(); ++i)
                for (std::size_t other = 0; other < m_areas.size() && !open[i]; ++other) {
                    if (other == index)
                        continue;
                    const RoadArea::Depth depth = m_areas[other].at(near[i]);
                    open[i] = depth.inside > (other == 0 ? -2.5 : 1.5) && std::abs(depth.height - samples[i].height) < 3;
                }
            addBands(rows, way.closed(), [&](std::size_t i, std::size_t band) -> Sheet* {
                if (open[i] || open[(i + 1) % open.size()])
                    return nullptr;
                return band == (side > 0 ? 0u : 2u) ? &neon : &edge;
            });
        }
        m_builder.add(edge, "Edges", node, kEdge);
        glow(m_builder.add(neon, "Edge lights", node, kNeon));
    }

    static void glow(Mesh::Part* part)
    {
        if (part)
            part->surface = Mesh::Part::Surface{.metallic = 0, .roughness = 1, .opacity = 1, .glow = 0.85f};
    }

    /// An arrow over the start line that points where the race goes.
    void addDirection(int node)
    {
        const TrackRoad::Sample at = m_track.road().samples()[m_track.start()];
        const double size = std::clamp(m_track.road().length() / 90, 14.0, 45.0), up = at.height + 10;
        const double fx = std::sin(at.heading), fz = std::cos(at.heading);
        Sheet arrow;
        const auto point = [&](double ahead, double left) {
            return arrow.point(at.at.x + (fx * ahead - fz * left) * size, up, at.at.z + (fz * ahead + fx * left) * size);
        };
        const auto tip = point(1.6, 0), l = point(0.8, 0.6), r = point(0.8, -0.6);
        const auto a = point(0.8, 0.25), b = point(0.8, -0.25), c = point(0, -0.25), d = point(0, 0.25);
        arrow.triangle(tip, r, l);
        arrow.quad(a, b, c, d);
        glow(m_builder.add(arrow, "Driving direction", node, kStart));
    }

    void addDividers()
    {
        if (m_track.dividers().empty())
            return;
        constexpr double kHeight = 1.2, kNose = 24.0; // it rises out of the road along the nose
        const int node = m_builder.addNode("Lane dividers");
        Sheet walls, tops;
        for (const TrackRoad& divider : m_track.dividers()) {
            const auto& samples = divider.samples();
            std::vector<std::vector<std::array<double, 3>>> rows(samples.size());
            for (std::size_t i = 0; i < samples.size(); ++i) {
                const double s = static_cast<double>(i) * TrackRoad::kStep;
                const double t = std::clamp(std::min(s, divider.length() - s) / kNose, 0.0, 1.0);
                const double rise = kHeight * t * t * (3 - 2 * t), half = samples[i].width / 2;
                const GroundPoint left = divider.leftOf(i);
                for (const auto& [aside, up] : {std::pair{half, 0.0}, {half, rise}, {-half, rise}, {-half, 0.0}})
                    rows[i].push_back({samples[i].at.x + left.x * aside, samples[i].height + up + 0.05,
                                       samples[i].at.z + left.z * aside});
            }
            addBands(rows, false, [&](std::size_t, std::size_t band) { return band == 1 ? &tops : &walls; });
        }
        m_builder.add(walls, "Sides", node, kEdge);
        glow(m_builder.add(tops, "Top", node, kNeon));
    }

    // ---- ground --------------------------------------------------------------------------------------------

    /// How high the ground is: that of the road there, else of the hills.
    [[nodiscard]] double groundHeight(GroundPoint at) const
    {
        RoadArea::Depth best;
        for (const RoadArea& area : m_areas)
            if (const RoadArea::Depth depth = area.at(at); depth.inside > best.inside)
                best = depth;
        return best.inside > -3 ? best.height : m_hills.at(at);
    }

    /// Dirt, water and so on that its maker painted onto the road, in cells of 2 metres.
    void addPaintedGround()
    {
        constexpr double kCell = 2.0, kAbove = 0.12;
        constexpr std::size_t kMost = 250'000;
        std::map<std::string_view, Sheet> sheets;
        Grid<double> heights;
        const auto height = [&](int i, int j) {
            const auto [known, isNew] = heights.try_emplace({i, j}, 0.0);
            if (isNew)
                known->second = groundHeight({i * kCell, j * kCell}) + kAbove;
            return known->second;
        };
        std::size_t count = 0;
        for (const auto& [name, value] : m_map["surface"]["paint"].asObject()) {
            const auto cell = gridCell(name);
            if (!cell || !value.isString() || ++count > kMost)
                continue;
            // "grass", or "grass:0.4" near the edge of a brush, where it only shows a little.
            const std::string text = value.asString();
            const std::size_t colon = text.find(':');
            double strength = 1;
            if (colon != std::string::npos)
                std::from_chars(text.data() + colon + 1, text.data() + text.size(), strength);
            if (strength < 0.5)
                continue;
            Sheet& sheet = sheets[groundOf(text.substr(0, colon)).key];
            const auto point = [&](int i, int j) { return sheet.point(i * kCell, height(i, j), j * kCell); };
            const auto [i, j] = *cell;
            sheet.quad(point(i, j), point(i, j + 1), point(i + 1, j + 1), point(i + 1, j));
        }
        if (sheets.empty())
            return;
        const int node = m_builder.addNode("Painted ground");
        for (const auto& [key, sheet] : sheets)
            m_builder.add(sheet, std::string(groundOf(key).name), node, groundOf(key).color);
    }

    void addHills()
    {
        if (m_hills.empty())
            return;
        const double step = m_hills.heights().size() > 20'000 ? CustomHills::kStep : CustomHills::kStep / 2;
        const int fine = static_cast<int>(CustomHills::kStep / step);
        Grid<double> heights;
        const auto height = [&](int i, int j) {
            const auto [known, isNew] = heights.try_emplace({i, j}, 0.0);
            if (isNew)
                known->second = m_hills.at({i * step, j * step});
            return known->second;
        };
        struct Patch {
            Sheet sheet;
            Grid<std::uint32_t> points;
        };
        std::map<std::string, Patch> patches;
        Grid<bool> done;
        const auto addCell = [&](int i, int j) {
            if (!done.try_emplace({i, j}, true).second)
                return;
            const double a = height(i, j), b = height(i + 1, j), c = height(i, j + 1), d = height(i + 1, j + 1);
            if (std::max({a, b, c, d}) < 0.05)
                return;
            const double gx = (b - a + d - c) / (2 * step), gz = (c - a + d - b) / (2 * step);
            Patch& patch = patches[m_hills.ground({(i + 0.5) * step, (j + 0.5) * step}, 1 / std::sqrt(1 + gx * gx + gz * gz))];
            const auto point = [&](int x, int z) {
                const auto [known, isNew] = patch.points.try_emplace({x, z}, 0u);
                if (isNew) {
                    known->second = patch.sheet.point(x * step, height(x, z), z * step);
                    const double nx = (height(x - 1, z) - height(x + 1, z)) / (2 * step),
                                 nz = (height(x, z - 1) - height(x, z + 1)) / (2 * step), size = std::sqrt(nx * nx + 1 + nz * nz);
                    patch.sheet.normals.insert(patch.sheet.normals.end(),
                                               {static_cast<float>(nx / size), static_cast<float>(1 / size),
                                                static_cast<float>(nz / size)});
                }
                return known->second;
            };
            patch.sheet.quad(point(i, j), point(i, j + 1), point(i + 1, j + 1), point(i + 1, j));
        };
        for (const auto& [cell, unused] : m_hills.heights()) // each height reaches two cells far
            for (int i = (cell.first - 2) * fine; i < (cell.first + 2) * fine; ++i)
                for (int j = (cell.second - 2) * fine; j < (cell.second + 2) * fine; ++j)
                    addCell(i, j);
        if (patches.empty())
            return;
        const int node = m_builder.addNode("Hills");
        for (const auto& [key, patch] : patches)
            m_builder.add(patch.sheet, std::string(groundOf(key).name), node, groundOf(key).color);
    }

    /// Walls its maker drew. The game stops cars at them, but doesn't show them.
    void addWalls()
    {
        Sheet sheet;
        for (const json::Value& wall : m_map["walls"].asArray()) {
            const double up = number(wall["h"], 6.0);
            std::optional<std::array<std::uint32_t, 2>> last;
            for (const json::Value& value : wall["points"].asArray()) {
                const auto& p = value.asArray();
                if (p.size() < 2)
                    continue;
                const double x = number(p[0]), z = number(p.size() > 2 ? p[2] : p[1]);
                const double y = p.size() > 2 ? number(p[1]) - kGround : groundHeight({x, z});
                const std::array<std::uint32_t, 2> post{sheet.point(x, y, z), sheet.point(x, y + up, z)};
                if (last)
                    sheet.quad((*last)[0], (*last)[1], post[1], post[0]);
                last = post;
            }
        }
        if (Mesh::Part* part = m_builder.add(sheet, "Drawn walls", -1, kWall)) {
            part->collision = true;
            part->material = "Wall · solid, but not seen in the game";
        }
    }

    // ---- things on it --------------------------------------------------------------------------------------

    void addPowerUps()
    {
        constexpr std::array<std::string_view, 8> kKinds{"Nitro", "Shunt", "Shield", "Barge", "Bolt", "Shock", "Mine", "Repair"};
        constexpr std::size_t kMost = 109; // that the game takes
        const auto inRow = [&](const json::Value& row) {
            const double count = row["n"].isNull() ? number(m_map["pickup_per_row"], 5) : number(row["n"]);
            return std::clamp(static_cast<int>(count > 0 ? count : 5), 1, 9);
        };
        std::map<std::string, Sheet> sheets;
        std::size_t count = 0;
        const auto add = [&](GroundPoint at, double height, const json::Value& type) {
            if (count >= kMost)
                return;
            const std::string kind = type.asString().empty() ? std::string(kKinds[count % kKinds.size()]) : type.asString();
            ++count;
            Sheet& sheet = sheets[kind];
            constexpr double kSize = 1.1;
            const double y = height + 1.6;
            const auto top = sheet.point(at.x, y + kSize, at.z), bottom = sheet.point(at.x, y - kSize, at.z);
            const std::array around{sheet.point(at.x + kSize, y, at.z), sheet.point(at.x, y, at.z + kSize),
                                    sheet.point(at.x - kSize, y, at.z), sheet.point(at.x, y, at.z - kSize)};
            for (std::size_t i = 0; i < around.size(); ++i) {
                sheet.triangle(top, around[(i + 1) % around.size()], around[i]);
                sheet.triangle(bottom, around[i], around[(i + 1) % around.size()]);
            }
        };
        const auto addRow = [&](std::size_t index, double distance, const json::Value& about) {
            const TrackRoad& way = road(index);
            const double width = way.at(distance).width;
            const int lanes = inRow(about);
            for (int lane = 0; lane < lanes; ++lane) {
                const double left = (lane - (lanes - 1) / 2.0) * width / (lanes + 1);
                const TrackRoad::Sample at = way.at(distance, left);
                add(at.at, at.height + at.slope * left, about["type"]);
            }
        };

        const json::Value& placed = m_map["pickups"];
        for (const json::Value& item : placed.asArray()) {
            if (!item.isObject())
                continue;
            const GroundPoint at{number(item["x"]), number(item["z"])};
            const double branch = item["bi"].asNumber(-1);
            const std::size_t index = branch >= 0 && branch < static_cast<double>(m_track.branches().size())
                                          ? static_cast<std::size_t>(branch) + 1 : 0;
            if (item["kind"].asString() == "single")
                add(at, groundHeight(at), item["type"]);
            else
                addRow(index, static_cast<double>(road(index).project(at).first) * TrackRoad::kStep, item);
        }
        if (!placed.isArray()) { // rows at even distances, as the map builder puts them
            const double step = std::clamp(number(m_map["pickup_step"], 150), 40.0, 600.0);
            const TrackRoad& main = m_track.road();
            const double from = static_cast<double>(m_track.start()) * TrackRoad::kStep;
            const double span = main.closed() ? main.length() : m_track.raceLength();
            const int most = static_cast<int>(kMost) / inRow({});
            std::vector<std::pair<std::size_t, double>> beside; // branch, distance
            for (std::size_t i = 0; i < m_track.branches().size(); ++i) {
                constexpr double kLead = 40.0;
                const double usable = m_track.branches()[i].length() - 2 * kLead;
                const int rows = std::max(1, static_cast<int>(usable / step));
                for (int row = 0; row < rows; ++row)
                    beside.emplace_back(i + 1, kLead + usable * (row + 0.5) / rows);
            }
            beside.resize(std::min(beside.size(), static_cast<std::size_t>(std::max(0, most - 4))));
            const int rows = std::clamp(static_cast<int>(span / step), 0, most - static_cast<int>(beside.size()));
            for (int row = 0; row < rows; ++row)
                addRow(0, besideSplits(from + step / 2 + (span - step) * row / std::max(rows - 1, 1)), {});
            for (const auto& [index, distance] : beside)
                addRow(index, distance, {});
        }
        if (sheets.empty())
            return;
        const int node = m_builder.addNode("Power-ups");
        for (const auto& [kind, sheet] : sheets)
            m_builder.add(sheet, kind, node, kPowerUp);
    }

    /// A distance along the main road, moved out of the parts that are divided into lanes.
    [[nodiscard]] double besideSplits(double distance) const
    {
        constexpr double kMargin = 12.0;
        const double length = m_track.road().length();
        for (const auto& [from, to] : m_track.splits())
            for (const double lap : {0.0, length, -length}) {
                const double at = distance + lap;
                if ((lap == 0 || m_track.road().closed()) && from - kMargin < at && at < to + kMargin)
                    return (at - from < to - at ? from - kMargin : to + kMargin) - lap;
            }
        return distance;
    }

    void addObjects()
    {
        const auto& objects = m_map["objects"].asArray();
        if (objects.empty())
            return;
        const int root = m_builder.addNode("Objects");
        std::size_t missing = 0;
        for (std::size_t i = 0; i < objects.size(); ++i) {
            const json::Value& object = objects[i];
            const json::Value& edit = m_map["edits"][std::format("obj:{}", i)];
            if (edit["hidden"].asBool())
                continue;
            const std::string id = object["id"].asString();
            const std::array<double, 3> at{number(object["x"]) + number(edit["dx"]), number(object["h"]) + number(edit["dy"]),
                                           number(object["z"]) + number(edit["dz"])};
            const double turn = number(object["turn"]) + number(edit["turn"]);
            std::array<double, 3> scale{1, 1, 1};
            if (const auto& each = edit["scale"].asArray(); each.size() == 3)
                scale = {number(each[0], 1), number(each[1], 1), number(each[2], 1)};
            else if (edit["scale"].isNumber())
                scale.fill(number(edit["scale"], 1));
            const Matrix43 place = placement(at, turn, number(edit["rx"]), number(edit["rz"]), scale);
            const std::array<float, 3> middle{place[9], place[10], place[11]};
            if (id.starts_with("ramp:")) {
                addRamp(id.substr(5), object["ramp"], placement(at, turn, number(edit["rx"]), number(edit["rz"]), {1, 1, 1}),
                        scale, root);
            } else if (id.starts_with("import:")) {
                const std::string name = id.substr(7);
                if (const Import* import = importOf(name))
                    addModel(import->mesh, anim::multiply(import->standing, place), name, root, middle);
                else
                    ++missing;
            } else if (const Mesh* model = m_objects.model(id)) {
                addModel(*model, place, "", root, middle);
            } else {
                ++missing;
            }
        }
        if (missing > 0)
            m_builder.mesh().notes.push_back(
                m_objects.isGameOpen() ? std::format("{} object(s) aren't in this game or this file", missing)
                                       : std::format("{} object(s) have a model of the game. Open Blur to see them, too", missing));
    }

    void addModel(const Mesh& model, const Matrix43& place, std::string name, int root, const std::array<float, 3>& at)
    {
        const auto elementOf = [&](const Mesh::Part& part) {
            return part.node >= 0 ? model.nodes[static_cast<std::size_t>(part.node)].name : part.name;
        };
        // Things that break hold their pieces, too ("S_…"), beside what stands there at first ("O_…").
        const auto isPiece = [&](const Mesh::Part& part) { return toLower(elementOf(part)).starts_with("s_"); };
        const bool hasWhole = std::ranges::any_of(model.parts, [&](const Mesh::Part& part) {
            return !model.isHelper(part) && !isPiece(part);
        });
        if (name.empty()) {
            const auto first = std::ranges::find_if(model.parts, [&](const Mesh::Part& part) {
                return !model.isHelper(part) && !(hasWhole && isPiece(part));
            });
            name = first == model.parts.end() ? "Object" : elementOf(*first);
        }
        const int node = m_builder.addNode(std::move(name), root, at);
        m_builder.add(model, place, [&](const Mesh::Part& part) {
            return model.isHelper(part) || (hasWhole && isPiece(part)) ? std::nullopt : std::optional(node);
        });
    }

    /// A model that is in the file, and how it is set down: on the ground, with its middle on the spot.
    struct Import {
        Mesh mesh;
        Matrix43 standing{};
    };
    const Import* importOf(const std::string& name)
    {
        const auto [known, isNew] = m_imports.try_emplace(toLower(name));
        if (!isNew)
            return known->second.get();
        const auto bytes = m_file.read("imports/" + packedName(name));
        auto mesh = bytes ? mesh::fromGlb(*bytes) : Result<Mesh>(std::unexpected(Error{}));
        if (!mesh)
            return nullptr;
        Box box;
        for (const Mesh::Part& part : mesh->parts)
            box.include(*mesh, part);
        known->second = std::make_unique<Import>();
        known->second->mesh = std::move(*mesh);
        known->second->standing = {1, 0, 0, 0, 1, 0, 0, 0, -1, -box.middle(0), -box.low[1], box.middle(2)};
        return known->second.get();
    }

    /// A ramp to jump from: its measures come from its kind, its settings and how much larger it was made.
    void addRamp(std::string_view kind, const json::Value& settings, const Matrix43& place, const std::array<double, 3>& scale,
                 int root)
    {
        struct Kind {
            std::string_view key;
            std::string_view name;
            double width, length, height;
            bool table; ///< Up, level and down again, instead of only up.
            double curve, lip;
        };
        constexpr Kind kKinds[] = {{"kicker", "Kicker", 6, 7, 1.6, false, 0.7, 0},
                                   {"jump", "Jump ramp", 8, 16, 2.6, false, 0.45, 1},
                                   {"big", "Big jump ramp", 12, 30, 5, false, 0.35, 2},
                                   {"table", "Table top", 10, 40, 3, true, 0.3, 12},
                                   {"hump", "Speed hump", 10, 10, 0.6, true, 0, 3}};
        const auto it = std::ranges::find(kKinds, kind, &Kind::key);
        const Kind& usual = it == std::end(kKinds) ? kKinds[1] : *it;
        const double width = std::max(1.0, usual.width * scale[0]), height = std::max(0.1, usual.height * scale[1]),
                     length = std::max(1.0, usual.length * scale[2]);
        const bool table = settings["shape"].isNull() ? usual.table : settings["shape"].asString() == "table";
        const double curve = std::clamp(number(settings["curve"], usual.curve), 0.0, 1.0);
        const double level = std::clamp(number(settings["lip"], usual.lip) * scale[2], 0.0, length * 0.9) / length;
        const auto climb = [&](double u) {
            u = std::clamp(u, 0.0, 1.0);
            return height * ((1 - curve) * u + curve * (1 - std::sqrt(std::max(0.0, 1 - u * u))));
        };
        const auto top = [&](double t) { // 0 at the front, 1 at the back
            const double up = table ? (1 - level) / 2 : 1 - level;
            return t <= up ? climb(t / up) : table && t >= 1 - up ? climb((1 - t) / up) : height;
        };
        constexpr int kPieces = 24;
        Sheet deck, sides;
        const auto point = [&](Sheet& sheet, double x, double y, double z) {
            const auto p = anim::apply(place, {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)});
            return sheet.point(p[0], p[1], p[2]);
        };
        for (int i = 0; i < kPieces; ++i) {
            const double t0 = static_cast<double>(i) / kPieces, t1 = static_cast<double>(i + 1) / kPieces;
            const double z0 = (t0 - 0.5) * length, z1 = (t1 - 0.5) * length, y0 = top(t0) + 0.02, y1 = top(t1) + 0.02;
            deck.quad(point(deck, -width / 2, y0, z0), point(deck, -width / 2, y1, z1), point(deck, width / 2, y1, z1),
                      point(deck, width / 2, y0, z0));
            const double x = width / 2;
            sides.quad(point(sides, x, 0, z0), point(sides, x, y0, z0), point(sides, x, y1, z1), point(sides, x, 0, z1));
            sides.quad(point(sides, -x, 0, z0), point(sides, -x, 0, z1), point(sides, -x, y1, z1), point(sides, -x, y0, z0));
        }
        const double x = width / 2, end = length / 2, back = top(1) + 0.02;
        sides.quad(point(sides, -x, 0, end), point(sides, x, 0, end), point(sides, x, back, end), point(sides, -x, back, end));
        const int node = m_builder.addNode(std::string(usual.name), root, {place[9], place[10], place[11]});
        const Ground& ground = groundOf(settings["surface"].asString("tarmac"));
        m_builder.add(deck, std::string(ground.name), node, ground.color);
        m_builder.add(sides, "Sides", node, kEdge);
    }

    const MapBuilderFile& m_file;
    const json::Value& m_map;
    CustomTrack m_track;
    CustomHills m_hills;
    std::vector<RoadArea> m_areas; ///< Of the road, then of each branch.
    GameObjects m_objects;
    std::map<std::string, std::unique_ptr<Import>> m_imports;
    MeshBuilder m_builder;
};

} // namespace

bool CustomTrackDecoder::canDecode(std::string_view extension, ByteSpan data) const
{
    return extension == "blurmap" && isMapBuilderFile(extension, data);
}

Result<Mesh> CustomTrackDecoder::decodeWith(ByteSpan data, const DecompileContext& context) const
{
    const auto file = MapBuilderFile::open(data, "blurmap");
    if (!file)
        return std::unexpected(file.error());
    auto track = CustomTrack::from(file->content);
    if (!track)
        return std::unexpected(track.error());
    return TrackBuilder(*file, context, std::move(*track)).build();
}

} // namespace viewer::games::blur
