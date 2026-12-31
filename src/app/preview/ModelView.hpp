#pragma once

#include "../Reflections.hpp"
#include "ModelCanvas.hpp"

#include "viewer/core/Animation.hpp"
#include "viewer/core/Mesh.hpp"

#include <QElapsedTimer>
#include <QVector3D>
#include <QWidget>

#include <memory>
#include <optional>
#include <vector>

class QCheckBox;
class QComboBox;
class QToolButton;
class QLabel;
class QSplitter;
class QTimer;
class QTreeWidget;
class QTreeWidgetItem;

namespace viewer::app {

class BusyOverlay;
class SeekSlider;
class TextureFileList;

/// Model preview: a parts tree (tick parts on/off) beside the 3D canvas,
/// display options (solid, wireframe, grid, shadow, level of detail) on top,
/// and the texture packs the model uses in the bottom right corner.
class ModelView : public QWidget {
    Q_OBJECT
public:
    explicit ModelView(QWidget* parent = nullptr);
    /// `outline` is that of the mesh: whoever reads the model in the background works it out there. With `keepView`, camera, detail level and
    /// hidden parts stay as they are: the same model, read again.
    void setMesh(std::shared_ptr<const Mesh> mesh, std::shared_ptr<const ModelOutline> outline = nullptr, bool keepView = false);
    void clear();
    /// The model is on its way to the graphics card: nothing is to be seen of it yet.
    [[nodiscard]] bool isPreparing() const { return m_canvas->work() == ModelCanvas::Work::Model; }
    /// What models mirror: the last choice. Whoever reads a model in the background loads it, too, so that the view has it at once.
    [[nodiscard]] static Reflections chosenReflections();
    /// The skeleton the model is posed with (null: none; the animation bar hides).
    void setSkeleton(std::shared_ptr<const Skeleton> skeleton, const QString& source);
    /// The animation to play (null: rest pose). Doesn't start playing.
    void setAnimation(std::shared_ptr<const Animation> animation, const QString& source);
    [[nodiscard]] const std::shared_ptr<const Skeleton>& skeleton() const noexcept { return m_skeleton; }
    /// Moves the animation to `frame` (paused).
    void showAnimationFrame(float frame) { showFrame(frame); }
    void setCamera(float yaw, float pitch, float zoom, std::optional<QVector3D> target);

signals:
    void preparingChanged();
    /// "Animation…": choose an animation for the skeleton.
    void animationRequested();
    /// Another file of the game should be opened: a texture pack of the model, by its path.
    void fileRequested(const QString& path);

private:
    void buildTree();
    void updateCounts();
    /// Parts at or under `item` in the tree.
    void collectParts(QTreeWidgetItem* item, std::vector<int>& out) const;
    void applyVisibility();
    void showPartsMenu(const QPoint& pos);
    void setAllParts(bool on, bool includeHelpers);
    /// Ticks or unticks every collision shape of the model (the "Collision" box).
    void setCollisionShown(bool on);
    void updatePaintButton();
    /// Which of the display options mean something for this model. (The others stay where they are, but can't be used.)
    void updateOptions();
    /// What the model mirrors (Reflections.hpp).
    void showSurroundings(const Reflections& which);
    void buildInfluences();
    void updateAnimationBar();
    void showAnimationName(const QString& name);
    /// Poses the model at `frame` and moves the timeline there.
    void showFrame(float frame);
    void play(int direction);
    void step(int frames);

    std::shared_ptr<const Mesh> m_mesh;
    std::shared_ptr<const ModelOutline> m_outline;
    ModelCanvas* m_canvas;
    BusyOverlay* m_busy = nullptr; ///< Over the canvas, while the lines of a large model are worked out.
    QSplitter* m_splitter;
    QTreeWidget* m_parts;
    QLabel* m_info;
    QCheckBox* m_solid;
    QCheckBox* m_wireframe;
    QCheckBox* m_grid;
    QCheckBox* m_shadow;
    QCheckBox* m_collision;
    QCheckBox* m_materials;
    QToolButton* m_paint;
    QCheckBox* m_reflections;
    QToolButton* m_surroundings;
    bool m_hasSurroundings = false; ///< The canvas has them: with the first model.
    QComboBox* m_lod;
    TextureFileList* m_textureFiles;
    std::vector<QTreeWidgetItem*> m_partItems; ///< Per Mesh part.
    bool m_updatingTree = false;

    // Animation
    std::shared_ptr<const Skeleton> m_skeleton;
    std::shared_ptr<const Animation> m_animation;
    QWidget* m_animationBar;
    QLabel* m_skeletonLabel;
    QToolButton* m_chooseAnimation;
    QToolButton* m_stepBack;
    QToolButton* m_playBack;
    QToolButton* m_pause;
    QToolButton* m_playForward;
    QToolButton* m_stepForward;
    QComboBox* m_speed;
    SeekSlider* m_timeline;
    QLabel* m_frameLabel;
    QTimer* m_timer;
    QElapsedTimer m_clock;
    float m_frame = 0;
    int m_direction = 0; ///< 1 playing forwards, -1 backwards, 0 paused.
};

} // namespace viewer::app
