#pragma once

#include "MeshBuilder.hpp"
#include "SceneStream.hpp"

#include "viewer/core/Image.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace viewer::games::blur {

using Point = std::array<float, 3>;

/// What the game makes of an element's name. It goes by the name alone, in every car: "e_HeadLight_TopLeft" is a
/// headlight, at the top left.
struct PartName {
    std::string kind;  ///< "headlight", in small letters. Empty: the name means nothing to the game.
    std::string place; ///< "topleft", or empty.

    [[nodiscard]] static PartName of(std::string_view element);
    /// Tyres, rims, brakes and hubs.
    [[nodiscard]] bool isAtWheel() const noexcept;
    [[nodiscard]] bool isWindow() const noexcept { return kind == "window"; }
    /// Everything on it is drawn as glass.
    [[nodiscard]] bool isGlass() const noexcept { return isWindow() || kind.ends_with("lightcover"); }
};

/// The 3D model of one of the game's cars, to make another car of it: parts are taken out and put in, the wheels move, and
/// what the rest of the file says about all that is put right in the end.
class CarModel {
public:
    [[nodiscard]] static Result<CarModel> open(ByteSpan file);
    /// The file with everything that was changed.
    [[nodiscard]] Result<ByteBuffer> save();

    /// A part in the file's own list ("e_door_left"), whether anything is drawn of it or not.
    struct Element {
        std::string name;
        PartName meaning;
        std::array<float, 9> rotation{1, 0, 0, 0, 1, 0, 0, 0, 1};
        Point position{};
        Box box;               ///< In its own space.
        std::uint32_t tag = 0; ///< By which its collision shape is found.

        [[nodiscard]] Point inCar(const Point& p) const noexcept;
    };
    using Which = std::function<bool(const Element&)>;

    [[nodiscard]] const std::vector<Element>& elements() const noexcept { return m_elements; }
    /// The number of an element by its name, in any capitals.
    [[nodiscard]] std::optional<std::size_t> find(std::string_view name) const;
    /// The box around everything that is drawn of these elements, in the car.
    [[nodiscard]] Box boxOf(const Which& which) const;

    /// Stops drawing everything on these elements.
    void stopDrawing(const Which& which);
    /// Gives elements that draw nothing a name the game can't read. Without that it would still make a lamp of an empty
    /// lamp, with its glow, and a door of a missing door. Returns how many.
    std::size_t retireEmpty();

    /// A picture that surfaces can have. Returns its number.
    int addPicture(const std::string& name, const image::Surfaces& surfaces);

    /// What a surface looks like.
    struct Look {
        enum class Kind {
            Solid,  ///< A picture or a colour.
            CutOut, ///< A picture with holes, or that is see-through in places.
            Paint,  ///< The colour the player picks.
            Glass,
        };
        Kind kind = Kind::Solid;
        int picture = -1;                          ///< From addPicture(), or -1.
        std::array<float, 3> colour{};             ///< Without a picture. As light, 0 to 1.
        std::array<float, 2> mirror{0.05f, 0.35f}; ///< How much it mirrors: seen straight, and at a flat angle.
    };
    struct Corner {
        Point position{}, normal{};          ///< In the car.
        std::array<float, 2> uv{};
        std::array<std::uint8_t, 4> light{}; ///< How much light gets there, and from where: see lightAt().
    };
    /// Adds a surface to an element, drawn at every distance. Its triangles face where cross(b - a, c - a) points.
    [[nodiscard]] Result<void> draw(std::size_t element, const Look& look, std::span<const Corner> corners,
                                    std::span<const std::uint32_t> triangles);

    /// Takes over the tyres, rims and brakes of another car, instead of its own. Returns what the other one has at its wheels and
    /// this one has no place for.
    [[nodiscard]] Result<std::vector<std::string>> takeWheels(const CarModel& from);
    /// Moves everything at a wheel. `hubs`: where the middles of the right wheels go, front and back; the left ones mirror them.
    void moveWheels(const std::array<Point, 2>& hubs);
    /// Stretches the shapes that collide, and the one that throws the shadow, with the car's box from `before` to `now`.
    [[nodiscard]] Result<void> stretchShapes(const Box& before, const Box& now);

    /// What Corner::light is for a place that nothing covers, with a surface that looks this way. `shiny` from 0 to 1: the game
    /// takes part of it for how much a surface mirrors.
    [[nodiscard]] static std::array<std::uint8_t, 4> lightAt(const Point& normal, float shiny) noexcept;

private:
    struct ListAt {
        std::size_t package = 0;
        scene::Object* object = nullptr;
    };
    struct PartAt {
        std::size_t list = 0, part = 0;
    };

    [[nodiscard]] scene::RenderList& listOf(std::size_t index) const { return *m_lists[index].object->list; }
    [[nodiscard]] scene::ValueTable& valuesOf(std::size_t index) const;
    [[nodiscard]] std::string effectOf(const PartAt& at) const; ///< In small letters, without ".fx".
    [[nodiscard]] scene::VertexBuffer* cornersOf(const scene::RenderList& list, const scene::Geometry& part) const;
    [[nodiscard]] scene::IndexBuffer* indicesOf(const scene::RenderList& list, const scene::Geometry& part) const;

    [[nodiscard]] std::optional<PartAt> patternFor(std::span<const std::string_view> effects) const;
    [[nodiscard]] std::uint32_t typeLike(std::size_t list, std::uint32_t type, const std::string& effect);
    [[nodiscard]] std::uint32_t elementRow(scene::RenderList& list, std::uint32_t table, std::uint32_t element);
    /// Puts a part at the end of those that are drawn together with it, to be seen from every direction.
    void insert(std::size_t list, std::size_t bucket, scene::Geometry part, const scene::Bounds& bounds);
    // For takeWheels(): the number here of an effect, a kind of material, a picture, corners and their declaration that another
    // car has. What isn't here yet is added.
    [[nodiscard]] std::uint32_t effectNamed(const std::string& name);
    [[nodiscard]] std::uint32_t typeFrom(std::size_t list, const scene::MaterialType& type);
    [[nodiscard]] Result<std::uint32_t> pictureFrom(const CarModel& from, const scene::Index& index);
    [[nodiscard]] std::uint32_t cornersLike(std::size_t list, const scene::VertexBuffer& corners);
    [[nodiscard]] std::uint32_t declarationFrom(const CarModel& from, std::uint32_t number);
    [[nodiscard]] int clearPicture();
    [[nodiscard]] Result<void> add(const PartAt& pattern, const std::string& effect, std::size_t element, const Look& look,
                                   std::span<const Corner> corners, std::span<const std::uint32_t> triangles);

    /// Calls `visit(element, points in the element's space)` for everything that is drawn, except the shadow.
    void eachDrawn(const std::function<void(std::size_t, std::span<const Point>)>& visit) const;
    void compact();
    void fillEmptyBuffers();
    void shrinkUnusedPictures();
    [[nodiscard]] Result<void> refreshBoxes();

    ByteBuffer m_file;
    ByteBuffer m_shapes;                       ///< What collides, as it stands in the file.
    ByteBuffer m_header, m_rows, m_groups;     ///< The tables, as they stand in the file.
    std::vector<std::string> m_names;          ///< The table of names.
    std::vector<std::string> m_wayToScene;     ///< The names of the chunks around it, and its own.
    std::vector<Element> m_elements;
    std::unique_ptr<scene::Scene> m_scene;
    std::vector<ListAt> m_lists;
    int m_clearPicture = -1;
};

/// A .model file whose pictures have other names: `names` holds the new ones by the old ones in small letters. Nothing else in it
/// changes. The file as it is when it has none of these pictures.
[[nodiscard]] Result<ByteBuffer> withPicturesNamed(ByteSpan file, const std::map<std::string, std::string>& names);

} // namespace viewer::games::blur
