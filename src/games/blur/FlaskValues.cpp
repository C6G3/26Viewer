// Records of Blur's data tables as values, and back. How a table looks inside: FlaskTable.hpp and docs/formats/blur.md.

#include "FlaskValues.hpp"

#include "viewer/core/Compression.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <deque>
#include <format>
#include <map>
#include <set>

namespace viewer::games::blur {

namespace {

enum FieldKind : std::uint8_t { kValue, kEnum, kFlags, kStruct, kPointer, kRecord };
enum LayoutKind : std::uint16_t { kObjects, kPointers, kRecords };
enum Primitive : std::uint16_t { kBool = 1, kSigned8 = 2, kSigned32 = 4, kSigned64 = 5, kUnsigned64 = 9, kFloat = 10, kDouble = 11, kText = 12, kLocId = 14 };

constexpr std::uint32_t kNothing = 0xFFFFFFFF; ///< In place of a pointer or a reference.
constexpr std::uint16_t kDefinedElsewhere = 0xFFFF;
constexpr int kDeepest = 48;
constexpr std::string_view kTypeName = "@type";
constexpr std::string_view kLink = "-> 0x";

/// The tables have one byte per letter.
std::string fromLatin1(std::string_view text)
{
    std::string out;
    for (const char c : text) {
        const auto code = static_cast<std::uint8_t>(c);
        if (code < 0x80) {
            out += c;
            continue;
        }
        out += static_cast<char>(0xC0 | code >> 6);
        out += static_cast<char>(0x80 | (code & 0x3F));
    }
    return out;
}

/// Letters that aren't in the game's alphabet become "?".
std::string toLatin1(std::string_view text)
{
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto code = static_cast<std::uint8_t>(text[i]);
        if (code < 0x80) {
            out += text[i];
            continue;
        }
        const bool fits = (code & 0xFC) == 0xC0 && i + 1 < text.size();
        out += fits ? static_cast<char>(code << 6 | (static_cast<std::uint8_t>(text[i + 1]) & 0x3F)) : '?';
        while (i + 1 < text.size() && (static_cast<std::uint8_t>(text[i + 1]) & 0xC0) == 0x80)
            ++i;
    }
    return out;
}

class Reader {
public:
    Reader(const FlaskPack& pack, const FlaskPack::Block& block) : m_pack(pack), m_block(block) {}

    Result<json::Value> read()
    {
        const FlaskPack::Layout& own = m_block.layouts[0];
        json::Value values = object(own.type, own.start, 0);
        if (!m_problem.empty())
            return fail(ErrorCode::InvalidFormat, "{}", m_problem);
        return values;
    }

private:
    json::Value broken(std::string_view what)
    {
        if (m_problem.empty())
            m_problem = std::format("the record is damaged ({})", what);
        return {};
    }

    static json::Value whole(std::uint32_t number) { return static_cast<std::int64_t>(number); }

    template <typename T>
    T number(std::size_t at)
    {
        if (at > m_block.objects.size() || sizeof(T) > m_block.objects.size() - at) {
            broken("a value is outside of it");
            return T{};
        }
        return loadScalar<T>(m_block.objects, at);
    }

    void addFields(std::size_t type, std::size_t at, int depth, json::Object& out)
    {
        const FlaskPack::Type& described = m_pack.types[type];
        for (std::size_t i = 0; i < described.baseCount; ++i) {
            const FlaskPack::Base& base = m_pack.bases[described.firstBase + i];
            if (depth < kDeepest)
                addFields(base.type, at + base.offset, depth + 1, out);
        }
        for (std::size_t i = 0; i < described.fieldCount; ++i) {
            const FlaskPack::Field& field = m_pack.fields[described.firstField + i];
            out.emplace_back(field.name, field.array ? list(field, at + field.offset, depth)
                                                     : value(field.kind, field.type, at + field.offset, depth));
        }
    }

    json::Value object(std::size_t type, std::size_t at, int depth)
    {
        if (depth > kDeepest || !m_problem.empty())
            return broken("it goes round in circles");
        json::Object out;
        addFields(type, at, depth, out);
        return out;
    }

    json::Value list(const FlaskPack::Field& field, std::size_t at, int depth)
    {
        const auto layout = number<std::uint16_t>(at), first = number<std::uint16_t>(at + 2);
        const auto count = number<std::uint32_t>(at + 4);
        json::Array out;
        if (count == 0 || !m_problem.empty())
            return out;
        if (layout >= m_block.layouts.size() || first >= m_block.layouts[layout].count || first + std::uint64_t{count} > m_block.layouts[layout].count)
            return broken("a list is too long");
        const FlaskPack::Layout& items = m_block.layouts[layout];
        const std::size_t size = items.elementSize(m_pack);
        for (std::size_t i = 0; i < count && m_problem.empty(); ++i) {
            out.push_back(value(field.kind, field.kind == kStruct ? items.type : field.type, items.start + (first + i) * size, depth));
            if (field.kind == kStruct && items.type != field.type && out.back().isObject())
                out.back().set(kTypeName, m_pack.types[items.type].name);
        }
        return out;
    }

    json::Value value(std::uint8_t kind, std::size_t type, std::size_t at, int depth)
    {
        if (type >= m_pack.types.size())
            return broken("a field has no type");
        const FlaskPack::Type& described = m_pack.types[type];
        if (kind == kStruct)
            return object(type, at, depth + 1);
        const auto raw = number<std::uint32_t>(at);
        switch (kind) {
        case kEnum: return raw < described.fieldCount ? json::Value(m_pack.fields[described.firstField + raw].name) : whole(raw);
        case kFlags: return flags(described, raw);
        case kPointer: {
            const std::size_t layout = raw & 0xFFFF, item = raw >> 16;
            if (raw == kNothing)
                return {};
            if (layout >= m_block.layouts.size() || item >= m_block.layouts[layout].count)
                return broken("a pointer leads nowhere");
            const FlaskPack::Layout& items = m_block.layouts[layout];
            json::Value target = object(items.type, items.start + item * items.elementSize(m_pack), depth + 1);
            if (items.type != type)
                target.set(kTypeName, m_pack.types[items.type].name);
            return target;
        }
        case kRecord:
            if (raw == kNothing)
                return {};
            return raw < m_pack.records.size() ? json::Value(flaskLink(m_pack.records[raw].id)) : broken("a reference leads nowhere");
        default: return plain(described, raw, at);
        }
    }

    json::Value flags(const FlaskPack::Type& type, std::uint32_t raw) const
    {
        json::Array names;
        for (std::uint32_t bit = 0; bit < 32; ++bit)
            if (raw >> bit & 1)
                names.push_back(bit < type.fieldCount ? json::Value(m_pack.fields[type.firstField + bit].name) : whole(1u << bit));
        return names;
    }

    json::Value plain(const FlaskPack::Type& type, std::uint32_t raw, std::size_t at)
    {
        switch (type.primitive) {
        case kBool: return raw != 0;
        case kSigned8:
        case kSigned32: return static_cast<std::int32_t>(raw);
        case kSigned64: return std::to_string(number<std::int64_t>(at));
        case kUnsigned64: return std::to_string(number<std::uint64_t>(at));
        case kFloat: return static_cast<double>(std::bit_cast<float>(raw));
        case kDouble: return number<double>(at);
        case kText: return raw < m_block.strings.size() ? fromLatin1(m_block.strings.c_str() + raw) : std::string();
        default: return whole(raw);
        }
    }

    const FlaskPack& m_pack;
    const FlaskPack::Block& m_block;
    std::string m_problem;
};

/// A record of a new table: its objects, and their texts.
struct NewBlock {
    std::vector<FlaskPack::Layout> layouts;
    ByteBuffer objects;
    std::string texts;
};

/// Puts one record's values into the form a table has them in.
class Builder {
public:
    /// `mention` is told about every record that is referred to, and gives its place in the table.
    using Mention = std::function<std::uint32_t(std::uint32_t id, std::uint16_t type)>;

    Builder(const FlaskPack& pack, Mention mention) : m_pack(pack), m_mention(std::move(mention)) {}

    Result<NewBlock> build(std::uint16_t type, const json::Value& values)
    {
        add(type, kObjects, {&values, 1});
        // What fields point at comes after all lists.
        while (!m_pointers.empty() && m_problem.empty()) {
            const Pointer next = m_pointers.front();
            m_pointers.pop_front();
            const std::uint16_t target = add(typeOf(*next.value, next.type), kObjects, {next.value, 1});
            storeScalar(m_parts[next.part], next.at, std::uint32_t{target}); // (the first one there)
        }
        if (!m_problem.empty())
            return fail(ErrorCode::InvalidFormat, "{}", m_problem);
        NewBlock block{m_layouts, {}, m_texts};
        for (const ByteBuffer& part : m_parts) {
            block.objects.resize((block.objects.size() + 3) / 4 * 4);
            block.objects.append_range(part);
        }
        block.texts.resize((block.texts.size() + 3) / 4 * 4);
        return block;
    }

private:
    struct Pointer {
        std::size_t part, at;
        std::uint16_t type;
        const json::Value* value;
    };

    void wrong(std::string text)
    {
        if (m_problem.empty())
            m_problem = std::move(text);
    }

    std::uint16_t typeOf(const json::Value& value, std::uint16_t expected)
    {
        const std::string name = value[kTypeName].asString();
        if (name.empty())
            return expected;
        const auto found = std::ranges::find(m_pack.types, name, &FlaskPack::Type::name);
        if (found == m_pack.types.end()) {
            wrong(std::format("the game's table has no type {}", name));
            return expected;
        }
        return static_cast<std::uint16_t>(found - m_pack.types.begin());
    }

    /// A list of things. Returns its number.
    std::uint16_t add(std::uint16_t type, LayoutKind kind, std::span<const json::Value> items)
    {
        const std::size_t number = m_parts.size();
        if (items.size() > 0xFFFF || number >= 0xFFFF) {
            wrong("a list is too long");
            return 0;
        }
        const std::size_t size = kind == kObjects ? m_pack.types[type].size : 4;
        m_layouts.push_back({type, static_cast<std::uint16_t>(items.size()), kind});
        m_parts.emplace_back(size * items.size());
        std::uint8_t field = static_cast<std::uint8_t>(m_pack.types[type].kind);
        if (kind != kObjects)
            field = kind == kPointers ? kPointer : kRecord;
        for (std::size_t i = 0; i < items.size() && m_problem.empty(); ++i)
            put(number, field, type, i * size, items[i], 0);
        return static_cast<std::uint16_t>(number);
    }

    void putObject(std::size_t part, std::size_t type, std::size_t at, const json::Value& values, int depth)
    {
        const FlaskPack::Type& described = m_pack.types[type];
        if (depth > kDeepest)
            return wrong("the values are nested too deeply");
        for (std::size_t i = 0; i < described.baseCount; ++i) {
            const FlaskPack::Base& base = m_pack.bases[described.firstBase + i];
            putObject(part, base.type, at + base.offset, values, depth + 1);
        }
        for (std::size_t i = 0; i < described.fieldCount && m_problem.empty(); ++i) {
            const FlaskPack::Field& field = m_pack.fields[described.firstField + i];
            const auto member = std::ranges::find(values.asObject(), field.name, &std::pair<std::string, json::Value>::first);
            if (member == values.asObject().end())
                return wrong(std::format("{} needs a value for {}", described.name, field.name));
            if (field.array)
                putList(part, field, at + field.offset, member->second);
            else
                put(part, field.kind, field.type, at + field.offset, member->second, depth + 1);
        }
    }

    void putList(std::size_t part, const FlaskPack::Field& field, std::size_t at, const json::Value& items)
    {
        const LayoutKind kind = field.kind == kRecord ? kRecords : field.kind == kPointer ? kPointers : kObjects;
        const std::size_t count = items.asArray().size();
        std::uint16_t type = field.type;
        if (field.kind == kStruct && count) { // (they stand one after the other, so all are the same)
            type = typeOf(items.asArray().front(), field.type);
            if (std::ranges::any_of(items.asArray(), [&](const json::Value& item) { return typeOf(item, field.type) != type; }))
                return wrong(std::format("everything in the list {} has to have the same {}", field.name, kTypeName));
        }
        const std::uint32_t place = count ? add(type, kind, items.asArray()) : kNothing;
        store(part, at, place);
        store(part, at + 4, static_cast<std::uint32_t>(count));
    }

    template <typename T>
    void store(std::size_t part, std::size_t at, T value)
    {
        if (at > m_parts[part].size() || sizeof(T) > m_parts[part].size() - at)
            return wrong("a field is outside of its record");
        storeScalar(m_parts[part], at, value);
    }

    void put(std::size_t part, std::uint8_t kind, std::uint16_t type, std::size_t at, const json::Value& value, int depth)
    {
        const FlaskPack::Type& described = m_pack.types[type];
        switch (kind) {
        case kStruct: return putObject(part, type, at, value, depth);
        case kEnum: return store(part, at, item(described, value).value_or(0));
        case kFlags: {
            std::uint32_t bits = 0;
            for (const json::Value& flag : value.asArray())
                bits |= flag.isNumber() ? static_cast<std::uint32_t>(flag.asNumber()) : 1u << item(described, flag).value_or(0);
            return store(part, at, bits);
        }
        case kPointer:
            store(part, at, kNothing);
            if (value.isObject())
                m_pointers.push_back({part, at, type, &value});
            return;
        case kRecord: {
            const auto id = flaskLinked(value);
            if (!id && !value.isNull())
                return wrong("a reference to another record looks like this: \"-> 0x1234abcd\"");
            return store(part, at, id ? m_mention(*id, type) : kNothing);
        }
        default: return putPlain(part, described, at, value);
        }
    }

    /// The number of an item of an enum or a set of flags.
    std::optional<std::uint32_t> item(const FlaskPack::Type& type, const json::Value& value)
    {
        if (value.isNumber())
            return static_cast<std::uint32_t>(value.asNumber());
        for (std::uint32_t i = 0; i < type.fieldCount; ++i)
            if (m_pack.fields[type.firstField + i].name == value.asString())
                return i;
        wrong(std::format("{} has no {}", type.name, value.asString("such value")));
        return std::nullopt;
    }

    template <typename T>
    T wide(const json::Value& value)
    {
        const std::string text = value.asString();
        T number{};
        if (std::from_chars(text.data(), text.data() + text.size(), number).ec != std::errc())
            wrong("a long number is missing");
        return number;
    }

    void putPlain(std::size_t part, const FlaskPack::Type& type, std::size_t at, const json::Value& value)
    {
        switch (type.primitive) {
        case kBool: return store(part, at, std::uint32_t{value.asBool()});
        case kSigned8:
        case kSigned32: return store(part, at, static_cast<std::int32_t>(value.asNumber()));
        case kSigned64: return store(part, at, wide<std::int64_t>(value));
        case kUnsigned64: return store(part, at, wide<std::uint64_t>(value));
        case kFloat: return store(part, at, static_cast<float>(value.asNumber()));
        case kDouble: return store(part, at, value.asNumber());
        case kText: return store(part, at, textAt(toLatin1(value.asString())));
        default: return store(part, at, static_cast<std::uint32_t>(value.asNumber()));
        }
    }

    std::uint32_t textAt(const std::string& text)
    {
        const auto [known, isNew] = m_textAt.try_emplace(text, static_cast<std::uint32_t>(m_texts.size()));
        if (isNew)
            m_texts += text + '\0';
        return known->second;
    }

    const FlaskPack& m_pack;
    Mention m_mention;
    std::vector<FlaskPack::Layout> m_layouts;
    std::vector<ByteBuffer> m_parts; ///< The bytes of each layout.
    std::string m_texts;
    std::map<std::string, std::uint32_t> m_textAt;
    std::deque<Pointer> m_pointers; ///< Fields that still have to point at something.
    std::string m_problem;
};

/// Gives a record's objects other names, where they are.
class Renamer {
public:
    /// `mention` is told about every record that is referred to, by its place in the old table, and gives the one in the new table.
    using Mention = std::function<std::uint32_t(std::uint32_t)>;

    Renamer(const FlaskPack& pack, const FlaskPack::Block& block, const FlaskNames& names, Mention mention)
        : m_pack(pack), m_from(block), m_names(names), m_mention(std::move(mention)), m_block{block.layouts, ByteBuffer(block.objects.begin(), block.objects.end()), {}}
    {
    }

    Result<NewBlock> run()
    {
        for (const FlaskPack::Layout& layout : m_from.layouts)
            for (std::size_t i = 0; i < layout.count && layout.kind != kPointers; ++i) {
                const std::size_t at = layout.start + i * layout.elementSize(m_pack);
                const auto kind = layout.kind == kRecords ? std::uint8_t{kRecord} : static_cast<std::uint8_t>(m_pack.types[layout.type].kind);
                rename(kind, layout.type, at, "", 0);
            }
        if (m_isBroken)
            return fail(ErrorCode::InvalidFormat, "a record is damaged");
        m_block.texts.resize((m_block.texts.size() + 3) / 4 * 4);
        return std::move(m_block);
    }

private:
    void renameFields(std::size_t type, std::size_t at, int depth)
    {
        const FlaskPack::Type& described = m_pack.types[type];
        if (depth > kDeepest) {
            m_isBroken = true;
            return;
        }
        for (std::size_t i = 0; i < described.baseCount; ++i) {
            const FlaskPack::Base& base = m_pack.bases[described.firstBase + i];
            renameFields(base.type, at + base.offset, depth + 1);
        }
        for (std::size_t i = 0; i < described.fieldCount; ++i)
            if (const FlaskPack::Field& field = m_pack.fields[described.firstField + i]; !field.array) // (what is in a list has a place of its own)
                rename(field.kind, field.type, at + field.offset, field.name, depth);
    }

    void rename(std::uint8_t kind, std::size_t type, std::size_t at, const std::string& field, int depth)
    {
        if (type >= m_pack.types.size()) {
            m_isBroken = true;
            return;
        }
        if (kind == kStruct)
            return renameFields(type, at, depth + 1);
        const std::uint16_t primitive = kind == kValue ? m_pack.types[type].primitive : std::uint16_t{0};
        if (kind != kRecord && primitive != kText && primitive != kLocId)
            return;
        if (at > m_block.objects.size() || m_block.objects.size() - at < 4) {
            m_isBroken = true;
            return;
        }
        const auto raw = loadScalar<std::uint32_t>(m_block.objects, at);
        if (kind == kRecord) {
            if (raw != kNothing && raw >= m_pack.records.size())
                m_isBroken = true;
            else if (raw != kNothing)
                storeScalar(m_block.objects, at, m_mention(raw));
        } else if (primitive == kLocId) {
            if (const auto now = m_names.texts.find(raw); now != m_names.texts.end())
                storeScalar(m_block.objects, at, now->second);
        } else if (raw < m_from.strings.size()) {
            const std::string text = fromLatin1(m_from.strings.c_str() + raw);
            const std::string now = toLatin1(m_names.change ? m_names.change(field, text) : text);
            const auto [known, isNew] = m_textAt.try_emplace(now, static_cast<std::uint32_t>(m_block.texts.size()));
            if (isNew)
                m_block.texts += now + '\0';
            storeScalar(m_block.objects, at, known->second);
        }
    }

    const FlaskPack& m_pack;
    const FlaskPack::Block& m_from;
    const FlaskNames& m_names;
    Mention m_mention;
    NewBlock m_block;
    std::map<std::string, std::uint32_t> m_textAt;
    bool m_isBroken = false;
};

/// Where a record is in a new table.
struct Place {
    std::uint16_t type = 0;
    std::uint16_t block = kDefinedElsewhere;
    std::uint32_t index = 0;
};
using Places = std::map<std::uint32_t, Place>; ///< By id, which is their order in there.

void count(Places& places)
{
    std::uint32_t index = 0;
    for (auto& [id, place] : places)
        place.index = index++;
}

/// A table with the types of `like`, and these records.
Result<ByteBuffer> assembled(ByteSpan like, const FlaskPack& pack, const Places& places, std::span<const NewBlock> blocks)
{
    ByteBuffer recordPart, blockPart, layoutPart, dataPart;
    const auto put = [](ByteBuffer& out, auto value) {
        out.resize(out.size() + sizeof(value));
        storeScalar(out, out.size() - sizeof(value), value);
    };
    std::vector<std::uint32_t> recordOf(blocks.size());
    for (const auto& [id, place] : places) {
        put(recordPart, id);
        put(recordPart, place.type);
        put(recordPart, place.block);
        if (place.block < recordOf.size())
            recordOf[place.block] = place.index;
    }
    std::size_t layouts = 0;
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        const NewBlock& block = blocks[i];
        const ByteBuffer texts = pack.version == 2 ? scrambleFlaskText(block.texts)
                                                   : ByteBuffer(asBytes(block.texts).begin(), asBytes(block.texts).end());
        put(blockPart, recordOf[i]);
        put(blockPart, static_cast<std::uint32_t>(block.layouts.size()));
        put(blockPart, static_cast<std::uint32_t>(block.objects.size()));
        put(blockPart, static_cast<std::uint32_t>(texts.size()));
        for (const FlaskPack::Layout& layout : block.layouts) {
            put(layoutPart, layout.type);
            put(layoutPart, layout.count);
            put(layoutPart, layout.kind);
        }
        layouts += block.layouts.size();
        dataPart.append_range(block.objects);
        dataPart.append_range(texts);
    }

    // The sections that describe the types are the same as in the game's table.
    constexpr std::array<std::size_t, 8> kSizes{12, 4, 8, 1, 8, 16, 6, 1};
    ByteBuffer out(like.begin(), like.begin() + 0x48);
    for (std::size_t s = 0; s < kSizes.size(); ++s) {
        out.resize((out.size() + 3) / 4 * 4);
        storeScalar(out, 8 + 8 * s, static_cast<std::uint32_t>(out.size()));
        const std::array<std::pair<const ByteBuffer*, std::size_t>, 4> made{{{&recordPart, places.size()},
                                                                             {&blockPart, blocks.size()},
                                                                             {&layoutPart, layouts},
                                                                             {&dataPart, dataPart.size()}}};
        const std::size_t size = s < 4 ? pack.sectionCount[s] : made[s - 4].second;
        storeScalar(out, 12 + 8 * s, static_cast<std::uint32_t>(size));
        if (s < 4)
            out.append_range(like.subspan(pack.sectionOffset[s], size * kSizes[s]));
        else
            out.append_range(*made[s - 4].first);
    }
    if (const auto check = readFlask(out); !check)
        return fail(ErrorCode::InvalidFormat, "the new table doesn't read back: {}", check.error().message);
    return out;
}

} // namespace

Result<json::Value> flaskValues(const FlaskPack& pack, const FlaskPack::Record& record)
{
    if (record.block >= pack.blocks.size())
        return fail(ErrorCode::NotFound, "record 0x{:08x} is in another table", record.id);
    return Reader(pack, pack.blocks[record.block]).read();
}

std::string flaskLink(std::uint32_t id) { return std::format("{}{:08x}", kLink, id); }

std::optional<std::uint32_t> flaskLinked(const json::Value& value)
{
    const std::string text = value.asString();
    std::uint32_t id = 0;
    const char* const end = text.data() + text.size();
    if (!text.starts_with(kLink) || std::from_chars(text.data() + kLink.size(), end, id, 16).ec != std::errc())
        return std::nullopt;
    return id;
}

std::vector<std::uint32_t> flaskLinks(const json::Value& value)
{
    std::vector<std::uint32_t> out;
    const auto collect = [&](const auto& self, const json::Value& from) -> void {
        if (const auto id = flaskLinked(from); id && !std::ranges::contains(out, *id))
            out.push_back(*id);
        for (const json::Value& item : from.asArray())
            self(self, item);
        for (const auto& [name, member] : from.asObject())
            self(self, member);
    };
    collect(collect, value);
    return out;
}

const json::Value& valueAt(const json::Value& values, std::string_view path) noexcept
{
    const json::Value* at = &values;
    while (!path.empty()) {
        const std::size_t end = path.find('.');
        at = &(*at)[path.substr(0, end)];
        path = end == std::string_view::npos ? std::string_view() : path.substr(end + 1);
    }
    return *at;
}

void setValueAt(json::Value& values, std::string_view path, json::Value value)
{
    const std::size_t end = path.find('.');
    if (end != std::string_view::npos) {
        json::Value inner = values[path.substr(0, end)];
        setValueAt(inner, path.substr(end + 1), std::move(value));
        value = std::move(inner);
    }
    values.set(path.substr(0, end), std::move(value));
}

std::uint32_t detail::firstRecordId(std::string_view name) noexcept
{
    std::string small(name);
    for (char& c : small)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return compression::crc32(asBytes(small)) & 0x7FFFFFFF;
}

Result<ByteBuffer> makeFlask(ByteSpan like, std::span<const FlaskRecord> records)
{
    const auto pack = readFlask(like);
    if (!pack)
        return std::unexpected(pack.error());
    std::map<std::uint32_t, std::uint16_t> known; // id -> type
    for (const FlaskPack::Record& record : pack->records)
        known.emplace(record.id, record.type);

    // Twice: only when everything they mention is known, it is clear where in the table each record is.
    Places places;
    std::vector<std::uint16_t> types;
    for (const FlaskRecord& record : records) {
        const auto type = std::ranges::find(pack->types, record.type, &FlaskPack::Type::name);
        if (type == pack->types.end())
            return fail(ErrorCode::NotFound, "the game's table has no type {}", record.type);
        types.push_back(static_cast<std::uint16_t>(type - pack->types.begin()));
        if (!places.emplace(record.id, Place{types.back(), static_cast<std::uint16_t>(types.size() - 1)}).second)
            return fail(ErrorCode::InvalidFormat, "two records have the number 0x{:08x}", record.id);
    }
    std::vector<NewBlock> blocks;
    for (int round = 0; round < 2; ++round) {
        blocks.clear();
        for (std::size_t i = 0; i < records.size(); ++i) {
            Builder builder(*pack, [&](std::uint32_t id, std::uint16_t type) {
                const auto mentioned = known.find(id);
                return places.try_emplace(id, Place{mentioned != known.end() ? mentioned->second : type}).first->second.index;
            });
            auto block = builder.build(types[i], records[i].values);
            if (!block)
                return fail(block.error().code, "{} 0x{:08x}: {}", records[i].type, records[i].id, block.error().message);
            blocks.push_back(std::move(*block));
        }
        count(places);
    }
    return assembled(like, *pack, places, blocks);
}

Result<ByteBuffer> renamedFlask(ByteSpan table, const FlaskNames& names)
{
    const auto pack = readFlask(table);
    if (!pack)
        return std::unexpected(pack.error());
    std::vector<std::uint32_t> newIds; // in the order of the old table
    for (const FlaskPack::Record& record : pack->records) {
        const auto now = names.records.find(record.id);
        newIds.push_back(now != names.records.end() ? now->second : record.id);
    }
    // The blocks stay in their order. A record that isn't defined here is only in the list if all are, or if one mentions it.
    Places places;
    std::vector<const FlaskPack::Block*> wanted;
    std::vector<std::uint16_t> newBlocks;
    for (const FlaskPack::Block& block : pack->blocks) {
        const bool isWanted = names.only.empty() || names.only.contains(pack->records[block.record].id);
        newBlocks.push_back(isWanted ? static_cast<std::uint16_t>(wanted.size()) : kDefinedElsewhere);
        if (isWanted)
            wanted.push_back(&block);
    }
    for (std::size_t i = 0; i < pack->records.size(); ++i) {
        const FlaskPack::Record& record = pack->records[i];
        const std::uint16_t block = record.block != kDefinedElsewhere ? newBlocks[record.block] : kDefinedElsewhere;
        if (block == kDefinedElsewhere && !names.only.empty())
            continue;
        if (!places.emplace(newIds[i], Place{record.type, block}).second)
            return fail(ErrorCode::InvalidFormat, "two records have the number 0x{:08x}", newIds[i]);
    }
    // Twice, as in makeFlask().
    std::vector<NewBlock> blocks;
    for (int round = 0; round < 2; ++round) {
        blocks.clear();
        for (const FlaskPack::Block* block : wanted) {
            const auto mention = [&](std::uint32_t old) { return places.try_emplace(newIds[old], Place{pack->records[old].type}).first->second.index; };
            auto renamed = Renamer(*pack, *block, names, mention).run();
            if (!renamed)
                return std::unexpected(renamed.error());
            blocks.push_back(std::move(*renamed));
        }
        count(places);
    }
    return assembled(table, *pack, places, blocks);
}

} // namespace viewer::games::blur
