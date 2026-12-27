// Both directions of the scene stream. Every kind of object is described once, by a function `io` that is used with a
// Reader and with a Writer. The order of the fields is that of Blur.exe's own readers (0x6D0000 to 0x6F0000).

#include "SceneStream.hpp"

#include <algorithm>
#include <format>
#include <type_traits>

namespace viewer::games::blur::scene {

namespace {

constexpr std::string_view kArchive = "ARCH";
constexpr std::uint32_t kLongestList = 1u << 22;
constexpr std::uint32_t kLongestText = 1u << 16;

/// After a mistake it gives nothing but zeros, and says in the end what was wrong.
class Reader {
public:
    static constexpr bool kReads = true;

    explicit Reader(ByteSpan data) : m_data(data) {}

    [[nodiscard]] bool good() const noexcept { return m_problem.empty(); }
    [[nodiscard]] const std::string& problem() const noexcept { return m_problem; }
    [[nodiscard]] std::size_t place() const noexcept { return m_at; }

    void wrong(std::string_view what)
    {
        if (good())
            m_problem = std::format("{} at byte {} of the scene", what, m_at);
    }

    template <typename T>
        requires std::is_arithmetic_v<T>
    void number(T& value)
    {
        value = T{};
        if (const ByteSpan bytes = take(sizeof(T)); !bytes.empty())
            value = loadScalar<T>(bytes, 0);
    }

    void version(Version& value)
    {
        const ByteSpan bytes = take(4);
        value = 0;
        if (bytes.empty())
            return;
        if (bytes[0] != std::byte{'R'} || bytes[1] != std::byte{'A'})
            return wrong("an object was expected");
        value = loadScalar<Version>(bytes, 2);
    }

    void bytes(ByteBuffer& data, std::size_t size)
    {
        const ByteSpan from = take(size);
        data.assign(from.begin(), from.end());
    }
    void bytes(std::span<std::byte> data)
    {
        if (const ByteSpan from = take(data.size()); !from.empty())
            std::ranges::copy(from, data.begin());
    }

    void text(std::string& value)
    {
        std::uint32_t size = 0;
        number(size);
        if (size > kLongestText)
            return wrong("a text is too long");
        const ByteSpan from = take(size);
        value.assign(reinterpret_cast<const char*>(from.data()), from.size());
    }

    /// Makes room for as many things as the stream says.
    template <typename T>
    void length(std::vector<T>& items)
    {
        std::uint32_t count = 0;
        number(count);
        if (count > kLongestList || count > m_data.size() - std::min(m_at, m_data.size()))
            return wrong("a list is too long");
        items.clear();
        items.resize(count);
    }

    void blob(Blob& blob)
    {
        version(blob.version);
        std::uint32_t size = 0;
        number(size);
        number(blob.alignment);
        const std::size_t gap = gapBefore(m_at);
        const ByteSpan between = take(gap);
        if (std::ranges::any_of(between, [](std::byte b) { return b != std::byte{0}; }))
            wrong("something is in the gap before data");
        bytes(blob.data, size);
    }

    static std::size_t gapBefore(std::size_t place) noexcept { return 5 + (16 - (place + 5) % 16) % 16; }

private:
    ByteSpan take(std::size_t size)
    {
        if (!good())
            return {};
        if (size > m_data.size() - m_at) {
            wrong("it ends too early");
            return {};
        }
        const ByteSpan out = m_data.subspan(m_at, size);
        m_at += size;
        return out;
    }

    ByteSpan m_data;
    std::size_t m_at = 0;
    std::string m_problem;
};

class Writer {
public:
    static constexpr bool kReads = false;

    [[nodiscard]] static constexpr bool good() noexcept { return true; }
    [[nodiscard]] ByteBuffer& out() noexcept { return m_out; }
    static void wrong(std::string_view) noexcept {}

    template <typename T>
        requires std::is_arithmetic_v<T>
    void number(T& value)
    {
        m_out.resize(m_out.size() + sizeof(T));
        storeScalar(m_out, m_out.size() - sizeof(T), value);
    }
    void version(Version& value)
    {
        m_out.push_back(std::byte{'R'});
        m_out.push_back(std::byte{'A'});
        number(value);
    }
    void bytes(ByteBuffer& data, std::size_t) { m_out.append_range(data); }
    void bytes(std::span<std::byte> data) { m_out.append_range(data); }
    void text(std::string& value)
    {
        auto size = static_cast<std::uint32_t>(value.size());
        number(size);
        m_out.append_range(asBytes(value));
    }
    template <typename T>
    void length(std::vector<T>& items)
    {
        auto count = static_cast<std::uint32_t>(items.size());
        number(count);
    }
    void blob(Blob& blob)
    {
        version(blob.version);
        auto size = static_cast<std::uint32_t>(blob.data.size());
        number(size);
        number(blob.alignment);
        m_out.resize(m_out.size() + Reader::gapBefore(m_out.size()));
        m_out.append_range(blob.data);
    }

private:
    ByteBuffer m_out;
};

template <typename S, typename Fn>
void each(S& s, auto& items, Fn&& io)
{
    s.length(items);
    for (auto& item : items) {
        if (!s.good())
            return;
        io(item);
    }
}

template <typename S, typename T, typename Fn>
void list(S& s, List<T>& items, Fn&& io)
{
    s.version(items.version);
    each(s, items.items, io);
}

void byteList(auto& s, ByteList& bytes)
{
    s.version(bytes.version);
    auto size = static_cast<std::uint32_t>(bytes.data.size());
    s.number(size);
    s.bytes(bytes.data, size);
}

void index(auto& s, Index& i)
{
    s.number(i.package);
    s.number(i.item);
}

void pair(auto& s, Pair& p)
{
    s.version(p.version);
    s.number(p.first);
    s.number(p.second);
}

void bounds(auto& s, Bounds& b)
{
    s.version(b.version);
    for (float& value : b.box)
        s.number(value);
}

void bits(auto& s, Bits& b)
{
    s.version(b.version);
    s.number(b.count);
    byteList(s, b.bytes);
}

void node(auto& s, Node& n)
{
    s.version(n.version);
    s.text(n.name);
    s.version(n.versionOfNodes);
    each(s, n.nodes, [&](Index& i) { index(s, i); });
    index(s, n.parent);
    index(s, n.location);
}

void cullNode(auto& s, CullNode& c, Version version)
{
    node(s, c.node);
    bounds(s, c.bounds);
    bits(s, c.visible);
    if (version >= 1)
        s.number(c.group);
    if (version >= 2)
        bits(s, c.portals);
}

void materialType(auto& s, MaterialType& m)
{
    s.version(m.version);
    s.text(m.effect);
    s.version(m.versionOfInputs);
    each(s, m.inputs, [&](MaterialInput& input) {
        s.version(input.version);
        s.text(input.name);
        s.number(input.type);
        s.number(input.count);
    });
    s.number(m.size);
    s.number(m.alignment);
    s.version(m.versionOfOffsets);
    each(s, m.offsets, [&](std::uint16_t& offset) { s.number(offset); });
    s.number(m.list);
    s.number(m.unknown);
}

/// How many bytes a value has, by its type. 0: it is a pair.
constexpr std::array<std::uint8_t, 11> kValueSizes{1, 1, 2, 2, 4, 4, 4, 4, 0, 0, 4};

template <typename S>
void valueTable(S& s, ValueTable& table, const std::vector<MaterialType>& types)
{
    auto count = static_cast<std::uint32_t>(table.sets.size());
    s.number(count);
    s.number(table.bytes);
    if (S::kReads) {
        if (count > kLongestList)
            return s.wrong("a list is too long");
        table.sets.clear();
    }
    for (std::uint32_t i = 0; i < count && s.good(); ++i) {
        if (S::kReads)
            table.sets.emplace_back();
        ValueSet& set = table.sets[i];
        s.number(set.type);
        if (set.type >= types.size())
            return s.wrong("values belong to no effect");
        const MaterialType& type = types[set.type];
        if (type.size == 0)
            continue;
        std::size_t next = 0;
        for (const MaterialInput& input : type.inputs)
            for (std::uint32_t k = 0; k < input.count && s.good(); ++k, ++next) {
                if (input.type >= kValueSizes.size())
                    return s.wrong("a value has an unknown type");
                if (S::kReads)
                    set.values.push_back({kValueSizes[input.type], {}, {}});
                MaterialValue& value = set.values[next];
                if (value.size == 0)
                    pair(s, value.pair);
                else
                    s.bytes(std::span(value.raw).first(value.size));
            }
    }
}

void materialList(auto& s, MaterialList& m)
{
    s.version(m.version);
    s.version(m.versionOfTypes);
    each(s, m.types, [&](MaterialType& type) { materialType(s, type); });
    valueTable(s, m.values, m.types);
}

void stream(auto& s, Stream& st)
{
    s.version(st.version);
    for (std::uint32_t* word : {&st.buffer, &st.unknown1, &st.offset, &st.unknown3})
        s.number(*word);
    pair(s, st.values);
}

void geometry(auto& s, Geometry& g)
{
    s.version(g.version);
    for (std::uint32_t* word : {&g.effect, &g.declaration, &g.primitive, &g.indexBuffer, &g.element})
        s.number(*word);
    pair(s, g.elementRow);
    if (g.version)
        pair(s, g.declarationPair);
    s.version(g.versionOfStates);
    for (std::uint32_t& word : g.states)
        s.number(word);
    s.bytes(std::span(g.stateBytes));
    for (std::uint32_t& word : g.moreStates)
        s.number(word);
    s.version(g.versionOfRanges);
    each(s, g.ranges, [&](Range& r) {
        s.version(r.version);
        for (std::uint32_t* word : {&r.start, &r.count, &r.least, &r.corners})
            s.number(*word);
    });
    s.version(g.versionOfStreams);
    each(s, g.streams, [&](Stream& st) { stream(s, st); });
}

void draw(auto& s, Draw& d)
{
    s.version(d.version);
    s.number(d.geometry);
    pair(s, d.instance);
    list(s, d.streams, [&](Stream& st) { stream(s, st); });
    s.number(d.unknown);
}

void instanced(auto& s, Instanced& i)
{
    s.version(i.version);
    draw(s, i.draw);
    stream(s, i.instance);
}

void bucket(auto& s, Bucket& b)
{
    s.version(b.version);
    s.number(b.count);
    s.number(b.first);
    for (std::uint32_t& word : b.unknown)
        s.number(word);
}

void visibility(auto& s, Visibility& v)
{
    s.version(v.version);
    s.number(v.directions);
    if (v.version)
        list(s, v.rowOf, [&](std::uint16_t& row) { s.number(row); });
    s.number(v.rowSize);
    byteList(s, v.rows);
}

void renderList(auto& s, RenderList& r, Version version)
{
    s.version(r.versionOfNode);
    cullNode(s, r.node, r.versionOfNode);
    const auto parts = [&](Geometry& g) { geometry(s, g); };
    const auto boxes = [&](Bounds& b) { bounds(s, b); };
    const auto tagged = [&](TaggedBytes& t) {
        s.number(t.tag);
        byteList(s, t.bytes);
    };
    const auto buckets = [&](Bucket& b) { bucket(s, b); };
    const auto draws = [&](Draw& d) { draw(s, d); };
    const auto many = [&](Instanced& i) { instanced(s, i); };
    const auto numbers = [&](std::uint32_t& n) { s.number(n); };
    const auto bitPairs = [&](BitPair& b) {
        s.version(b.version);
        for (Bits& half : b.bits)
            bits(s, half);
    };
    const auto materials = [&](MaterialList& m) { materialList(s, m); };
    const auto twoLists = [&] {
        r.extra.items.resize(2);
        for (MaterialList& extra : r.extra.items)
            materialList(s, extra);
    };
    if (version < 2) {
        list(s, r.buckets, buckets);
        list(s, r.bounds, boxes);
        list(s, r.tagged[0], tagged);
        if (version == 1) {
            s.number(r.unknown);
            list(s, r.numbers, numbers);
            list(s, r.bitPairs, bitPairs);
        }
        list(s, r.parts, parts);
        list(s, r.drawBounds, boxes);
        list(s, r.tagged[1], tagged);
        list(s, r.draws, draws);
        list(s, r.instancedBounds, boxes);
        list(s, r.tagged[2], tagged);
        list(s, r.instanced, many);
        list(s, r.geometry, parts);
        materialList(s, r.materials);
        twoLists();
    } else {
        materialList(s, r.materials);
        list(s, r.parts, parts);
        list(s, r.draws, draws);
        list(s, r.instanced, many);
        list(s, r.geometry, parts);
        valueTable(s, r.values, r.materials.types);
        list(s, r.buckets, buckets);
        list(s, r.bounds, boxes);
        list(s, r.drawBounds, boxes);
        list(s, r.instancedBounds, boxes);
        for (Visibility& v : r.visibility)
            visibility(s, v);
        list(s, r.numbers, numbers);
        list(s, r.bitPairs, bitPairs);
        if (version == 3)
            twoLists();
        else if (version > 3)
            list(s, r.extra, materials);
    }
    for (List<Index>* resources : {&r.indexBuffers, &r.vertexBuffers, &r.textures})
        list(s, *resources, [&](Index& i) { index(s, i); });
    list(s, r.groups, [&](ResourceGroup& g) {
        s.version(g.version);
        s.number(g.kind);
        for (List<GroupEntry>& entries : g.lists)
            list(s, entries, [&](GroupEntry& e) {
                s.version(e.version);
                index(s, e.resource);
                s.number(e.unknown);
            });
    });
}

template <typename S>
void object(S& s, Object& o)
{
    s.number(o.kind);
    const auto make = [](auto& pointer) -> auto& {
        if constexpr (S::kReads)
            pointer = std::make_unique<typename std::remove_reference_t<decltype(pointer)>::element_type>();
        return *pointer;
    };
    if (o.kind == Object::kNothing)
        return;
    if (o.kind == Object::kMaterials) {
        s.version(o.versionOfPointer);
        return materialList(s, make(o.materials));
    }
    if (o.kind != Object::kNamed)
        return s.wrong("an object is of an unknown kind");
    s.text(o.className);
    if (o.className == Object::kCull) {
        s.version(o.version);
        cullNode(s, make(o.cull), o.version);
    } else if (o.className == Object::kRenderList) {
        s.version(o.versionOfPointer);
        s.version(o.version);
        renderList(s, make(o.list), o.version);
    } else {
        s.wrong("an object is of an unknown class");
    }
}

void sampler(auto& s, Sampler& sampler)
{
    s.version(sampler.version);
    for (std::size_t i = 0; i < (sampler.version ? 10u : 9u); ++i)
        s.number(sampler.words[i]);
}

void texture(auto& s, Texture& t)
{
    s.text(t.name);
    s.number(t.key);
    s.version(t.versionOfWrapper);
    s.version(t.version);
    s.number(t.kind);
    s.text(t.sameName);
    sampler(s, t.sampler);
    s.number(t.hash);
    auto size = static_cast<std::uint32_t>(t.data.size());
    s.number(size);
    s.bytes(t.data, size);
}

/// Levels have sections and blobs here, models don't.
template <typename S>
void nothing(S& s, Version& version)
{
    std::uint32_t count = 0;
    s.version(version);
    s.number(count);
    if (count != 0)
        s.wrong("this is no model but a level");
}

void content(auto& s, Content& c)
{
    s.version(c.versionOfWrapper);
    s.version(c.version);
    nothing(s, c.versionOfSections);
    nothing(s, c.versionOfBlobs);
    if (c.version) {
        list(s, c.bounds, [&](Bounds& b) { bounds(s, b); });
        nothing(s, c.versionOfBlobs2);
    }
    if (c.version > 1)
        nothing(s, c.versionOfBlobs3);
    if (c.version >= 3)
        s.number(c.tail);
}

void sceneObject(auto& s, SceneObject& o)
{
    s.version(o.version);
    s.version(o.versionOfHead);
    s.number(o.head);
    s.version(o.versionOfClass);
    s.text(o.rootClass);
    s.version(o.versionOfRootWrapper);
    s.version(o.versionOfRoot);
    cullNode(s, o.root, o.versionOfRoot);
    list(s, o.declarations, [&](List<DeclarationElement>& declaration) {
        list(s, declaration, [&](DeclarationElement& e) {
            s.version(e.version);
            s.number(e.stream);
            s.number(e.offset);
            s.number(e.type);
            s.number(e.method);
            s.number(e.usage);
            s.number(e.index);
        });
    });
    list(s, o.effects, [&](EffectName& e) {
        s.version(e.version);
        s.version(e.versionOfName);
        s.text(e.name);
    });
    s.number(o.packages);
    s.version(o.versionOfTextures);
    s.version(o.versionOfTextureHead);
    s.number(o.textureHead);
    each(s, o.textures, [&](Texture& t) { texture(s, t); });
    content(s, o.content);
    if (o.version)
        list(s, o.objects, [&](Object& entry) { object(s, entry); });
}

/// From version 1 on it is a blob, before that just the bytes.
void data(auto& s, Blob& blob, Version version, std::size_t size)
{
    if (version)
        s.blob(blob);
    else
        s.bytes(blob.data, size);
}

void vertexBuffer(auto& s, VertexBuffer& b)
{
    s.number(b.tag);
    s.version(b.versionOfWrapper);
    s.version(b.version);
    s.number(b.stride);
    s.version(b.versionOfElements);
    each(s, b.elements, [&](VertexElement& e) {
        s.version(e.version);
        for (std::uint32_t* word : {&e.type, &e.unknown, &e.usage, &e.index})
            s.number(*word);
    });
    s.version(b.versionOfOffsets);
    each(s, b.offsets, [&](std::uint16_t& offset) { s.number(offset); });
    s.number(b.count);
    data(s, b.blob, b.versionOfWrapper, std::size_t{b.stride} * b.count);
}

void indexBuffer(auto& s, IndexBuffer& b)
{
    s.number(b.tag);
    s.version(b.version);
    s.number(b.count);
    s.number(b.format);
    data(s, b.blob, b.version, std::size_t{b.count} * (b.format ? 4 : 2));
}

template <typename S>
void streamedTexture(S& s, StreamedTexture& t, std::uint32_t level)
{
    s.version(t.versionOfWrapper);
    s.version(t.version);
    s.number(t.two);
    if (level == 0) {
        s.text(t.name);
        sampler(s, t.sampler);
        s.number(t.hash);
    }
    std::uint32_t isThere = t.levels ? 1 : 0;
    s.number(isThere);
    if (!isThere)
        return;
    if constexpr (S::kReads)
        t.levels = std::make_unique<TextureLevels>();
    for (std::uint32_t& word : t.levels->head)
        s.number(word);
    s.blob(t.levels->blob);
}

void packageLevel(auto& s, PackageLevel& p)
{
    s.version(p.versionOfWrapper);
    s.version(p.version);
    s.number(p.two);
    s.number(p.level);
    if (p.level == 0) {
        list(s, p.vertexBuffers, [&](VertexBuffer& b) { vertexBuffer(s, b); });
        list(s, p.indexBuffers, [&](IndexBuffer& b) { indexBuffer(s, b); });
        list(s, p.objects, [&](Object& entry) { object(s, entry); });
    }
    each(s, p.textures, [&](StreamedTexture& t) { streamedTexture(s, t, p.level); });
}

template <typename S>
void mark(S& s)
{
    std::array<std::byte, 4> bytes;
    std::ranges::copy(asBytes(kArchive), bytes.begin());
    s.bytes(std::span(bytes));
    if (!std::ranges::equal(bytes, asBytes(kArchive)))
        s.wrong("\"ARCH\" was expected");
}

void whole(auto& s, Scene& scene)
{
    mark(s);
    s.number(scene.order);
    s.number(scene.unknown);
    mark(s);
    s.number(scene.archiveVersion);
    s.number(scene.hasScene);
    sceneObject(s, scene.object);
    each(s, scene.packages, [&](Package& p) {
        s.version(p.version);
        s.version(p.versionOfHead);
        s.number(p.head);
        each(s, p.levels, [&](PackageLevel& level) { packageLevel(s, level); });
    });
}

} // namespace

Result<Scene> read(ByteSpan stream, std::size_t* end)
{
    Reader reader(stream);
    Scene scene;
    whole(reader, scene);
    if (!reader.good())
        return fail(ErrorCode::InvalidFormat, "the model's scene can't be read: {}", reader.problem());
    if (end)
        *end = reader.place();
    return scene;
}

ByteBuffer write(const Scene& scene)
{
    Writer writer;
    whole(writer, const_cast<Scene&>(scene)); // (a Writer only looks)
    return std::move(writer.out());
}

} // namespace viewer::games::blur::scene
