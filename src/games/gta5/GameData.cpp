// Binary game data. Layouts after CodeWalker's Meta.cs, Pso.cs, Rbf.cs and MetaXml.cs; see docs/formats/gta5.md.

#include "GameData.hpp"

#include "Names.hpp"
#include "Resource.hpp"

#include "viewer/core/TextEdit.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <span>

namespace viewer::games::gta5 {

namespace {

constexpr std::uint32_t kArrayInfo = 0x100; ///< "Name" of the entry that describes an array's items.
constexpr int kDeepest = 64;                ///< Records in records; more is a damaged file.

using EnumEntries = std::vector<std::pair<std::uint32_t, std::int32_t>>; ///< Name, value.

/// Where a value of the text is in the file, and how it is stored.
struct Place {
    enum class Form { Switch, Signed, Unsigned, Hex, Real, Name, Choice, Switches };
    Form form = Form::Signed;
    std::size_t at = 0;
    unsigned size = 4;
    const EnumEntries* names = nullptr; ///< Choice, Switches.
    std::string_view between = ", ";    ///< Switches: what separates them.
};

std::string escaped(std::string_view text)
{
    std::string out;
    for (const char c : text) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default: out += c; break;
        }
    }
    return out;
}

std::string real(float value)
{
    return std::isfinite(value) ? std::format("{}", value) : std::isnan(value) ? "NaN" : value > 0 ? "Infinity" : "-Infinity";
}

/// Writes XML and remembers where its values came from.
class Writer {
public:
    explicit Writer(ByteSpan data, std::endian order) : m_data(data), m_order(order) {}

    std::string text = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    std::vector<Place> places;
    int depth = 0;

    void line(std::string_view content) { text += std::string(static_cast<std::size_t>(depth), ' ') + std::string(content) + '\n'; }
    void open(std::string_view tag, std::string_view more = {})
    {
        line(std::format("<{}{}{}>", tag, more.empty() ? "" : " ", more));
        ++depth;
    }
    void close(std::string_view tag)
    {
        --depth;
        line(std::format("</{}>", tag));
    }
    void empty(std::string_view tag, std::string_view more = {}) { line(std::format("<{}{}{} />", tag, more.empty() ? "" : " ", more)); }
    void problem(std::string_view what) { line(std::format("<!-- {} -->", what)); }
    /// <tag>content</tag>, or <tag /> when there is none.
    void plain(std::string_view tag, std::string_view content)
    {
        content.empty() ? empty(tag) : line(std::format("<{0}>{1}</{0}>", tag, content));
    }

    template <typename T>
    [[nodiscard]] T get(std::size_t at) const noexcept
    {
        return at <= m_data.size() && m_data.size() - at >= sizeof(T) ? loadScalar<T>(m_data, at, m_order) : T{};
    }
    [[nodiscard]] ByteSpan data() const noexcept { return m_data; }
    [[nodiscard]] std::int64_t whole(const Place& p) const noexcept
    {
        const bool isSigned = p.form == Place::Form::Signed || p.form == Place::Form::Choice;
        switch (p.size) {
        case 1: return isSigned ? get<std::int8_t>(p.at) : get<std::uint8_t>(p.at);
        case 2: return isSigned ? get<std::int16_t>(p.at) : get<std::uint16_t>(p.at);
        default: return isSigned ? std::int64_t{get<std::int32_t>(p.at)} : std::int64_t{get<std::uint32_t>(p.at)};
        }
    }
    /// The value at a place as text, marked so that a changed one can be written back.
    [[nodiscard]] std::string marked(const Place& p)
    {
        const std::string shown = this->shown(p);
        if (shown.empty())
            return {};
        places.push_back(p);
        return EditableText::mark(shown, places.size() - 1);
    }
    [[nodiscard]] std::string shown(const Place& p) const
    {
        using Form = Place::Form;
        switch (p.form) {
        case Form::Switch: return get<std::uint8_t>(p.at) != 0 ? "true" : "false";
        case Form::Signed:
        case Form::Unsigned: return std::format("{}", whole(p));
        case Form::Hex: return std::format("0x{:08X}", static_cast<std::uint32_t>(whole(p)));
        case Form::Real: return real(get<float>(p.at));
        case Form::Name: return escaped(names::label(get<std::uint32_t>(p.at)));
        case Form::Choice: {
            const std::int64_t value = whole(p);
            if (p.names)
                for (const auto& [name, number] : *p.names)
                    if (number == value)
                        return names::label(name);
            return std::format("{}", value);
        }
        case Form::Switches: {
            const auto value = static_cast<std::uint32_t>(whole(p));
            if (!p.names)
                return std::format("{}", value);
            std::string out;
            for (const auto& [name, bit] : *p.names)
                if (bit >= 0 && bit < 32 && (value >> bit & 1) != 0)
                    out += (out.empty() ? "" : std::string(p.between)) + names::label(name);
            return out;
        }
        }
        return {};
    }
    /// <tag value="…" />
    void value(std::string_view tag, const Place& p) { line(std::format("<{} value=\"{}\" />", tag, marked(p))); }
    /// <tag>…</tag>
    void words(std::string_view tag, const Place& p) { plain(tag, marked(p)); }
    void vector(std::string_view tag, std::size_t at, std::size_t count)
    {
        std::string out = std::format("<{}", tag);
        for (std::size_t i = 0; i < count; ++i)
            out += std::format(" {}=\"{}\"", "xyzw"[i], marked({.form = Place::Form::Real, .at = at + 4 * i}));
        line(out + " />");
    }
    /// Numbers in rows of `perRow`.
    void numbers(std::string_view tag, std::size_t count, std::size_t perRow, const std::function<std::string(std::size_t)>& one)
    {
        if (count == 0)
            return empty(tag);
        if (count <= perRow) {
            std::string row;
            for (std::size_t i = 0; i < count; ++i)
                row += (i > 0 ? " " : "") + one(i);
            return plain(tag, row);
        }
        open(tag);
        for (std::size_t i = 0; i < count; i += perRow) {
            std::string row;
            for (std::size_t j = i; j < std::min(count, i + perRow); ++j)
                row += (j > i ? " " : "") + one(j);
            line(row);
        }
        close(tag);
    }
    void items(std::string_view tag, std::size_t count, const std::function<std::string(std::size_t)>& one)
    {
        if (count == 0)
            return empty(tag);
        open(tag);
        for (std::size_t i = 0; i < count; ++i)
            line(std::format("<Item>{}</Item>", one(i)));
        close(tag);
    }

private:
    ByteSpan m_data;
    std::endian m_order;
};

/// What a file's text looks like, and where its values are.
struct Listing {
    std::string text; ///< With markers.
    std::vector<Place> places;
    std::endian order = std::endian::little;
};

// ---- META: resources that describe their own contents --------------------------------------------------------

/// Kinds of values in META files.
namespace meta {
enum Type : std::uint8_t {
    Structure = 0x05, StructurePointer = 0x07, Boolean = 0x01, SignedByte = 0x10, UnsignedByte = 0x11, SignedShort = 0x12,
    UnsignedShort = 0x13, SignedInt = 0x14, UnsignedInt = 0x15, Float = 0x21, FloatXyz = 0x33, FloatXyzw = 0x34,
    CharArray = 0x40, CharPointer = 0x44, Hash = 0x4A, ByteArray = 0x50, Array = 0x52, BlockPointer = 0x59,
    ByteEnum = 0x60, IntEnum = 0x62, IntFlags1 = 0x63, ShortFlags = 0x64, IntFlags2 = 0x65,
};
} // namespace meta

class MetaReader {
public:
    MetaReader(const Resource& resource, Writer& out) : m_r(resource), m_out(out)
    {
        const std::size_t structures = m_r.follow(0x20);
        for (std::size_t i = 0; i < m_r.get<std::uint16_t>(0x48); ++i) {
            const std::size_t at = structures + 0x20 * i;
            StructureInfo info;
            info.size = m_r.get<std::uint32_t>(at + 0x18);
            const std::size_t fields = m_r.follow(at + 0x10);
            for (std::size_t f = 0; f < m_r.get<std::uint16_t>(at + 0x1E); ++f) {
                const std::size_t p = fields + 0x10 * f;
                info.fields.push_back({m_r.get<std::uint32_t>(p), m_r.get<std::uint32_t>(p + 4), m_r.get<std::uint8_t>(p + 8),
                                       m_r.get<std::int16_t>(p + 10), m_r.get<std::uint32_t>(p + 12)});
            }
            m_structures.emplace(m_r.get<std::uint32_t>(at), std::move(info));
        }
        const std::size_t enums = m_r.follow(0x28);
        for (std::size_t i = 0; i < m_r.get<std::uint16_t>(0x4A); ++i) {
            const std::size_t at = enums + 0x18 * i;
            const std::size_t entries = m_r.follow(at + 8);
            EnumEntries names;
            for (std::size_t e = 0; e < std::min<std::size_t>(m_r.get<std::uint32_t>(at + 0x10), 4096); ++e)
                names.emplace_back(m_r.get<std::uint32_t>(entries + 8 * e), m_r.get<std::int32_t>(entries + 8 * e + 4));
            m_enums.emplace(m_r.get<std::uint32_t>(at), std::move(names));
        }
        const std::size_t blocks = m_r.follow(0x30);
        for (std::size_t i = 0; i < m_r.get<std::uint16_t>(0x4C); ++i)
            m_blocks.push_back({m_r.get<std::uint32_t>(blocks + 0x10 * i), m_r.get<std::uint32_t>(blocks + 0x10 * i + 4),
                                m_r.follow(blocks + 0x10 * i + 8)});
    }
    void run()
    {
        const std::size_t root = m_r.get<std::uint32_t>(0x1C);
        if (root == 0 || root > m_blocks.size())
            return m_out.problem("this file has no contents");
        const std::uint32_t type = m_blocks[root - 1].type;
        const std::string tag = names::label(type);
        const std::string name = m_r.text(m_r.follow(0x38));
        m_out.open(tag, name.empty() ? "" : std::format("name=\"{}\"", escaped(name)));
        structure(type, m_blocks[root - 1].at, 0);
        m_out.close(tag);
    }

private:
    struct Field {
        std::uint32_t name;
        std::uint32_t offset;
        std::uint8_t type;
        std::int16_t items; ///< Arrays: the field that describes the items.
        std::uint32_t key;
    };
    struct StructureInfo {
        std::size_t size = 0;
        std::vector<Field> fields;
    };
    struct Block {
        std::uint32_t type;
        std::size_t size;
        std::size_t at;
    };

    /// Pointers name a block (counted from 1) and a place in it.
    [[nodiscard]] std::size_t place(std::uint64_t pointer) const noexcept
    {
        const std::size_t block = pointer & 0xFFF;
        return block == 0 || block > m_blocks.size() ? Resource::kNowhere : m_blocks[block - 1].at + (pointer >> 12 & 0xFFFFF);
    }
    [[nodiscard]] const EnumEntries* names(std::uint32_t key) const
    {
        const auto it = m_enums.find(key);
        return it != m_enums.end() ? &it->second : nullptr;
    }

    void structure(std::uint32_t type, std::size_t at, int deep)
    {
        const auto info = m_structures.find(type);
        if (info == m_structures.end() || deep > kDeepest)
            return m_out.problem(std::format("{} isn't described in the file", names::label(type)));
        for (const Field& field : info->second.fields)
            if (field.name != kArrayInfo)
                value(info->second, field, at + field.offset, deep);
    }

    void value(const StructureInfo& owner, const Field& field, std::size_t at, int deep)
    {
        using Form = Place::Form;
        const std::string tag = names::label(field.name);
        const auto number = [&](Form form, unsigned size) { m_out.value(tag, {.form = form, .at = at, .size = size}); };
        switch (field.type) {
        case meta::Boolean: return number(Form::Switch, 1);
        case meta::SignedByte: return number(Form::Signed, 1);
        case meta::UnsignedByte:
        case meta::ByteEnum: return number(Form::Unsigned, 1);
        case meta::SignedShort: return number(Form::Signed, 2);
        case meta::UnsignedShort: return number(Form::Unsigned, 2);
        case meta::SignedInt: return number(Form::Signed, 4);
        case meta::UnsignedInt: return number(tag == "color" ? Form::Hex : Form::Unsigned, 4);
        case meta::Float: return number(Form::Real, 4);
        case meta::FloatXyz: return m_out.vector(tag, at, 3);
        case meta::FloatXyzw: return m_out.vector(tag, at, 4);
        case meta::Hash: return m_out.words(tag, {.form = Form::Name, .at = at});
        case meta::IntEnum: return m_out.words(tag, {.form = Form::Choice, .at = at, .names = names(field.key)});
        case meta::IntFlags1:
        case meta::IntFlags2: return m_out.words(tag, {.form = Form::Switches, .at = at, .names = names(field.key)});
        case meta::ShortFlags: return m_out.words(tag, {.form = Form::Choice, .at = at, .size = 2, .names = names(field.key)});
        case meta::CharArray: return m_out.plain(tag, escaped(m_r.text(at).substr(0, field.key)));
        case meta::CharPointer: {
            const ByteSpan text = m_r.bytes(place(m_r.get<std::uint64_t>(at)), m_r.get<std::uint16_t>(at + 8));
            return m_out.plain(tag, escaped({reinterpret_cast<const char*>(text.data()), text.size()}));
        }
        case meta::Structure:
            m_out.open(tag);
            structure(field.key, at, deep + 1);
            return m_out.close(tag);
        case meta::ByteArray: return fixedArray(owner, field, tag, at);
        case meta::BlockPointer: {
            const std::size_t block = m_r.get<std::uint64_t>(at) & 0xFFF;
            if (block == 0 || block > m_blocks.size())
                return m_out.empty(tag);
            const Block& bytes = m_blocks[block - 1];
            return m_out.numbers(tag, bytes.size, 32, [&](std::size_t i) { return std::format("{:02X}", m_r.get<std::uint8_t>(bytes.at + i)); });
        }
        case meta::Array: return array(owner, field, tag, at, deep);
        default: return m_out.problem(std::format("{}: unknown kind of value 0x{:02X}", tag, field.type));
        }
    }

    [[nodiscard]] const Field* itemsOf(const StructureInfo& owner, const Field& field) const noexcept
    {
        return field.items >= 0 && static_cast<std::size_t>(field.items) < owner.fields.size()
                   ? &owner.fields[static_cast<std::size_t>(field.items)]
                   : nullptr;
    }

    void fixedArray(const StructureInfo& owner, const Field& field, const std::string& tag, std::size_t at)
    {
        const Field* items = itemsOf(owner, field);
        const std::size_t count = std::min<std::size_t>(field.key, 0x10000);
        std::string row;
        for (std::size_t i = 0; i < count; ++i) {
            using Form = Place::Form;
            std::string one;
            switch (items ? items->type : 0) {
            case meta::SignedByte: one = m_out.marked({.form = Form::Signed, .at = at + i, .size = 1}); break;
            case meta::UnsignedByte: one = m_out.marked({.form = Form::Unsigned, .at = at + i, .size = 1}); break;
            case meta::SignedShort: one = m_out.marked({.form = Form::Signed, .at = at + 2 * i, .size = 2}); break;
            case meta::UnsignedShort: one = m_out.marked({.form = Form::Unsigned, .at = at + 2 * i, .size = 2}); break;
            case meta::SignedInt: one = m_out.marked({.form = Form::Signed, .at = at + 4 * i}); break;
            case meta::UnsignedInt: one = m_out.marked({.form = Form::Unsigned, .at = at + 4 * i}); break;
            case meta::Float: one = m_out.marked({.form = Form::Real, .at = at + 4 * i}); break;
            default: row += std::format("{:02X}", m_r.get<std::uint8_t>(at + i)); continue;
            }
            row += (i > 0 ? " " : "") + one;
        }
        m_out.plain(tag, row);
    }

    void array(const StructureInfo& owner, const Field& field, const std::string& tag, std::size_t at, int deep)
    {
        const Field* items = itemsOf(owner, field);
        const std::size_t count = m_r.get<std::uint16_t>(at + 8);
        const auto pointer = m_r.get<std::uint64_t>(at);
        const std::size_t first = place(pointer);
        if (!items)
            return m_out.problem(tag + ": the file doesn't say what is in this list");
        using Form = Place::Form;
        const auto numbers = [&](Form form, unsigned size) {
            m_out.numbers(tag, first == Resource::kNowhere ? 0 : count, 10,
                          [&](std::size_t i) { return m_out.marked({.form = form, .at = first + size * i, .size = size}); });
        };
        switch (items->type) {
        case meta::Structure: {
            const std::string more = std::format("itemType=\"{}\"", names::label(items->key));
            const auto info = m_structures.find(items->key);
            if (count == 0 || info == m_structures.end())
                return m_out.empty(tag, more);
            m_out.open(tag, more);
            // Long lists go on in the next block.
            std::size_t block = pointer & 0xFFF;
            std::size_t offset = pointer >> 12 & 0xFFFFF;
            for (std::size_t i = 0; i < count && block >= 1 && block <= m_blocks.size(); ++i) {
                m_out.open("Item");
                structure(items->key, m_blocks[block - 1].at + offset, deep + 1);
                m_out.close("Item");
                offset += info->second.size;
                if (offset >= m_blocks[block - 1].size) {
                    offset = 0;
                    ++block;
                }
            }
            return m_out.close(tag);
        }
        case meta::StructurePointer:
            if (count == 0 || first == Resource::kNowhere)
                return m_out.empty(tag);
            m_out.open(tag);
            for (std::size_t i = 0; i < count; ++i) {
                const auto one = m_r.get<std::uint64_t>(first + 8 * i);
                const std::size_t block = one & 0xFFF;
                if (block == 0 || block > m_blocks.size()) {
                    m_out.empty("Item");
                    continue;
                }
                const std::uint32_t type = m_blocks[block - 1].type;
                m_out.open("Item", std::format("type=\"{}\"", names::label(type)));
                structure(type, place(one), deep + 1);
                m_out.close("Item");
            }
            return m_out.close(tag);
        case meta::UnsignedInt: return numbers(Form::Unsigned, 4);
        case meta::UnsignedShort: return numbers(Form::Unsigned, 2);
        case meta::UnsignedByte: return numbers(Form::Unsigned, 1);
        case meta::Float: return numbers(Form::Real, 4);
        case meta::FloatXyz: // stored with a fourth number
            return m_out.items(tag, first == Resource::kNowhere ? 0 : count, [&](std::size_t i) {
                std::string row;
                for (std::size_t c = 0; c < 4; ++c)
                    row += (c > 0 ? ", " : "") + m_out.marked({.form = Form::Real, .at = first + 16 * i + 4 * c});
                return row;
            });
        case meta::Hash:
            return m_out.items(tag, first == Resource::kNowhere ? 0 : count,
                               [&](std::size_t i) { return m_out.marked({.form = Form::Name, .at = first + 4 * i}); });
        default: return m_out.problem(std::format("{}: a list of an unknown kind 0x{:02X}", tag, items->type));
        }
    }

    const Resource& m_r;
    Writer& m_out;
    std::map<std::uint32_t, StructureInfo> m_structures;
    std::map<std::uint32_t, EnumEntries> m_enums;
    std::vector<Block> m_blocks;
};

// ---- PSO -----------------------------------------------------------------------------------------------------

/// Kinds of values in PSO files.
namespace pso {
enum Type : std::uint8_t {
    Bool = 0x00, SByte = 0x01, UByte = 0x02, SShort = 0x03, UShort = 0x04, SInt = 0x05, UInt = 0x06, Float = 0x07,
    Float2 = 0x08, Float3 = 0x09, Float4 = 0x0A, String = 0x0B, Structure = 0x0C, Array = 0x0D, Enum = 0x0E, Flags = 0x0F,
    Map = 0x10, Float3a = 0x14, Float4a = 0x15, HFloat = 0x1E, Long = 0x20,
};
constexpr std::uint32_t kData = 0x5053494E;   // "PSIN"
constexpr std::uint32_t kMap = 0x504D4150;    // "PMAP"
constexpr std::uint32_t kSchema = 0x50534348; // "PSCH"
constexpr std::uint32_t kPointerBlock = 12;   ///< "Type" of a block that holds only pointers.
} // namespace pso

class PsoReader {
public:
    PsoReader(ByteSpan data, Writer& out) : m_out(out)
    {
        // Sections: a name and a length each, the numbers with the big end first.
        for (std::size_t at = 0; at + 8 <= data.size();) {
            const auto name = get<std::uint32_t>(at);
            const std::size_t size = get<std::uint32_t>(at + 4);
            if (name == pso::kMap)
                readMap(at);
            else if (name == pso::kSchema)
                readSchema(at);
            if (size < 8)
                break;
            at += size;
        }
    }
    void run()
    {
        const Block* root = block(m_root);
        if (!root)
            return m_out.problem("this file has no contents");
        const std::string tag = names::label(root->type);
        m_out.open(tag);
        structure(root->type, root->at, *root, 0);
        m_out.close(tag);
    }

private:
    struct Field {
        std::uint32_t name;
        std::uint8_t type;
        std::uint8_t kind;
        std::uint16_t offset;
        std::uint32_t key;
    };
    struct StructureInfo {
        std::size_t size = 0;
        std::vector<Field> fields;
    };
    struct Block {
        std::uint32_t type;
        std::size_t at;
        std::size_t size;
    };
    struct List {
        const Block* block = nullptr;
        std::size_t at = 0;
        std::size_t count = 0;
    };

    template <typename T>
    [[nodiscard]] T get(std::size_t at) const noexcept
    {
        return m_out.get<T>(at);
    }
    void readMap(std::size_t at)
    {
        m_root = get<std::uint32_t>(at + 8);
        const std::size_t count = get<std::uint16_t>(at + 12);
        for (std::size_t i = 0; i < count; ++i) {
            const std::size_t p = at + 16 + 16 * i;
            m_blocks.push_back({get<std::uint32_t>(p), get<std::uint32_t>(p + 4), get<std::uint32_t>(p + 12)});
        }
    }
    void readSchema(std::size_t at)
    {
        const std::size_t count = get<std::uint32_t>(at + 8);
        for (std::size_t i = 0; i < std::min<std::size_t>(count, 0x10000); ++i) {
            const auto name = get<std::uint32_t>(at + 12 + 8 * i);
            const std::size_t p = at + get<std::uint32_t>(at + 16 + 8 * i);
            const auto head = get<std::uint32_t>(p);
            if (head >> 24 == 1) {
                EnumEntries names;
                for (std::size_t e = 0; e < std::min<std::size_t>(head & 0xFFFFFF, 0x10000); ++e)
                    names.emplace_back(get<std::uint32_t>(p + 4 + 8 * e), get<std::int32_t>(p + 8 + 8 * e));
                m_enums.emplace(name, std::move(names));
                continue;
            }
            StructureInfo info;
            info.size = get<std::uint32_t>(p + 4);
            for (std::size_t f = 0; f < (head & 0xFFFF); ++f) {
                const std::size_t q = p + 12 + 12 * f;
                info.fields.push_back({get<std::uint32_t>(q), get<std::uint8_t>(q + 4), get<std::uint8_t>(q + 5),
                                       get<std::uint16_t>(q + 6), get<std::uint32_t>(q + 8)});
            }
            m_structures.emplace(name, std::move(info));
        }
    }

    [[nodiscard]] const Block* block(std::size_t number) const noexcept
    {
        return number == 0 || number > m_blocks.size() ? nullptr : &m_blocks[number - 1];
    }
    /// Where a pointer leads: a block (12 bits) and a place in it.
    [[nodiscard]] List follow(std::size_t at) const noexcept
    {
        const auto pointer = get<std::uint32_t>(at); // (4 empty bytes follow)
        List out;
        out.block = block(pointer & 0xFFF);
        if (out.block) {
            std::size_t offset = pointer >> 12;
            if (offset >= out.block->size && out.block->size > 0)
                offset >>= 8; // written like that by some files
            out.at = out.block->at + offset;
        }
        return out;
    }
    [[nodiscard]] List list(std::size_t at) const noexcept
    {
        List out = follow(at);
        out.count = out.block ? get<std::uint16_t>(at + 8) : 0;
        return out;
    }
    [[nodiscard]] const EnumEntries* names(std::uint32_t key) const
    {
        const auto it = m_enums.find(key);
        return it != m_enums.end() ? &it->second : nullptr;
    }
    [[nodiscard]] std::string text(const Field& field, std::size_t at)
    {
        switch (field.kind) {
        case 0: { // in place, with a fixed length
            const std::size_t length = field.key >> 16;
            const ByteSpan data = m_out.data();
            if (at > data.size() || data.size() - at < length)
                return {};
            const std::string_view all(reinterpret_cast<const char*>(data.data()) + at, length);
            return escaped(all.substr(0, all.find('\0')));
        }
        case 1:
        case 2:
        case 3: {
            const List found = follow(at);
            return found.block ? escaped(cstringAt(m_out.data(), std::min(found.at, m_out.data().size()))) : std::string{};
        }
        case 7:
        case 8: return m_out.marked({.form = Place::Form::Name, .at = at});
        default: return {};
        }
    }

    void structure(std::uint32_t type, std::size_t at, const Block& from, int deep)
    {
        const auto info = m_structures.find(type);
        if (info == m_structures.end() || deep > kDeepest)
            return m_out.problem(std::format("{} isn't described in the file", names::label(type)));
        for (const Field& field : info->second.fields)
            if (field.name != kArrayInfo)
                value(info->second, field, at + field.offset, from, deep);
    }

    void value(const StructureInfo& owner, const Field& field, std::size_t at, const Block& from, int deep)
    {
        using Form = Place::Form;
        const std::string tag = names::label(field.name);
        const auto number = [&](Form form, unsigned size) { m_out.value(tag, {.form = form, .at = at, .size = size}); };
        switch (field.type) {
        case pso::Bool: return number(Form::Switch, 1);
        case pso::SByte: return number(Form::Signed, 1);
        case pso::UByte: return number(Form::Unsigned, 1);
        case pso::SShort: return number(Form::Signed, 2);
        case pso::UShort: return number(Form::Unsigned, 2);
        case pso::HFloat: return number(Form::Signed, 2);
        case pso::SInt: return number(Form::Signed, 4);
        case pso::UInt: return number(field.kind == 1 ? Form::Hex : Form::Signed, 4);
        case pso::Long: return m_out.empty(tag, std::format("value=\"{}\"", get<std::uint64_t>(at)));
        case pso::Float: return number(Form::Real, 4);
        case pso::Float2: return m_out.vector(tag, at, 2);
        case pso::Float3:
        case pso::Float3a:
        case pso::Float4a: return m_out.vector(tag, at, 3);
        case pso::Float4: return m_out.vector(tag, at, 4);
        case pso::String: return m_out.plain(tag, text(field, at));
        case pso::Enum:
            return m_out.words(tag, {.form = Form::Choice, .at = at, .size = field.kind == 2 ? 1u : field.kind == 1 ? 2u : 4u,
                                     .names = names(field.key)});
        case pso::Flags: {
            const std::size_t index = field.key & 0xFFF;
            const EnumEntries* known = index < owner.fields.size() && owner.fields[index].name == kArrayInfo
                                           ? names(owner.fields[index].key)
                                           : nullptr;
            const Place place{.form = Form::Switches, .at = at, .size = field.kind == 2 ? 1u : field.kind == 1 ? 2u : 4u,
                              .names = known, .between = " "};
            if (known)
                return m_out.words(tag, place);
            return m_out.whole(place) != 0 ? m_out.value(tag, place) : m_out.empty(tag);
        }
        case pso::Structure: {
            if (field.kind == 0) {
                m_out.open(tag);
                structure(field.key, at, from, deep + 1);
                return m_out.close(tag);
            }
            const List found = follow(at);
            if (!found.block)
                return m_out.empty(tag);
            m_out.open(tag, std::format("type=\"{}\"", names::label(found.block->type)));
            structure(found.block->type, found.at, *found.block, deep + 1);
            return m_out.close(tag);
        }
        case pso::Array: return array(owner, field, tag, at, from, deep);
        case pso::Map: return map(tag, at, deep);
        default: return m_out.problem(std::format("{}: unknown kind of value 0x{:02X}", tag, field.type));
        }
    }

    void array(const StructureInfo& owner, const Field& field, const std::string& tag, std::size_t at, const Block& from, int deep)
    {
        std::size_t index = field.key & 0xFFFF;
        if (index >= owner.fields.size())
            index = field.key & 0xFFF;
        if (index >= owner.fields.size())
            return m_out.problem(tag + ": the file doesn't say what is in this list");
        const Field& items = owner.fields[index];
        // Lists are elsewhere, or right here with a fixed length.
        const std::size_t fixed = field.key >> 16;
        List found{&from, at, fixed};
        if (field.kind == 0 || (field.kind == 4 && items.kind == 3))
            found = list(at);
        using Form = Place::Form;
        const auto numbers = [&](Form form, unsigned size) {
            m_out.numbers(tag, found.count, 10, [&](std::size_t i) { return m_out.marked({.form = form, .at = found.at + size * i, .size = size}); });
        };
        switch (items.type) {
        case pso::Array:
            if (fixed == 0)
                return m_out.empty(tag);
            m_out.open(tag);
            for (std::size_t i = 0; i < fixed; ++i)
                array(owner, items, "Item", at + 16 * i, from, deep + 1);
            return m_out.close(tag);
        case pso::Structure: {
            if (items.kind == 3 || items.kind == 4) { // pointers to records of any kind
                const List pointers = list(at);
                if (pointers.count == 0)
                    return m_out.empty(tag);
                m_out.open(tag);
                for (std::size_t i = 0; i < pointers.count; ++i) {
                    const List one = follow(pointers.at + 8 * i);
                    if (!one.block) {
                        m_out.empty("Item");
                        continue;
                    }
                    m_out.open("Item", std::format("type=\"{}\"", names::label(one.block->type)));
                    structure(one.block->type, one.at, *one.block, deep + 1);
                    m_out.close("Item");
                }
                return m_out.close(tag);
            }
            const std::string more = std::format("itemType=\"{}\"", names::label(items.key));
            const auto info = m_structures.find(items.key);
            if (found.count == 0 || info == m_structures.end())
                return m_out.empty(tag, more);
            m_out.open(tag, more);
            for (std::size_t i = 0; i < found.count; ++i) {
                m_out.open("Item");
                structure(items.key, found.at + info->second.size * i, *found.block, deep + 1);
                m_out.close("Item");
            }
            return m_out.close(tag);
        }
        case pso::String:
            if (items.kind == 7 || items.kind == 8)
                return m_out.items(tag, found.count, [&](std::size_t i) { return m_out.marked({.form = Form::Name, .at = found.at + 4 * i}); });
            return m_out.items(tag, found.count, [&](std::size_t i) { return text(items, found.at + (items.kind == 3 ? 16 : 8) * i); });
        case pso::Float2:
        case pso::Float3:
        case pso::Float3a: {
            const std::size_t count = items.type == pso::Float2 ? 2 : 3;
            const std::size_t stride = items.type == pso::Float2 ? 8 : 16;
            return m_out.numbers(tag, found.count, 1, [&](std::size_t i) {
                std::string row;
                for (std::size_t c = 0; c < count; ++c)
                    row += (c > 0 ? ", " : "") + m_out.marked({.form = Form::Real, .at = found.at + stride * i + 4 * c});
                return row;
            });
        }
        case pso::Bool:
        case pso::UByte: return numbers(Form::Unsigned, 1);
        case pso::SByte: return numbers(Form::Signed, 1);
        case pso::UShort: return numbers(Form::Unsigned, 2);
        case pso::SShort: return numbers(Form::Signed, 2);
        case pso::SInt: return numbers(Form::Signed, 4);
        case pso::UInt: return numbers(Form::Unsigned, 4);
        case pso::Float: return numbers(Form::Real, 4);
        case pso::Enum:
            return m_out.items(tag, found.count, [&](std::size_t i) {
                return m_out.marked({.form = Form::Choice, .at = found.at + 4 * i, .names = names(items.key)});
            });
        default: return m_out.problem(std::format("{}: a list of an unknown kind 0x{:02X}", tag, items.type));
        }
    }

    /// Pairs of a key and a record or text.
    void map(const std::string& tag, std::size_t at, int deep)
    {
        List found = list(at + 8);
        if (get<std::uint32_t>(at) != 0x1000000) { // another way to write it: how many comes first
            found = follow(at + 16);
            found.count = found.block ? get<std::uint16_t>(at + 2) : 0;
        }
        if (found.count == 0)
            return m_out.empty(tag);
        const auto info = m_structures.find(found.block->type);
        const Field* key = nullptr;
        const Field* item = nullptr;
        if (info != m_structures.end())
            for (const Field& field : info->second.fields) {
                if (field.name == joaatExact("Key"))
                    key = &field;
                else if (field.name == joaatExact("Item"))
                    item = &field;
            }
        if (!key || !item)
            return m_out.problem(tag + ": pairs of an unknown kind");
        m_out.open(tag);
        for (std::size_t i = 0; i < found.count; ++i) {
            const std::size_t pair = found.at + info->second.size * i;
            const std::string name = text(*key, pair + key->offset);
            if (item->type == pso::String) {
                m_out.line(std::format("<Item type=\"String\" key=\"{}\">{}</Item>", name, text(*item, pair + item->offset)));
                continue;
            }
            List target{found.block, pair + item->offset, 1};
            std::uint32_t type = item->key;
            if (item->kind != 0 || type == 0) {
                target = follow(pair + item->offset);
                type = target.block ? target.block->type : 0;
            }
            m_out.open("Item", std::format("type=\"{}\" key=\"{}\"", names::label(type), name));
            if (target.block)
                structure(type, target.at, *target.block, deep + 1);
            m_out.close("Item");
        }
        m_out.close(tag);
    }

    Writer& m_out;
    std::size_t m_root = 0;
    std::vector<Block> m_blocks;
    std::map<std::uint32_t, StructureInfo> m_structures;
    std::map<std::uint32_t, EnumEntries> m_enums;
};

// ---- RBF: XML in binary form ---------------------------------------------------------------------------------

constexpr std::uint32_t kRbf = 0x30464252; // "RBF0"

class RbfReader {
public:
    explicit RbfReader(ByteSpan data) : m_in(data) {}

    Result<std::string> run()
    {
        std::vector<Node> open{{}};
        std::vector<std::pair<std::string, std::uint8_t>> known; // names are written out once, then numbered
        if (auto ok = m_in.skip(4); !ok)
            return std::unexpected(ok.error());
        while (m_in.remaining() > 0) {
            const auto number = m_in.read<std::uint8_t>();
            const auto type = m_in.read<std::uint8_t>();
            if (!type)
                return std::unexpected(type.error());
            if (*number == 0xFF) { // the end of a tag
                if (open.size() < 2)
                    break;
                Node done = std::move(open.back());
                open.pop_back();
                open.back().children.push_back(std::move(done));
                continue;
            }
            if (*number == 0xFD) { // text
                const auto size = m_in.read<std::uint32_t>();
                const auto bytes = size ? m_in.readBytes(*size) : Result<ByteSpan>(std::unexpected(size.error()));
                if (!bytes)
                    return std::unexpected(bytes.error());
                open.back().bytes.assign(reinterpret_cast<const char*>(bytes->data()), bytes->size());
                continue;
            }
            if (*number == known.size()) {
                auto name = text();
                if (!name)
                    return std::unexpected(name.error());
                known.emplace_back(std::move(*name), *type);
            }
            if (*number >= known.size())
                return fail(ErrorCode::InvalidFormat, "a tag uses a name that isn't there");
            if (auto ok = element(open, known[*number].first, *type); !ok)
                return std::unexpected(ok.error());
        }
        std::string out = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
        while (open.size() > 1) { // the outermost tag may not be closed
            Node done = std::move(open.back());
            open.pop_back();
            open.back().children.push_back(std::move(done));
        }
        for (const Node& node : open.front().children)
            write(node, 0, out);
        return out;
    }

private:
    struct Node {
        std::string name;
        std::string attributes; ///< Written out: ` value="1"`.
        std::string bytes;
        std::vector<Node> children;
        int pendingAttributes = 0;
        bool shorts = false;
        bool chars = false;
    };

    Result<std::string> text()
    {
        const auto size = m_in.read<std::uint16_t>();
        if (!size)
            return std::unexpected(size.error());
        return m_in.readFixedString(*size);
    }
    Result<void> element(std::vector<Node>& open, const std::string& name, std::uint8_t type)
    {
        std::string value;
        switch (type) {
        case 0x00: {
            Node node{.name = name, .attributes = {}, .bytes = {}, .children = {}};
            if (auto ok = m_in.skip(4); !ok)
                return ok;
            const auto attributes = m_in.read<std::uint16_t>();
            if (!attributes)
                return std::unexpected(attributes.error());
            node.pendingAttributes = *attributes;
            open.push_back(std::move(node));
            return {};
        }
        case 0x10: {
            const auto number = m_in.read<std::uint32_t>();
            if (!number)
                return std::unexpected(number.error());
            value = open.back().pendingAttributes > 0 ? std::format("{}", *number) : std::format("0x{:X}", *number);
            break;
        }
        case 0x20: value = "true"; break;
        case 0x30: value = "false"; break;
        case 0x40: {
            const auto number = m_in.read<float>();
            if (!number)
                return std::unexpected(number.error());
            value = real(*number);
            break;
        }
        case 0x50: {
            Node node{.name = name, .attributes = {}, .bytes = {}, .children = {}};
            for (const char axis : {'x', 'y', 'z'}) {
                const auto number = m_in.read<float>();
                if (!number)
                    return std::unexpected(number.error());
                node.attributes += std::format(" {}=\"{}\"", axis, real(*number));
            }
            open.back().children.push_back(std::move(node));
            return {};
        }
        case 0x60: {
            auto string = text();
            if (!string)
                return std::unexpected(string.error());
            if (open.back().pendingAttributes == 0) {
                Node node{.name = name, .attributes = {}, .bytes = *string + '\0', .children = {}};
                open.back().children.push_back(std::move(node));
                return {};
            }
            if (name == "content") {
                open.back().shorts = *string == "short_array";
                open.back().chars = *string == "char_array";
            }
            value = escaped(*string);
            break;
        }
        default: return fail(ErrorCode::Unsupported, "{}: unknown kind of value 0x{:02X}", name, type);
        }
        // The first values of a tag are its attributes.
        if (open.back().pendingAttributes > 0) {
            --open.back().pendingAttributes;
            open.back().attributes += std::format(" {}=\"{}\"", name, value);
        } else {
            open.back().children.push_back({.name = name, .attributes = std::format(" value=\"{}\"", value), .bytes = {}, .children = {}});
        }
        return {};
    }
    static void write(const Node& node, std::size_t depth, std::string& out)
    {
        const std::string indent(depth, ' ');
        if (node.children.empty() && node.bytes.empty()) {
            out += std::format("{}<{}{} />\n", indent, node.name, node.attributes);
            return;
        }
        if (node.shorts || node.chars) {
            out += std::format("{}<{}{}>\n", indent, node.name, node.attributes);
            const ByteSpan bytes = asBytes(node.bytes);
            for (std::size_t i = 0; i + (node.shorts ? 1 : 0) < bytes.size(); i += node.shorts ? 2 : 1)
                out += std::format("{} {}\n", indent, node.shorts ? loadScalar<std::uint16_t>(bytes, i) : std::to_integer<int>(bytes[i]));
            out += std::format("{}</{}>\n", indent, node.name);
            return;
        }
        const std::string content = escaped(node.bytes.substr(0, node.bytes.find('\0')));
        if (node.children.empty()) {
            out += std::format("{0}<{1}{2}>{3}</{1}>\n", indent, node.name, node.attributes, content);
            return;
        }
        out += std::format("{}<{}{}>{}\n", indent, node.name, node.attributes, content);
        for (const Node& child : node.children)
            write(child, depth + 1, out);
        out += std::format("{}</{}>\n", indent, node.name);
    }

    BinaryReader m_in;
};

bool isPso(ByteSpan data) noexcept
{
    return data.size() >= 16 && loadScalar<std::uint32_t>(data, 0, std::endian::big) == pso::kData;
}
bool isRbf(ByteSpan data) noexcept
{
    return data.size() >= 8 && loadScalar<std::uint32_t>(data, 0) == kRbf;
}

/// The text with markers, and where its values are in `bytes` (the unpacked file).
Result<Listing> listing(ByteSpan bytes, const Resource* resource)
{
    if (!resource && isRbf(bytes)) {
        auto text = RbfReader(bytes).run();
        if (!text)
            return std::unexpected(text.error());
        return Listing{std::move(*text), {}, std::endian::little};
    }
    const std::endian order = resource ? std::endian::little : std::endian::big;
    Writer out(bytes, order);
    if (resource)
        MetaReader(*resource, out).run();
    else
        PsoReader(bytes, out).run();
    return Listing{std::move(out.text), std::move(out.places), order};
}

/// The lines of a text that aren't blank, without the spaces around them.
std::vector<std::pair<std::string_view, std::size_t>> linesOf(std::string_view text)
{
    std::vector<std::pair<std::string_view, std::size_t>> out;
    constexpr std::string_view kSpace = " \t\r";
    for (std::size_t number = 1; !text.empty(); ++number) {
        const std::size_t end = std::min(text.find('\n'), text.size());
        std::string_view line = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        const std::size_t first = line.find_first_not_of(kSpace);
        if (first != std::string_view::npos)
            out.emplace_back(line.substr(first, line.find_last_not_of(kSpace) - first + 1), number);
    }
    return out;
}

/// The values that differ between a listing and an edited copy of it. Everything around them has to be the same.
Result<std::vector<ChangedValue>> changesIn(const EditableText& known, std::string_view edited)
{
    if (edited.starts_with("\xEF\xBB\xBF")) // a byte order mark from an editor
        edited.remove_prefix(3);
    const auto before = linesOf(known.text);
    const auto after = linesOf(edited);
    std::vector<ChangedValue> out;
    std::size_t value = 0;
    for (std::size_t i = 0; i < before.size(); ++i) {
        const std::string_view line = before[i].first;
        const auto start = static_cast<std::size_t>(line.data() - known.text.data());
        if (i >= after.size())
            return fail(ErrorCode::InvalidFormat, "the text ends too early: \"{}\" is missing", line);
        const auto [now, number] = after[i];
        const auto differs = [&] {
            return fail(ErrorCode::InvalidFormat, "line {}: expected \"{}\" but found \"{}\". Only values can be changed; "
                                                  "lines can't be added or removed",
                        number, line, now);
        };
        // Fixed text and values take turns.
        std::size_t from = 0; // in `line`
        std::size_t at = 0;   // in `now`
        for (; value < known.values.size() && known.values[value].first < start + line.size(); ++value) {
            const std::size_t begin = known.values[value].first - start;
            const std::size_t end = known.values[value].second - start;
            if (now.substr(std::min(at, now.size()), begin - from) != line.substr(from, begin - from))
                return differs();
            at += begin - from;
            const bool last = value + 1 == known.values.size() || known.values[value + 1].first >= start + line.size();
            const std::string_view behind = line.substr(end, last ? std::string_view::npos : known.values[value + 1].first - start - end);
            const std::size_t stop = last ? (now.size() >= at + behind.size() && now.ends_with(behind) ? now.size() - behind.size()
                                                                                                       : std::string_view::npos)
                                          : now.find(behind, at);
            if (stop == std::string_view::npos)
                return differs();
            const std::string_view text = now.substr(at, stop - at);
            if (text != line.substr(begin, end - begin))
                out.push_back({value, std::string(text), number});
            from = end;
            at = stop;
        }
        if (now.substr(std::min(at, now.size())) != line.substr(from))
            return differs();
    }
    if (after.size() > before.size())
        return fail(ErrorCode::InvalidFormat, "line {}: \"{}\" is new. Only values can be changed; lines can't be added or removed",
                    after[before.size()].second, after[before.size()].first);
    return out;
}

/// Writes one changed value.
Result<void> store(std::span<std::byte> bytes, const Place& place, std::endian order, const ChangedValue& change)
{
    using Form = Place::Form;
    const std::string& text = change.text;
    const auto put = [&]<typename T>(T value) {
        if constexpr (std::is_integral_v<T> && sizeof(T) > 1) {
            if (order != std::endian::little)
                value = std::byteswap(value);
        } else if constexpr (std::is_floating_point_v<T>) {
            auto bits = std::bit_cast<std::uint32_t>(value);
            if (order != std::endian::little)
                bits = std::byteswap(bits);
            storeScalar(bytes, place.at, bits);
            return;
        }
        if constexpr (std::is_integral_v<T>)
            storeScalar(bytes, place.at, value);
    };
    const auto putWhole = [&](std::int64_t value) -> Result<void> {
        const std::int64_t limit = std::int64_t{1} << (8 * place.size);
        const bool isSigned = place.form == Form::Signed || place.form == Form::Choice;
        if (value >= (isSigned ? limit / 2 : limit) || value < (isSigned ? -limit / 2 : 0))
            return fail(ErrorCode::InvalidFormat, "line {}: {} doesn't fit there", change.line, text);
        switch (place.size) {
        case 1: put(static_cast<std::uint8_t>(value)); break;
        case 2: put(static_cast<std::uint16_t>(value)); break;
        default: put(static_cast<std::uint32_t>(value)); break;
        }
        return {};
    };
    const auto numberOf = [&](std::string_view name) -> std::optional<std::int32_t> {
        if (place.names)
            for (const auto& [hash, number] : *place.names)
                if (names::label(hash) == name)
                    return number;
        return std::nullopt;
    };
    switch (place.form) {
    case Form::Switch:
        if (text != "true" && text != "false")
            return fail(ErrorCode::InvalidFormat, "line {}: write true or false", change.line);
        put(static_cast<std::uint8_t>(text == "true"));
        return {};
    case Form::Real: {
        const auto value = parseReal(text);
        if (!value)
            return fail(ErrorCode::InvalidFormat, "line {}: '{}' isn't a number", change.line, text);
        put(static_cast<float>(*value));
        return {};
    }
    case Form::Name: put(names::parse(text)); return {};
    case Form::Switches: {
        if (place.names) {
            std::uint32_t value = 0;
            std::string_view rest = text;
            while (!rest.empty()) {
                const std::size_t end = std::min(rest.find_first_of(", "), rest.size());
                const std::string_view name = rest.substr(0, end);
                rest.remove_prefix(std::min(end + 1, rest.size()));
                if (name.empty())
                    continue;
                const auto bit = numberOf(name);
                if (!bit || *bit < 0 || *bit > 31)
                    return fail(ErrorCode::InvalidFormat, "line {}: there is no '{}' to switch on here", change.line, name);
                value |= 1u << *bit;
            }
            return putWhole(value);
        }
        [[fallthrough]];
    }
    default: {
        if (const auto known = numberOf(text))
            return putWhole(*known);
        const auto value = parseInteger(text);
        if (!value)
            return fail(ErrorCode::InvalidFormat, "line {}: '{}' isn't possible here", change.line, text);
        return putWhole(*value);
    }
    }
}

} // namespace

bool GameDataDecompiler::canDecompile(std::string_view extension, ByteSpan data) const
{
    if (isPso(data) || isRbf(data))
        return true;
    const auto header = ResourceHeader::read(data);
    return header && header->version == 2 && (extension == "ymap" || extension == "ytyp" || extension == "ymt" || extension == "meta");
}

Result<std::string> GameDataDecompiler::decompile(ByteSpan data) const
{
    std::optional<Resource> resource;
    if (ResourceHeader::startsLikeOne(data)) {
        auto opened = Resource::open(data);
        if (!opened)
            return std::unexpected(opened.error());
        resource = std::move(*opened);
    }
    const auto found = listing(resource ? resource->data() : data, resource ? &*resource : nullptr);
    if (!found)
        return std::unexpected(found.error());
    return EditableText::finish(found->text).text;
}

Result<ByteBuffer> GameDataDecompiler::recompile(ByteSpan original, std::string_view text, const DecompileContext&) const
{
    if (isRbf(original))
        return fail(ErrorCode::Unsupported, "files of this kind (RBF) can't be changed yet");
    std::optional<Resource> resource;
    if (ResourceHeader::startsLikeOne(original)) {
        auto opened = Resource::open(original);
        if (!opened)
            return std::unexpected(opened.error());
        resource = std::move(*opened);
    }
    // The places name lists of the reader, so it has to stay until everything is written.
    const ByteBuffer before = resource ? resource->edit() : ByteBuffer(original.begin(), original.end());
    ByteBuffer after = before;
    const std::endian order = resource ? std::endian::little : std::endian::big;
    Writer out(before, order);
    std::optional<MetaReader> metaReader;
    std::optional<PsoReader> psoReader;
    if (resource)
        metaReader.emplace(*resource, out).run();
    else
        psoReader.emplace(before, out).run();
    std::vector<std::size_t> ids;
    const EditableText known = EditableText::finish(out.text, &ids);
    const auto changes = changesIn(known, text);
    if (!changes)
        return std::unexpected(changes.error());
    for (const ChangedValue& change : *changes)
        if (auto ok = store(after, out.places[ids[change.index]], order, change); !ok)
            return std::unexpected(ok.error());
    if (!resource)
        return after;
    resource->edit() = std::move(after);
    return resource->pack();
}

// ---- Texts ---------------------------------------------------------------------------------------------------

namespace {

constexpr std::uint32_t kGxt2 = 0x47585432; // "2TXG" in the file

} // namespace

bool TextTableDecompiler::canDecompile(std::string_view extension, ByteSpan data) const
{
    return extension == "gxt2" && data.size() >= 16 && loadScalar<std::uint32_t>(data, 0) == kGxt2;
}

Result<std::string> TextTableDecompiler::decompile(ByteSpan data) const
{
    const std::size_t count = loadScalar<std::uint32_t>(data, 4);
    if (count > data.size() / 8)
        return fail(ErrorCode::InvalidFormat, "the list of texts is longer than the file");
    std::string out;
    for (std::size_t i = 0; i < count; ++i) {
        const auto hash = loadScalar<std::uint32_t>(data, 8 + 8 * i);
        const std::size_t at = loadScalar<std::uint32_t>(data, 12 + 8 * i);
        const std::string name = names::find(hash);
        std::string text(at < data.size() ? cstringAt(data, at) : std::string_view{});
        std::string safe;
        for (const char c : text) {
            if (c == '\n')
                safe += "\\n";
            else if (c == '\r')
                safe += "\\r";
            else
                safe += c;
        }
        out += std::format("{} = {}\n", name.empty() ? std::format("0x{:08X}", hash) : name, safe);
    }
    return out;
}

Result<ByteBuffer> TextTableDecompiler::recompile(ByteSpan, std::string_view text, const DecompileContext&) const
{
    std::map<std::uint32_t, std::string> texts; // sorted: the game looks them up by their hash
    std::size_t number = 0;
    while (!text.empty()) {
        ++number;
        const std::size_t end = std::min(text.find('\n'), text.size());
        std::string_view line = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        if (line.ends_with('\r'))
            line.remove_suffix(1);
        if (line.find_first_not_of(" \t") == std::string_view::npos)
            continue;
        const std::size_t equals = line.find('=');
        if (equals == std::string_view::npos)
            return fail(ErrorCode::InvalidFormat, "line {}: a text needs a name and \"=\" in front", number);
        std::string_view key = line.substr(0, equals);
        while (key.ends_with(' ') || key.ends_with('\t'))
            key.remove_suffix(1);
        std::string_view value = line.substr(equals + 1);
        if (value.starts_with(' '))
            value.remove_prefix(1);
        std::uint32_t hash = joaat(key);
        if (key.starts_with("0x")) {
            const auto parsed = parseUnsigned(key);
            if (!parsed || *parsed > 0xFFFFFFFF)
                return fail(ErrorCode::InvalidFormat, "line {}: '{}' isn't a number", number, key);
            hash = static_cast<std::uint32_t>(*parsed);
        }
        std::string stored;
        for (std::size_t i = 0; i < value.size(); ++i) {
            if (value[i] == '\\' && i + 1 < value.size() && (value[i + 1] == 'n' || value[i + 1] == 'r'))
                stored += value[++i] == 'n' ? '\n' : '\r';
            else
                stored += value[i];
        }
        if (!texts.emplace(hash, std::move(stored)).second)
            return fail(ErrorCode::InvalidFormat, "line {}: '{}' is there twice", number, key);
    }
    // Head, list of {hash, place}, a second head with the file's end, the texts.
    const std::size_t first = 16 + 8 * texts.size();
    std::vector<std::uint32_t> head{kGxt2, static_cast<std::uint32_t>(texts.size())};
    std::string all;
    for (const auto& [hash, value] : texts) {
        head.push_back(hash);
        head.push_back(static_cast<std::uint32_t>(first + all.size()));
        all += value;
        all += '\0';
    }
    head.push_back(kGxt2);
    head.push_back(static_cast<std::uint32_t>(first + all.size()));
    ByteBuffer out;
    out.append_range(std::as_bytes(std::span(head)));
    out.append_range(asBytes(all));
    return out;
}

} // namespace viewer::games::gta5
