#include "ModelOnCard.hpp"

#include <QOpenGLContext>
#include <QString>

#include <algorithm>
#include <limits>

namespace viewer::app {

namespace {

constexpr std::size_t kPiece = std::size_t{1} << 18;  ///< Vertices: 12 MB. A driver takes a hundredth of a second for that.
constexpr std::size_t kLarge = std::size_t{32} << 20; ///< Bytes: about a tenth of a second.

QVector3D at(const std::vector<float>& values, std::size_t v)
{
    return {values[3 * v], values[3 * v + 1], values[3 * v + 2]};
}

struct Box {
    static constexpr float kFar = std::numeric_limits<float>::max();
    QVector3D low{kFar, kFar, kFar}, high{-kFar, -kFar, -kFar};

    [[nodiscard]] bool isEmpty() const { return low.x() > high.x(); }
    void include(const QVector3D& p)
    {
        low = {std::min(low.x(), p.x()), std::min(low.y(), p.y()), std::min(low.z(), p.z())};
        high = {std::max(high.x(), p.x()), std::max(high.y(), p.y()), std::max(high.z(), p.z())};
    }
};

/// The file's own normals win where it has them (they include the artists' smoothing). Smooth ones for the rest, area weighted: Blur splits
/// vertices at hard edges, so this matches the game closely. Lower detail levels reuse some of the same vertices with coarser triangles, so a
/// vertex takes its normal from the most detailed level that uses it.
std::vector<float> normalsOf(const Mesh& mesh)
{
    const std::size_t count = mesh.vertexCount();
    const bool hasAny = mesh.normals.size() == mesh.positions.size();
    std::vector<bool> isKnown(count, false);
    bool isComplete = hasAny;
    if (hasAny)
        for (std::size_t v = 0; v < count; ++v) {
            isKnown[v] = at(mesh.normals, v).lengthSquared() > 0.25f;
            isComplete = isComplete && isKnown[v];
        }
    if (isComplete)
        return {};
    std::vector<QVector3D> detailed(count), coarse(count);
    for (const Mesh::Part& part : mesh.parts)
        for (std::size_t level = 0; level < part.lods.size(); ++level) {
            auto& normals = level == 0 ? detailed : coarse;
            const Mesh::Range& r = part.lods[level];
            for (std::uint32_t t = r.firstIndex; t + 2 < r.firstIndex + r.indexCount; t += 3) {
                const auto a = mesh.indices[t], b = mesh.indices[t + 1], c = mesh.indices[t + 2];
                if (isKnown[a] && isKnown[b] && isKnown[c])
                    continue;
                const QVector3D corner = at(mesh.positions, a);
                const QVector3D n = QVector3D::crossProduct(at(mesh.positions, b) - corner, at(mesh.positions, c) - corner);
                normals[a] += n;
                normals[b] += n;
                normals[c] += n;
            }
        }
    std::vector<float> out(3 * count);
    for (std::size_t v = 0; v < count; ++v) {
        const QVector3D n = (isKnown[v] ? at(mesh.normals, v) : detailed[v].isNull() ? coarse[v] : detailed[v]).normalized();
        for (int axis = 0; axis < 3; ++axis)
            out[3 * v + static_cast<std::size_t>(axis)] = n[axis];
    }
    return out;
}

/// Parts that follow each other share a piece as long as their vertices lie close together, which they do in every file so far. Where they
/// don't, there would be the same vertices in many pieces: such a model stays in one.
void cutUp(const Mesh& mesh, ModelOutline& outline)
{
    const std::size_t parts = mesh.parts.size(), all = mesh.vertexCount();
    struct Span {
        std::size_t from = std::numeric_limits<std::size_t>::max();
        std::size_t to = 0; ///< One after the last.
        [[nodiscard]] std::size_t size() const { return to > from ? to - from : 0; }
        void include(const Span& other)
        {
            from = std::min(from, other.from);
            to = std::max(to, other.to);
        }
    };
    Span now;
    std::size_t firstPart = 0, sum = 0;
    const auto close = [&](std::size_t endPart) {
        if (endPart > firstPart)
            outline.pieces.push_back({now.size() ? now.from : 0, now.size(), firstPart, endPart - firstPart});
        sum += now.size();
        firstPart = endPart;
    };
    for (std::size_t p = 0; p < parts; ++p) {
        Span own;
        for (const Mesh::Range& r : mesh.parts[p].lods)
            for (std::uint32_t i = r.firstIndex; i < r.firstIndex + r.indexCount; ++i)
                own.include({mesh.indices[i], std::size_t{mesh.indices[i]} + 1});
        Span both = now;
        both.include(own);
        if (now.size() && own.size() && both.size() > kPiece) {
            close(p);
            both = own;
        }
        now = both;
    }
    close(parts);
    if (sum > all + all / 4)
        outline.pieces = {{0, all, 0, parts}};

    // Its indices level by level: what is drawn together lies together.
    outline.places.resize(parts);
    const std::size_t levels = mesh.lodCount();
    for (std::size_t i = 0; i < outline.pieces.size(); ++i) {
        const ModelOutline::Piece& piece = outline.pieces[i];
        std::uint32_t next = 0;
        for (std::size_t level = 0; level < levels; ++level)
            for (std::size_t p = piece.firstPart; p < piece.firstPart + piece.partCount; ++p) {
                outline.places[p].piece = i;
                if (level >= mesh.parts[p].lods.size())
                    continue;
                outline.places[p].lods.push_back({next, mesh.parts[p].lods[level].indexCount});
                next += mesh.parts[p].lods[level].indexCount;
            }
    }
}

GLuint makeBuffer(QOpenGLFunctions& gl, GLenum kind, std::size_t bytes, const void* data)
{
    GLuint buffer = 0;
    gl.glGenBuffers(1, &buffer);
    gl.glBindBuffer(kind, buffer);
    gl.glBufferData(kind, static_cast<qopengl_GLsizeiptr>(bytes), data, GL_STATIC_DRAW);
    gl.glBindBuffer(kind, 0);
    return buffer;
}

void freeBuffers(QOpenGLFunctions& gl, std::vector<GLuint>& buffers, const GoOn& goOn)
{
    for (const GLuint buffer : buffers) {
        static_cast<void>(goOn());
        gl.glDeleteBuffers(1, &buffer); // (0 is none)
    }
    buffers.clear();
}

/// Whether anybody could look through a picture.
bool isSeeThrough(const Image& image)
{
    for (std::size_t i = 3; i < image.rgba.size(); i += 4)
        if (image.rgba[i] < 250)
            return true;
    return false;
}

/// The same for stored pixels: judged on a small level (decoding it is cheap).
bool isSeeThrough(const image::Surfaces& s)
{
    std::size_t offset = 0;
    std::uint32_t w = s.width, h = s.height;
    for (std::uint32_t level = 0; level < s.mipCount; ++level) {
        const std::size_t size = image::surfaceSize(s.format, w, h);
        if (offset + size > s.data.size())
            return false;
        if (level + 1 == s.mipCount || std::max(w, h) <= 32) {
            const auto small = image::decodeSurface(ByteSpan(s.data).subspan(offset, size), s.format, w, h);
            return small && isSeeThrough(*small);
        }
        offset += size;
        w = std::max(1u, w / 2);
        h = std::max(1u, h / 2);
    }
    return false;
}

void setSampling(QOpenGLFunctions& gl)
{
    gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT); // tyre treads and the like tile
    gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
}

GLuint bringImage(QOpenGLFunctions& gl, const Image& image)
{
    if (image.width == 0 || image.height == 0 || image.rgba.size() < std::size_t{image.width} * image.height * 4)
        return 0;
    GLuint texture = 0;
    gl.glGenTextures(1, &texture);
    gl.glBindTexture(GL_TEXTURE_2D, texture);
    // Rows top first, as the game's texture coordinates expect (v down).
    gl.glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, static_cast<GLsizei>(image.width), static_cast<GLsizei>(image.height), 0, GL_RGBA, GL_UNSIGNED_BYTE,
                    image.rgba.data());
    gl.glGenerateMipmap(GL_TEXTURE_2D);
    setSampling(gl);
    return texture;
}

/// Stored DXT or BC7 pixels, every level as it is. 0 for another format, or when the driver doesn't take it.
GLuint bringStored(QOpenGLFunctions& gl, const image::Surfaces& s)
{
    // GL_COMPRESSED_RGBA_S3TC_DXT1/3/5_EXT, GL_COMPRESSED_RGBA_BPTC_UNORM
    GLenum format = 0;
    QByteArray extension = QByteArrayLiteral("GL_EXT_texture_compression_s3tc");
    switch (s.format) {
    case image::PixelFormat::BC1: format = 0x83F1; break;
    case image::PixelFormat::BC2: format = 0x83F2; break;
    case image::PixelFormat::BC3: format = 0x83F3; break;
    case image::PixelFormat::BC7:
        format = 0x8E8C;
        extension = QByteArrayLiteral("GL_ARB_texture_compression_bptc");
        break;
    default: return 0;
    }
    if (!QOpenGLContext::currentContext()->hasExtension(extension))
        return 0;
    GLuint texture = 0;
    gl.glGenTextures(1, &texture);
    gl.glBindTexture(GL_TEXTURE_2D, texture);
    std::size_t offset = 0;
    std::uint32_t w = s.width, h = s.height;
    GLint levels = 0;
    for (std::uint32_t level = 0; level < s.mipCount; ++level) {
        const std::size_t size = image::surfaceSize(s.format, w, h);
        if (offset + size > s.data.size())
            break;
        gl.glCompressedTexImage2D(GL_TEXTURE_2D, static_cast<GLint>(level), format, static_cast<GLsizei>(w), static_cast<GLsizei>(h), 0,
                                  static_cast<GLsizei>(size), s.data.data() + offset);
        ++levels;
        offset += size;
        w = std::max(1u, w / 2);
        h = std::max(1u, h / 2);
    }
    if (levels == 0) {
        gl.glDeleteTextures(1, &texture);
        return 0;
    }
    constexpr GLenum kMaxLevel = 0x813D; // GL_TEXTURE_MAX_LEVEL: the stored chain may stop short of 1x1
    gl.glTexParameteri(GL_TEXTURE_2D, kMaxLevel, levels - 1);
    setSampling(gl);
    return texture;
}

} // namespace

std::shared_ptr<const ModelOutline> ModelOutline::of(const Mesh& mesh)
{
    auto out = std::make_shared<ModelOutline>();
    const std::size_t parts = mesh.parts.size();
    out->isHelper.resize(parts);
    out->colour.resize(parts);
    out->light.assign(parts, -1);
    for (std::size_t p = 0; p < parts; ++p) {
        const Mesh::Part& part = mesh.parts[p];
        out->isHelper[p] = mesh.isHelper(part);
        out->colour[p] = mesh::colourTexture(part);
        if (mesh.uvs2.size() == 2 * mesh.vertexCount())
            for (const Mesh::TextureSlot& slot : part.textures)
                if (slot.texture >= 0 && QString::fromStdString(slot.name).contains(QLatin1String("lightmap"), Qt::CaseInsensitive))
                    out->light[p] = slot.texture;
    }

    Box model, everything;
    out->balls.resize(parts);
    for (std::size_t p = 0; p < parts; ++p) {
        Box own;
        for (const Mesh::Range& r : mesh.parts[p].lods)
            for (std::uint32_t i = r.firstIndex; i < r.firstIndex + r.indexCount; ++i)
                own.include(at(mesh.positions, mesh.indices[i]));
        if (own.isEmpty())
            continue;
        out->balls[p] = {(own.low + own.high) * 0.5f, (own.high - own.low).length() * 0.5f};
        for (Box* around : {&everything, out->isHelper[p] ? &everything : &model}) {
            around->include(own.low);
            around->include(own.high);
        }
    }
    if (const Box& box = model.isEmpty() ? everything : model; !box.isEmpty()) { // (it may be nothing but helpers)
        out->low = box.low;
        out->high = box.high;
    }
    if (!mesh.indices.empty()) {
        out->normals = normalsOf(mesh);
        cutUp(mesh, *out);
    }
    return out;
}

void fillVertices(const Mesh& mesh, const ModelOutline& outline, std::size_t first, std::size_t count, float* out)
{
    const std::size_t all = mesh.vertexCount();
    const bool uvs = mesh.uvs.size() == 2 * all;
    const bool uvs2 = mesh.uvs2.size() == 2 * all;
    const bool alphas = mesh.colors.size() == 4 * all;
    const bool openness = mesh.openness.size() == all;
    const bool areWorkedOut = !outline.normals.empty();
    for (std::size_t v = first; v < first + count; ++v, out += kVertexFloats) {
        const QVector3D n = areWorkedOut ? at(outline.normals, v) : at(mesh.normals, v).normalized();
        for (std::size_t axis = 0; axis < 3; ++axis) {
            out[axis] = mesh.positions[3 * v + axis];
            out[3 + axis] = n[static_cast<int>(axis)];
        }
        for (std::size_t axis = 0; axis < 2; ++axis) {
            out[6 + axis] = uvs ? mesh.uvs[2 * v + axis] : 0.0f;
            out[8 + axis] = uvs2 ? mesh.uvs2[2 * v + axis] : 0.0f;
        }
        out[10] = alphas ? static_cast<float>(mesh.colors[4 * v + 3]) / 255.0f : 1.0f;
        out[11] = openness ? static_cast<float>(mesh.openness[v]) / 255.0f : 1.0f;
    }
}

ModelOnCard ModelOnCard::bring(QOpenGLFunctions& gl, const Mesh& mesh, const ModelOutline& outline, const GoOn& goOn)
{
    ModelOnCard out;
    out.textures.assign(mesh.textures.size(), 0);
    out.seeThrough.assign(mesh.textures.size(), false);
    // Bump, dirt and shine maps aren't drawn: only what colours or lights a part.
    std::vector<bool> isDrawn(mesh.textures.size(), false);
    for (const auto* use : {&outline.colour, &outline.light})
        for (const int t : *use)
            if (t >= 0 && static_cast<std::size_t>(t) < isDrawn.size())
                isDrawn[static_cast<std::size_t>(t)] = true;
    for (std::size_t t = 0; t < mesh.textures.size(); ++t) {
        if (!isDrawn[t])
            continue;
        if (!goOn())
            return out;
        const Mesh::Texture& texture = mesh.textures[t];
        if (texture.image.width == 0 && !texture.stored.data.empty()) {
            out.textures[t] = bringStored(gl, texture.stored);
            if (out.textures[t]) {
                out.seeThrough[t] = isSeeThrough(texture.stored);
            } else if (const auto picture = mesh::textureImage(texture)) { // the driver doesn't take it as it is
                out.textures[t] = bringImage(gl, *picture);
                out.seeThrough[t] = isSeeThrough(*picture);
            }
        } else {
            out.textures[t] = bringImage(gl, texture.image);
            out.seeThrough[t] = isSeeThrough(texture.image);
        }
    }
    gl.glBindTexture(GL_TEXTURE_2D, 0);

    std::vector<float> corners;
    std::vector<std::uint32_t> indices;
    for (const ModelOutline::Piece& piece : outline.pieces) {
        if (!goOn())
            return out;
        corners.resize(piece.vertexCount * kVertexFloats);
        fillVertices(mesh, outline, piece.firstVertex, piece.vertexCount, corners.data());
        if (!goOn()) // (that took a moment)
            return out;
        out.vertices.push_back(makeBuffer(gl, GL_ARRAY_BUFFER, corners.size() * sizeof(float), corners.data()));

        indices.clear();
        for (std::size_t level = 0, more = 1; more; ++level) { // (in the order of ModelOutline::places)
            more = 0;
            for (std::size_t p = piece.firstPart; p < piece.firstPart + piece.partCount; ++p) {
                if (level >= mesh.parts[p].lods.size())
                    continue;
                more = 1;
                const Mesh::Range& r = mesh.parts[p].lods[level];
                for (std::uint32_t i = r.firstIndex; i < r.firstIndex + r.indexCount; ++i)
                    indices.push_back(mesh.indices[i] - static_cast<std::uint32_t>(piece.firstVertex));
            }
        }
        if (!goOn())
            return out;
        out.triangles.push_back(makeBuffer(gl, GL_ELEMENT_ARRAY_BUFFER, indices.size() * sizeof(std::uint32_t), indices.data()));
    }
    return out;
}

void ModelOnCard::free(QOpenGLFunctions& gl, const GoOn& goOn)
{
    freeBuffers(gl, vertices, goOn);
    freeBuffers(gl, triangles, goOn);
    for (const GLuint texture : textures) {
        if (!texture)
            continue;
        static_cast<void>(goOn());
        gl.glDeleteTextures(1, &texture);
    }
    *this = {};
}

bool ModelOnCard::isLarge(const Mesh& mesh)
{
    std::size_t bytes = mesh.vertexCount() * kVertexFloats * sizeof(float) + mesh.indices.size() * sizeof(std::uint32_t);
    for (const Mesh::Texture& texture : mesh.textures)
        bytes += texture.image.rgba.size() + texture.stored.data.size();
    return bytes > kLarge;
}

EdgesOnCard EdgesOnCard::bring(QOpenGLFunctions& gl, const Mesh& mesh, const ModelOutline& outline, int lod, bool ofAll, const GoOn& goOn)
{
    EdgesOnCard out;
    out.runs.assign(mesh.parts.size(), {});
    std::vector<std::uint64_t> edges; // both ends in one number: quick to sort
    std::vector<std::uint32_t> lines;
    for (const ModelOutline::Piece& piece : outline.pieces) {
        lines.clear();
        for (std::size_t p = piece.firstPart; p < piece.firstPart + piece.partCount; ++p) {
            const auto& lods = mesh.parts[p].lods;
            if (static_cast<std::size_t>(lod) >= lods.size() || !(ofAll || outline.isHelper[p]))
                continue;
            const Mesh::Range& r = lods[static_cast<std::size_t>(lod)];
            edges.clear();
            for (std::uint32_t i = r.firstIndex; i + 2 < r.firstIndex + r.indexCount; i += 3)
                for (std::uint32_t e = 0; e < 3; ++e) {
                    const std::uint64_t a = mesh.indices[i + e] - piece.firstVertex, b = mesh.indices[i + (e + 1) % 3] - piece.firstVertex;
                    edges.push_back(std::min(a, b) << 32 | std::max(a, b));
                }
            std::ranges::sort(edges);
            edges.erase(std::ranges::unique(edges).begin(), edges.end());
            out.runs[p] = {static_cast<int>(lines.size()), static_cast<int>(2 * edges.size())};
            for (const std::uint64_t edge : edges) {
                lines.push_back(static_cast<std::uint32_t>(edge >> 32));
                lines.push_back(static_cast<std::uint32_t>(edge));
            }
        }
        if (!goOn())
            return out;
        out.lines.push_back(lines.empty() ? 0 : makeBuffer(gl, GL_ELEMENT_ARRAY_BUFFER, lines.size() * sizeof(std::uint32_t), lines.data()));
    }
    return out;
}

void EdgesOnCard::free(QOpenGLFunctions& gl, const GoOn& goOn)
{
    freeBuffers(gl, lines, goOn);
    *this = {};
}

} // namespace viewer::app
