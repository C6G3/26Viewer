#pragma once

#include "ModelOnCard.hpp"

#include "viewer/core/Animation.hpp"
#include "viewer/core/Environment.hpp"
#include "viewer/core/Mesh.hpp"

#include <QMatrix4x4>
#include <QOpenGLBuffer>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLWidget>
#include <QPoint>
#include <QVector3D>

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

class QColor;

namespace viewer::app {

class BackgroundGraphics;

/// What the shader is told about each part. A value is only sent when it is another one than before: a track has ten thousand parts, and most
/// of them look like the one before.
class PartSettings {
public:
    enum Name { Color, Lit, Alpha, Specular, Shininess, Rim, Textured, AlphaTest, TexAlpha, Pane, Lightmapped, Surrounded, Mirror, Roughness, Metal, Lacquer, kCount };

    /// Looks up where they are in the shader, once it is linked.
    void find(QOpenGLShaderProgram& program);
    /// (The program is the current one.)
    void set(Name name, float value);
    void set(Name name, const QVector3D& value);

private:
    struct Setting {
        int place = -1;
        QVector3D value;
        bool isSent = false;
    };
    QOpenGLShaderProgram* m_program = nullptr;
    std::array<Setting, kCount> m_settings;
};

/// OpenGL canvas for a Mesh: orbit (left drag), pan (right/middle drag),
/// zoom (wheel), double-click to reset. Lit from the camera, so every side
/// you look at is readable; colours follow the palette (dark mode).
///
/// Draws one detail level (LOD) of the parts that are switched on, with
/// optional wireframe, a ground grid and a soft shadow on the ground. A
/// model's collision shapes are drawn see-through over it, outlined.
///
/// A model goes to the graphics card with the first picture. For a large one (a track) that takes seconds, so it goes there in the
/// background, and the picture comes after that: see work().
class ModelCanvas : public QOpenGLWidget, protected QOpenGLFunctions {
    Q_OBJECT
public:
    explicit ModelCanvas(QWidget* parent = nullptr);
    ~ModelCanvas() override;

    /// `outline` is that of the mesh; without it, it's worked out here. With `keepView`, the camera stays where it is: the same model, read again.
    void setMesh(std::shared_ptr<const Mesh> mesh, std::shared_ptr<const ModelOutline> outline = nullptr, bool keepView = false);
    void setLod(int lod);
    /// One flag per Mesh part.
    void setVisibleParts(std::vector<bool> visible);
    /// Parts drawn in the accent colour (selected in the parts list).
    void setHighlightedParts(std::vector<int> parts);
    void setShowSolid(bool on);
    void setShowWireframe(bool on);
    void setShowGrid(bool on);
    void setShowShadow(bool on);
    /// Colours parts by the game's effect (paint, glass, lights, chrome…) instead of plain grey.
    void setShowMaterials(bool on);
    /// Body colour for car paint (the game lets the player choose it).
    void setPaintColor(const QColor& color);
    /// Materials mirror what is around the model, and get their light from it.
    void setShowReflections(bool on);
    void setSurroundings(std::shared_ptr<const Environment> surroundings);
    void resetView();
    /// Turns the camera: yaw and pitch in degrees, `zoom` times closer than the
    /// whole-model view, looking at `target` (file coordinates) if given.
    void setCamera(float yaw, float pitch, float zoom, std::optional<QVector3D> target);

    /// Up to four bones moving a vertex (index into the bone matrices; -1: none).
    struct Influence {
        std::array<int, 4> bone{-1, -1, -1, -1};
        std::array<float, 4> weight{0, 0, 0, 0};
    };
    /// Per Mesh vertex (empty: nothing moves). Counts from the next bone matrices on.
    void setSkinning(std::vector<Influence> influences);
    /// Skinning matrices (Skeleton bones) the vertices are posed with; empty: at rest.
    void setBoneMatrices(std::vector<Matrix43> matrices);

    /// What there is still to do before the picture is as it should be. (Nothing is done for a canvas that can't be seen.)
    enum class Work {
        None,
        Model, ///< It is on its way to the graphics card: nothing is to be seen of it yet.
        Edges, ///< Only the lines of the wireframe are missing.
    };
    [[nodiscard]] Work work() const;

signals:
    void workChanged();

protected:
    void initializeGL() override;
    void paintGL() override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    enum class State {
        Nothing, ///< There is no model.
        Waiting, ///< It goes to the graphics card with the next picture…
        Coming,  ///< …or is on its way there in the background.
        There,
    };
    /// How a part is drawn as long as nobody chooses something else.
    struct PartLook;

    void bringInBackground();
    void take(ModelOnCard brought);
    /// Gives back what the graphics card holds of the model, and ends what is on its way there.
    void letGo();
    /// The wireframe's lines for the detail level shown: of all parts, or only of the helpers. False: they are still being made.
    bool haveEdges(bool ofAll);
    void bringEdgesInBackground();
    void uploadSurroundings();
    void buildGrid(const QVector3D& lo, const QVector3D& hi);
    [[nodiscard]] QMatrix4x4 viewMatrix() const;
    [[nodiscard]] bool partVisible(std::size_t part) const;
    [[nodiscard]] PartLook lookOf(std::size_t part, bool dark) const;
    /// Says what is where in a vertex of the current buffer.
    void describeVertices();
    /// Moves the vertices to the current bone matrices (from the rest data).
    void applyPose();
    void sayWorkChanged();

    std::shared_ptr<const Mesh> m_mesh;
    std::shared_ptr<const ModelOutline> m_outline;
    State m_state = State::Nothing;
    ModelOnCard m_onCard;
    std::shared_ptr<BackgroundGraphics> m_background;  ///< Made for the first large model.
    std::shared_ptr<std::atomic<bool>> m_stop;         ///< For what it does for this model.
    int m_lod = 0;
    std::vector<bool> m_visible;
    std::vector<bool> m_highlighted;
    std::vector<PartLook> m_looks;        ///< Per part; empty: to be worked out with the next picture.
    bool m_looksAreDark = false;          ///< The background that they are for.
    std::vector<float> m_rest;            ///< The vertices at rest, once there is a pose (that starts from them).
    std::vector<Influence> m_influences;
    std::vector<Matrix43> m_boneMatrices;
    bool m_poseDirty = false;
    bool m_solid = true;
    bool m_wireframe = false;
    bool m_grid = true;
    bool m_shadow = true;
    bool m_materials = true;
    QVector3D m_paint{0.55f, 0.07f, 0.06f};
    bool m_reflections = true;
    std::shared_ptr<const Environment> m_surroundings;
    bool m_surroundingsDirty = false;
    bool m_surroundingsReady = false; ///< On the GPU.
    GLuint m_aroundTexture = 0; ///< For rough surfaces.
    GLuint m_clearTexture = 0;  ///< For smooth ones.

    QOpenGLShaderProgram m_program;
    PartSettings m_settings;
    EdgesOnCard m_edges;
    int m_edgeLod = -1; ///< The detail level that they are for, or are being made for; -1: none.
    bool m_edgesOfAll = false;
    bool m_edgesComing = false;
    int m_edgesAsked = 0; ///< Counts: only what was asked for last is taken.
    QOpenGLBuffer m_gridLines{QOpenGLBuffer::VertexBuffer};
    std::vector<float> m_gridData; ///< Minor lines first, then major.
    bool m_gridDirty = false;
    int m_gridMinorPoints = 0;
    int m_gridMajorPoints = 0;
    bool m_glReady = false;

    // Camera (orbit around m_target)
    QVector3D m_center;
    float m_radius = 1.0f;
    float m_ground = 0.0f; ///< Lowest point (y): where the grid and shadow lie.
    QVector3D m_target;
    float m_distance = 3.0f;
    float m_yaw = -35.0f;
    float m_pitch = 20.0f;
    bool m_mirror = false; ///< Left-handed (Direct3D) model: flip x so it isn't shown mirrored.
    QPoint m_lastMouse;
};

} // namespace viewer::app
