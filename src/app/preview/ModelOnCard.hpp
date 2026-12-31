#pragma once

#include "viewer/core/Mesh.hpp"

#include <QOpenGLFunctions>
#include <QVector3D>

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace viewer::app {

/// What the 3D view has to know of a model before it can draw it. A track has millions of vertices, so whoever reads the model in the background
/// works this out there, too.
struct ModelOutline {
    std::vector<bool> isHelper; ///< Per part: Mesh::isHelper.
    std::vector<int> colour;    ///< Per part: the texture it's coloured with (Mesh::textures), or -1.
    std::vector<int> light;     ///< Per part: its baked lighting (Mesh::textures, read with uvs2), or -1.
    QVector3D low, high;        ///< The box around it. (Shadow hulls and collision don't count.)
    /// Around a part at rest, to tell where it can't be seen.
    struct Ball {
        QVector3D middle;
        float radius = 0;
    };
    std::vector<Ball> balls;    ///< Per part.
    std::vector<float> normals; ///< x, y, z per vertex; empty when the file has a good one for each.

    /// The model goes to the graphics card in pieces: some of its parts, with their vertices. A whole track in one would be 700 MB. The driver
    /// needs half a second to make room for that, and again to free it, and until then nothing else can be drawn.
    struct Piece {
        std::size_t firstVertex = 0;
        std::size_t vertexCount = 0;
        std::size_t firstPart = 0;
        std::size_t partCount = 0;
    };
    struct Place {
        std::size_t piece = 0;
        std::vector<Mesh::Range> lods; ///< As in Mesh::Part, but among the indices of the piece. Those count from its first vertex.
    };
    std::vector<Piece> pieces;
    std::vector<Place> places; ///< Per part.

    [[nodiscard]] static std::shared_ptr<const ModelOutline> of(const Mesh& mesh);
};

/// Per vertex on the graphics card: position, normal, uv, lightmap uv, alpha, openness.
inline constexpr int kVertexFloats = 12;
/// `count` vertices of a model, from `first` on, as they are handed over.
void fillVertices(const Mesh& mesh, const ModelOutline& outline, std::size_t first, std::size_t count, float* out);

/// Asked between the steps of a longer job, none of which takes long: it may make the job wait, and says whether it is still wanted.
using GoOn = std::function<bool()>;

/// A model on the graphics card. `gl` is what the current context can do.
struct ModelOnCard {
    std::vector<GLuint> vertices;  ///< Per piece…
    std::vector<GLuint> triangles; ///< …and what they make: three indices each.
    std::vector<GLuint> textures;  ///< One per Mesh texture; 0 when no part shows it or it can't be read.
    std::vector<bool> seeThrough;  ///< Per texture: it has see-through pixels.

    /// Hands it over. When it isn't wanted any more that ends early, with what is there by then.
    [[nodiscard]] static ModelOnCard bring(QOpenGLFunctions& gl, const Mesh& mesh, const ModelOutline& outline, const GoOn& goOn);
    /// Gives it back (all of it, whatever `goOn` says).
    void free(QOpenGLFunctions& gl, const GoOn& goOn);
    /// Whether that takes so long that a window would stand still meanwhile.
    [[nodiscard]] static bool isLarge(const Mesh& mesh);
};

/// The lines of its wireframe at one level of detail, each edge once.
struct EdgesOnCard {
    struct Run {
        int first = 0;
        int count = 0;
    };
    std::vector<GLuint> lines; ///< Per piece: two indices each.
    std::vector<Run> runs;     ///< Per part, among the indices of its piece.

    /// Of all parts, or only of the helpers (collision is always outlined). `goOn` as above.
    [[nodiscard]] static EdgesOnCard bring(QOpenGLFunctions& gl, const Mesh& mesh, const ModelOutline& outline, int lod, bool ofAll, const GoOn& goOn);
    void free(QOpenGLFunctions& gl, const GoOn& goOn);
};

} // namespace viewer::app
