#include "ModelView.hpp"

#include "../BusyOverlay.hpp"
#include "../Icons.hpp"
#include "../QtConvert.hpp"
#include "../Reflections.hpp"
#include "../SeekSlider.hpp"
#include "../Steady.hpp"
#include "TextureFileList.hpp"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QPixmap>
#include <QSettings>
#include <QSplitter>
#include <QTimer>
#include <QToolButton>
#include <QTransform>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <utility>

namespace viewer::app {

namespace {

/// In the settings: what a model mirrors when it isn't the street.
constexpr const char* kReflectionsKey = "preview/model/surroundings";

} // namespace

ModelView::ModelView(QWidget* parent)
    : QWidget(parent), m_canvas(new ModelCanvas(this)), m_splitter(new QSplitter(this)),
      m_parts(new QTreeWidget(this)), m_info(new QLabel(this)), m_solid(new QCheckBox(tr("Solid"), this)),
      m_wireframe(new QCheckBox(tr("Wireframe"), this)), m_grid(new QCheckBox(tr("Grid"), this)),
      m_shadow(new QCheckBox(tr("Shadow"), this)), m_collision(new QCheckBox(tr("Collision"), this)),
      m_materials(new QCheckBox(tr("Materials"), this)),
      m_paint(new QToolButton(this)), m_reflections(new QCheckBox(tr("Reflections"), this)),
      m_surroundings(new QToolButton(this)), m_lod(new QComboBox(this)), m_textureFiles(new TextureFileList(this)),
      m_animationBar(new QWidget(this)), m_skeletonLabel(new QLabel(this)), m_chooseAnimation(new QToolButton(this)),
      m_stepBack(new QToolButton(this)), m_playBack(new QToolButton(this)), m_pause(new QToolButton(this)),
      m_playForward(new QToolButton(this)), m_stepForward(new QToolButton(this)), m_speed(new QComboBox(this)),
      m_timeline(new SeekSlider(this)), m_frameLabel(new QLabel(this)), m_timer(new QTimer(this))
{
    m_info->setTextInteractionFlags(Qt::TextSelectableByMouse);

    // Display options (remembered between files and runs).
    QSettings settings;
    const auto option = [&](QCheckBox* box, const char* key, bool fallback, const QString& tip,
                            void (ModelCanvas::*apply)(bool)) {
        box->setChecked(settings.value(QStringLiteral("preview/model/%1").arg(QLatin1String(key)), fallback).toBool());
        box->setToolTip(tip);
        (m_canvas->*apply)(box->isChecked());
        connect(box, &QCheckBox::toggled, this, [this, key, apply](bool on) {
            QSettings().setValue(QStringLiteral("preview/model/%1").arg(QLatin1String(key)), on);
            (m_canvas->*apply)(on);
        });
    };
    option(m_solid, "solid", true, tr("Draw the faces"), &ModelCanvas::setShowSolid);
    option(m_wireframe, "wireframe", false, tr("Draw the triangle edges"), &ModelCanvas::setShowWireframe);
    option(m_grid, "grid", true, tr("Ground grid (lines every 1, 10, 100… units; every 5th stronger)"),
           &ModelCanvas::setShowGrid);
    option(m_shadow, "shadow", true, tr("Soft shadow on the ground"), &ModelCanvas::setShowShadow);
    option(m_materials, "materials", true,
           tr("Show the game's materials: pictures, car paint, glass, lights, chrome…"), &ModelCanvas::setShowMaterials);
    option(m_reflections, "reflections", true, tr("Paint, glass and chrome mirror what is around the model"),
           &ModelCanvas::setShowReflections);

    // Car paint colour: the game lets the player choose it, so it's ours to pick too.
    m_canvas->setPaintColor(settings.value("preview/model/paint", QColor(140, 18, 16)).value<QColor>());
    m_paint->setAutoRaise(true);
    m_paint->setToolTip(tr("Car paint colour"));
    updatePaintButton();
    connect(m_paint, &QToolButton::clicked, this, [this] {
        QSettings store;
        const QColor current = store.value("preview/model/paint", QColor(140, 18, 16)).value<QColor>();
        const QColor chosen = QColorDialog::getColor(current, this, tr("Car Paint Colour"));
        if (!chosen.isValid())
            return;
        store.setValue("preview/model/paint", chosen);
        m_canvas->setPaintColor(chosen);
        updatePaintButton();
    });
    // Collision shapes are parts of the model, so this box ticks them in the parts list.
    m_collision->setChecked(settings.value("preview/model/collision", false).toBool());
    m_collision->setToolTip(tr("Show the shapes the game's physics uses (drawn see-through over the model)"));
    connect(m_collision, &QCheckBox::toggled, this, [this](bool on) {
        QSettings().setValue("preview/model/collision", on);
        setCollisionShown(on);
    });
    m_surroundings->setAutoRaise(true);
    m_surroundings->setIcon(icons::forCategory(FileCategory::Texture));
    m_surroundings->setToolTip(tr("What the model mirrors"));
    connect(m_surroundings, &QToolButton::clicked, this, [this] {
        if (const auto chosen = chooseReflections(m_surroundings, chosenReflections())) {
            QSettings().setValue(kReflectionsKey, *chosen);
            showSurroundings(*chosen);
        }
    });
    for (QCheckBox* box : {m_materials, m_reflections})
        connect(box, &QCheckBox::toggled, this, &ModelView::updateOptions);
    updateOptions();

    m_lod->setToolTip(tr("Level of detail: what the game draws close up (LOD 0) or far away"));
    connect(m_lod, &QComboBox::currentIndexChanged, this, [this](int lod) {
        m_canvas->setLod(std::max(0, lod));
        updateCounts();
    });

    auto* reset = new QToolButton(this);
    reset->setIcon(icons::theme(QIcon::ThemeIcon::ZoomFitBest, QStyle::SP_TitleBarMaxButton));
    reset->setToolTip(tr("Reset view (double-click the model)"));
    reset->setAutoRaise(true);
    connect(reset, &QToolButton::clicked, m_canvas, &ModelCanvas::resetView);

    // Parts list: tick to show/hide; select to highlight in the view.
    m_parts->setHeaderLabels({tr("Part"), tr("Triangles")});
    m_parts->setUniformRowHeights(true);
    m_parts->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_parts->setContextMenuPolicy(Qt::CustomContextMenu);
    m_parts->header()->setStretchLastSection(false);
    m_parts->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_parts->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    connect(m_parts, &QTreeWidget::itemChanged, this, [this] {
        if (m_updatingTree)
            return;
        applyVisibility();
        // Keep the Collision box in step with ticks made in the list.
        if (!m_collision->isEnabled())
            return;
        bool anyShown = false;
        for (std::size_t i = 0; i < m_partItems.size(); ++i)
            if (m_partItems[i] && m_mesh->parts[i].collision && m_outline->isHelper[i]
                && m_partItems[i]->checkState(0) == Qt::Checked)
                anyShown = true;
        const QSignalBlocker block(m_collision);
        m_collision->setChecked(anyShown);
    });
    connect(m_parts, &QTreeWidget::itemSelectionChanged, this, [this] {
        std::vector<int> selected;
        for (QTreeWidgetItem* item : m_parts->selectedItems())
            collectParts(item, selected);
        m_canvas->setHighlightedParts(std::move(selected));
    });
    connect(m_parts, &QTreeWidget::customContextMenuRequested, this, &ModelView::showPartsMenu);

    // Display options: a column in the top right corner of the 3D view, under the
    // LOD picker. No background, so the model stays visible behind it.
    auto* options = new QWidget(this);
    auto* optionsColumn = new QVBoxLayout(options);
    optionsColumn->setContentsMargins(8, 6, 8, 6);
    optionsColumn->setSpacing(2);
    for (QCheckBox* box : {m_solid, m_wireframe, m_grid, m_shadow, m_collision})
        optionsColumn->addWidget(box);
    auto* materialsRow = new QHBoxLayout;
    materialsRow->setSpacing(2);
    materialsRow->addWidget(m_materials);
    materialsRow->addWidget(m_paint);
    materialsRow->addStretch(1);
    optionsColumn->addLayout(materialsRow);
    auto* reflectionsRow = new QHBoxLayout;
    reflectionsRow->setSpacing(2);
    reflectionsRow->addWidget(m_reflections);
    reflectionsRow->addWidget(m_surroundings);
    reflectionsRow->addStretch(1);
    optionsColumn->addLayout(reflectionsRow);

    // The 3D view with the animation controls under it (the parts list keeps its full height).
    auto* viewArea = new QWidget(this);
    auto* viewLayout = new QGridLayout(viewArea);
    viewLayout->setContentsMargins(0, 0, 0, 0);
    viewLayout->setSpacing(0);
    viewLayout->addWidget(m_canvas, 0, 0);
    viewLayout->addWidget(options, 0, 0, Qt::AlignTop | Qt::AlignRight);
    viewLayout->addWidget(m_textureFiles, 0, 0, Qt::AlignBottom | Qt::AlignRight);
    viewLayout->addWidget(m_animationBar, 1, 0);
    viewLayout->setRowStretch(0, 1);
    options->raise();
    m_textureFiles->raise();
    m_busy = new BusyOverlay(viewArea, BusyOverlay::Kind::Popup);
    connect(m_canvas, &ModelCanvas::workChanged, this, [this] {
        if (m_canvas->work() == ModelCanvas::Work::Edges)
            m_busy->start(tr("Working out the edges…"));
        else
            m_busy->stop();
        emit preparingChanged();
    });
    connect(m_textureFiles, &TextureFileList::fileRequested, this, &ModelView::fileRequested);
    m_splitter->addWidget(m_parts);
    m_splitter->addWidget(viewArea);
    m_splitter->setStretchFactor(0, 0);
    m_splitter->setStretchFactor(1, 1);
    m_splitter->setChildrenCollapsible(true);
    if (!m_splitter->restoreState(settings.value("preview/model/splitter").toByteArray()))
        m_splitter->setSizes({260, 800});
    connect(m_splitter, &QSplitter::splitterMoved, this,
            [this] { QSettings().setValue("preview/model/splitter", m_splitter->saveState()); });

    auto* bar = new QHBoxLayout;
    bar->setContentsMargins(8, 4, 8, 4);
    bar->addWidget(m_info, 1);
    bar->addWidget(m_lod);
    bar->addWidget(reset);

    // Animation bar: shown when the model has a skeleton.
    m_skeletonLabel->setForegroundRole(QPalette::PlaceholderText);
    m_chooseAnimation->setIcon(icons::forCategory(FileCategory::Animation));
    m_chooseAnimation->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    makeRoomFor(m_chooseAnimation, {QString(24, QLatin1Char('n'))});
    m_chooseAnimation->setFixedWidth(m_chooseAnimation->minimumWidth()); // (the buttons beside it stay where they are)
    showAnimationName({});
    m_chooseAnimation->setAutoRaise(true);
    m_chooseAnimation->setToolTip(tr("Choose one of the game's animations for this skeleton"));
    connect(m_chooseAnimation, &QToolButton::clicked, this, &ModelView::animationRequested);
    const QIcon playIcon = icons::theme(QIcon::ThemeIcon::MediaPlaybackStart, QStyle::SP_MediaPlay);
    const QPixmap playPixmap = playIcon.pixmap(QSize(32, 32));
    const auto button = [&](QToolButton* b, const QIcon& icon, const QString& tip) {
        b->setIcon(icon);
        b->setToolTip(tip);
        b->setAutoRaise(true);
    };
    button(m_stepBack, icons::theme(QIcon::ThemeIcon::MediaSkipBackward, QStyle::SP_MediaSkipBackward),
           tr("One frame back"));
    button(m_playBack, QIcon(playPixmap.transformed(QTransform().scale(-1, 1))), tr("Play backwards"));
    button(m_pause, icons::theme(QIcon::ThemeIcon::MediaPlaybackPause, QStyle::SP_MediaPause), tr("Pause"));
    button(m_playForward, playIcon, tr("Play"));
    button(m_stepForward, icons::theme(QIcon::ThemeIcon::MediaSkipForward, QStyle::SP_MediaSkipForward),
           tr("One frame forward"));
    for (auto* b : {m_playBack, m_pause, m_playForward})
        b->setCheckable(true);
    connect(m_stepBack, &QToolButton::clicked, this, [this] { step(-1); });
    connect(m_stepForward, &QToolButton::clicked, this, [this] { step(1); });
    connect(m_playBack, &QToolButton::clicked, this, [this] { play(-1); });
    connect(m_pause, &QToolButton::clicked, this, [this] { play(0); });
    connect(m_playForward, &QToolButton::clicked, this, [this] { play(1); });
    for (const double speed : {0.1, 0.25, 0.5, 1.0, 2.0, 4.0})
        m_speed->addItem(QStringLiteral("%1×").arg(QLocale().toString(speed)), speed);
    m_speed->setCurrentIndex(m_speed->findData(settings.value("preview/model/animationSpeed", 1.0).toDouble()));
    if (m_speed->currentIndex() < 0)
        m_speed->setCurrentIndex(3);
    m_speed->setToolTip(tr("Playback speed"));
    connect(m_speed, &QComboBox::currentIndexChanged, this,
            [this] { QSettings().setValue("preview/model/animationSpeed", m_speed->currentData()); });
    m_timeline->setToolTip(tr("Frame"));
    const auto goTo = [this](int frame) {
        play(0);
        showFrame(static_cast<float>(frame));
    };
    connect(m_timeline, &QSlider::sliderMoved, this, goTo);
    connect(m_timeline, &SeekSlider::sought, this, goTo);
    m_frameLabel->setMinimumWidth(m_frameLabel->fontMetrics().horizontalAdvance(QStringLiteral("0000 / 0000")));
    m_frameLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_timer->setInterval(16);
    connect(m_timer, &QTimer::timeout, this, [this] {
        if (!m_animation || m_direction == 0)
            return;
        const float seconds = static_cast<float>(m_clock.restart()) / 1000.0f;
        showFrame(m_frame + static_cast<float>(m_direction) * m_speed->currentData().toFloat() * m_animation->fps
                                * seconds);
    });

    auto* animationRow = new QHBoxLayout(m_animationBar);
    animationRow->setContentsMargins(8, 4, 8, 4);
    animationRow->addWidget(m_skeletonLabel);
    animationRow->addWidget(m_chooseAnimation);
    animationRow->addSpacing(8);
    for (auto* b : {m_stepBack, m_playBack, m_pause, m_playForward, m_stepForward})
        animationRow->addWidget(b);
    animationRow->addWidget(m_speed);
    animationRow->addWidget(m_timeline, 1);
    animationRow->addWidget(m_frameLabel);
    m_animationBar->setVisible(false);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addLayout(bar);
    layout->addWidget(m_splitter, 1);
}

void ModelView::setSkeleton(std::shared_ptr<const Skeleton> skeleton, const QString& source)
{
    play(0);
    m_skeleton = std::move(skeleton);
    m_animation.reset();
    m_frame = 0;
    m_canvas->setBoneMatrices({});
    m_skeletonLabel->setText(m_skeleton ? tr("Skeleton: %1").arg(QFileInfo(source).completeBaseName().isEmpty()
                                                                      ? source
                                                                      : QFileInfo(source).completeBaseName())
                                        : QString());
    m_skeletonLabel->setToolTip(m_skeleton ? tr("Posed with %1 (%n bone(s))", nullptr,
                                                static_cast<int>(m_skeleton->bones.size()))
                                                 .arg(source)
                                           : QString());
    updateAnimationBar();
    showFrame(0);
}

void ModelView::setAnimation(std::shared_ptr<const Animation> animation, const QString& source)
{
    play(0);
    if (animation && !m_animation) // which bones move what: only needed from now on
        buildInfluences();
    m_animation = std::move(animation);
    m_frame = 0;
    showAnimationName(m_animation ? QFileInfo(source).fileName() : QString());
    QString tip = m_animation ? tr("%1\n%n frame(s) at %2 per second", nullptr, static_cast<int>(m_animation->frameCount))
                                    .arg(source)
                                    .arg(QLocale().toString(m_animation->fps))
                              : tr("Choose one of the game's animations for this skeleton");
    if (m_animation)
        for (const std::string& note : m_animation->notes)
            tip += QStringLiteral("\n") + toQString(note);
    m_chooseAnimation->setToolTip(tip);
    updateAnimationBar();
    showFrame(0);
}

void ModelView::buildInfluences()
{
    if (!m_mesh || !m_skeleton)
        return;
    const Mesh& mesh = *m_mesh;
    std::vector<ModelCanvas::Influence> influences(mesh.vertexCount());
    // A rigid part follows the bone of its node, or of the nearest node above it that has one.
    std::vector<int> nodeBone(mesh.nodes.size(), -1);
    for (std::size_t n = 0; n < mesh.nodes.size(); ++n) {
        int at = static_cast<int>(n);
        for (int guard = 0; at >= 0 && guard < 64 && nodeBone[n] < 0; ++guard) {
            nodeBone[n] = m_skeleton->find(mesh.nodes[static_cast<std::size_t>(at)].name);
            at = mesh.nodes[static_cast<std::size_t>(at)].parent;
        }
    }
    const bool skin = mesh.boneSlots.size() >= 4 * mesh.vertexCount() && mesh.boneWeights.size() == mesh.boneSlots.size();
    for (const Mesh::Part& part : mesh.parts) {
        std::vector<int> palette;
        for (const std::string& bone : part.bones)
            palette.push_back(m_skeleton->find(bone));
        const int rigid = part.node >= 0 && static_cast<std::size_t>(part.node) < nodeBone.size()
                              ? nodeBone[static_cast<std::size_t>(part.node)]
                              : -1;
        for (const Mesh::Range& range : part.lods)
            for (std::uint32_t i = range.firstIndex; i < range.firstIndex + range.indexCount && i < mesh.indices.size();
                 ++i) {
                const std::uint32_t v = mesh.indices[i];
                if (v >= influences.size())
                    continue;
                ModelCanvas::Influence& in = influences[v];
                if (!palette.empty() && skin) {
                    for (int k = 0; k < 4; ++k) {
                        const std::uint8_t slot = mesh.boneSlots[4 * v + k];
                        in.bone[k] = slot < palette.size() ? palette[slot] : -1;
                        in.weight[k] = mesh.boneWeights[4 * v + k];
                    }
                } else if (rigid >= 0) {
                    in = {{rigid, -1, -1, -1}, {1, 0, 0, 0}};
                }
            }
    }
    m_canvas->setSkinning(std::move(influences));
}

void ModelView::showAnimationName(const QString& name)
{
    const int room = m_chooseAnimation->width() - m_chooseAnimation->iconSize().width() - 20;
    m_chooseAnimation->setText(name.isEmpty() ? tr("Animation…") : m_chooseAnimation->fontMetrics().elidedText(name, Qt::ElideMiddle, room).replace(QLatin1Char('&'), QLatin1String("&&")));
}

void ModelView::updateAnimationBar()
{
    m_animationBar->setVisible(m_skeleton != nullptr);
    const bool frames = m_animation && m_animation->frameCount > 1;
    for (QWidget* w : std::initializer_list<QWidget*>{m_stepBack, m_playBack, m_pause, m_playForward, m_stepForward,
                                                      m_speed, m_timeline})
        w->setEnabled(frames);
    const QSignalBlocker block(m_timeline);
    m_timeline->setRange(0, frames ? static_cast<int>(m_animation->frameCount) - 1 : 0);
}

void ModelView::showFrame(float frame)
{
    if (!m_skeleton)
        return;
    const float last = m_animation ? static_cast<float>(m_animation->frameCount) - 1 : 0;
    if (last > 0) {
        frame = std::fmod(frame, last + 1);
        if (frame < 0)
            frame += last + 1;
    } else {
        frame = 0;
    }
    m_frame = frame;
    if (m_animation) {
        const auto locals = anim::sample(*m_skeleton, m_animation.get(), frame);
        m_canvas->setBoneMatrices(anim::skinMatrices(*m_skeleton, anim::worldMatrices(*m_skeleton, locals)));
    } else {
        m_canvas->setBoneMatrices({}); // at rest, as the file has it
    }
    {
        const QSignalBlocker block(m_timeline);
        m_timeline->setValue(static_cast<int>(frame));
    }
    m_frameLabel->setText(m_animation ? QStringLiteral("%1 / %2").arg(static_cast<int>(frame)).arg(static_cast<int>(last))
                                      : QString());
}

void ModelView::play(int direction)
{
    m_direction = m_animation && m_animation->frameCount > 1 ? direction : 0;
    m_playBack->setChecked(m_direction < 0);
    m_pause->setChecked(m_direction == 0);
    m_playForward->setChecked(m_direction > 0);
    if (m_direction != 0) {
        m_clock.start();
        m_timer->start();
    } else {
        m_timer->stop();
    }
}

void ModelView::step(int frames)
{
    play(0);
    showFrame(std::round(m_frame) + static_cast<float>(frames));
}

void ModelView::setCamera(float yaw, float pitch, float zoom, std::optional<QVector3D> target)
{
    m_canvas->setCamera(yaw, pitch, zoom, target);
}

void ModelView::setMesh(std::shared_ptr<const Mesh> mesh, std::shared_ptr<const ModelOutline> outline, bool keepView)
{
    using Name = std::pair<std::string, std::string>; // several parts can have the same: then all are shown or none
    const auto nameOf = [](const Mesh::Part& part) { return Name(part.name, part.material); };
    std::map<Name, bool> shown;
    const int lod = m_lod->currentIndex();
    if (keepView && m_mesh)
        for (std::size_t i = 0; i < m_partItems.size(); ++i)
            if (m_partItems[i])
                shown[nameOf(m_mesh->parts[i])] = m_partItems[i]->checkState(0) == Qt::Checked;

    m_mesh = std::move(mesh);
    m_outline = !m_mesh ? nullptr : outline ? std::move(outline) : ModelOutline::of(*m_mesh);
    if (m_mesh && !std::exchange(m_hasSurroundings, true))
        showSurroundings(chosenReflections());
    m_canvas->setMesh(m_mesh, m_outline, keepView);
    setSkeleton(nullptr, {});
    {
        const QSignalBlocker block(m_lod);
        m_lod->clear();
        const int levels = m_mesh ? static_cast<int>(m_mesh->lodCount()) : 0;
        for (int i = 0; i < levels; ++i)
            m_lod->addItem(i == 0 && levels > 1   ? tr("LOD 0 (most detail)")
                           : i == levels - 1 && i ? tr("LOD %1 (least detail)").arg(i)
                                                  : tr("LOD %1").arg(i));
        m_lod->setEnabled(levels > 1);
    }
    updateOptions();
    m_textureFiles->setMesh(m_mesh.get());
    buildTree();
    if (keepView) {
        m_updatingTree = true;
        for (std::size_t i = 0; i < m_partItems.size(); ++i)
            if (const auto known = shown.find(nameOf(m_mesh->parts[i])); m_partItems[i] && known != shown.end())
                m_partItems[i]->setCheckState(0, known->second ? Qt::Checked : Qt::Unchecked);
        m_updatingTree = false;
        m_lod->setCurrentIndex(std::min(lod, m_lod->count() - 1));
    }
    applyVisibility();
}

void ModelView::clear()
{
    setMesh(nullptr);
}

void ModelView::buildTree()
{
    m_updatingTree = true;
    m_parts->clear();
    QList<QTreeWidgetItem*> top; // they come into the list together, when all is said: it looks at every change of what is in it
    m_partItems.assign(m_mesh ? m_mesh->parts.size() : 0, nullptr);
    if (!m_mesh) {
        m_updatingTree = false;
        return;
    }
    const auto folderItem = [](QTreeWidgetItem* item, Qt::CheckState state) {
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
        item->setCheckState(0, state);
    };
    const bool collisionOn = m_collision->isChecked();
    const auto shownAtFirst = [&](std::size_t part) {
        return !m_mesh->parts[part].startHidden && (!m_outline->isHelper[part] || (m_mesh->parts[part].collision && collisionOn));
    };
    const auto partItem = [&](QTreeWidgetItem* item, std::size_t part) {
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(0, shownAtFirst(part) ? Qt::Checked : Qt::Unchecked);
        item->setData(0, Qt::UserRole, static_cast<int>(part));
        item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        item->setToolTip(0, toQString(m_mesh->parts[part].material));
        m_partItems[part] = item;
    };

    const auto& nodes = m_mesh->nodes;
    std::vector<std::vector<std::size_t>> partsOf(nodes.size());
    std::vector<std::size_t> loose, shadows, collisions;
    for (std::size_t i = 0; i < m_mesh->parts.size(); ++i) {
        const Mesh::Part& part = m_mesh->parts[i];
        if (part.shadow)
            shadows.push_back(i);
        else if (part.collision && m_outline->isHelper[i])
            collisions.push_back(i);
        else if (part.node >= 0 && static_cast<std::size_t>(part.node) < nodes.size())
            partsOf[static_cast<std::size_t>(part.node)].push_back(i);
        else
            loose.push_back(i);
    }

    if (!nodes.empty()) {
        // The model's own hierarchy, keeping only branches that draw something.
        std::vector<bool> used(nodes.size(), false), hasChildren(nodes.size(), false);
        for (std::size_t n = 0; n < nodes.size(); ++n)
            if (!partsOf[n].empty())
                for (int k = static_cast<int>(n), guard = 0; k >= 0 && guard < 256; ++guard) {
                    used[static_cast<std::size_t>(k)] = true;
                    k = nodes[static_cast<std::size_t>(k)].parent;
                }
        for (std::size_t n = 0; n < nodes.size(); ++n)
            if (used[n] && nodes[n].parent >= 0)
                hasChildren[static_cast<std::size_t>(nodes[n].parent)] = true;
        std::vector<QTreeWidgetItem*> items(nodes.size(), nullptr);
        std::function<QTreeWidgetItem*(std::size_t, int)> itemFor = [&](std::size_t n, int depth) -> QTreeWidgetItem* {
            if (items[n])
                return items[n];
            const int parent = nodes[n].parent;
            QTreeWidgetItem* up = parent >= 0 && depth < 256 ? itemFor(static_cast<std::size_t>(parent), depth + 1) : nullptr;
            auto* item = new QTreeWidgetItem(up);
            if (!up)
                top << item;
            item->setText(0, toQString(nodes[n].name));
            items[n] = item;
            return item;
        };
        for (std::size_t n = 0; n < nodes.size(); ++n) {
            if (!used[n])
                continue;
            QTreeWidgetItem* item = itemFor(n, 0);
            if (partsOf[n].size() == 1 && !hasChildren[n]) {
                partItem(item, partsOf[n].front()); // a single piece: the node is the part
                continue;
            }
            folderItem(item, Qt::Checked);
            for (std::size_t part : partsOf[n]) // several materials: one row each
                partItem(new QTreeWidgetItem(item, {toQString(m_mesh->parts[part].material)}), part);
        }
        if (!loose.empty()) {
            auto* other = new QTreeWidgetItem({tr("Other parts")});
            top << other;
            folderItem(other, Qt::Checked);
            for (std::size_t part : loose)
                partItem(new QTreeWidgetItem(other, {toQString(m_mesh->parts[part].name)}), part);
        }
    } else {
        // No hierarchy in the file: one folder per group, in the order the groups first appear.
        std::map<std::string, QTreeWidgetItem*> folders;
        for (std::size_t part : loose) {
            QTreeWidgetItem*& folder = folders[m_mesh->parts[part].group];
            if (!folder) {
                folder = new QTreeWidgetItem({toQString(m_mesh->parts[part].group)});
                top << folder;
                folderItem(folder, Qt::Checked);
            }
            partItem(new QTreeWidgetItem(folder, {toQString(m_mesh->parts[part].name)}), part);
        }
    }
    if (!collisions.empty()) {
        auto* folder = new QTreeWidgetItem({tr("Collision")});
        top << folder;
        folderItem(folder, collisionOn ? Qt::Checked : Qt::Unchecked);
        folder->setToolTip(0, tr("The shapes the game's physics uses for this model; the game never draws them"));
        for (std::size_t part : collisions) {
            // "e_door_left · Convex hull"; the tooltip adds the surface ("Convex hull · Plastic")
            const Mesh::Part& p = m_mesh->parts[part];
            const std::string kind = p.material.substr(0, p.material.find(" · "));
            partItem(new QTreeWidgetItem(folder, {QStringLiteral("%1 · %2").arg(toQString(p.name), toQString(kind))}), part);
        }
    }
    if (!shadows.empty()) {
        auto* folder = new QTreeWidgetItem({tr("Shadow hulls")});
        top << folder;
        folderItem(folder, Qt::Unchecked);
        folder->setToolTip(0, tr("Simplified shapes the game uses to cast shadows"));
        for (std::size_t part : shadows)
            partItem(new QTreeWidgetItem(folder, {toQString(m_mesh->parts[part].name)}), part);
    }
    m_parts->addTopLevelItems(top);
    for (QTreeWidgetItem* item : top) // top level plus one more
        item->setExpanded(true);
    if (top.size() == 1)
        for (int i = 0; i < top.front()->childCount(); ++i)
            top.front()->child(i)->setExpanded(true);
    m_updatingTree = false;
}

void ModelView::collectParts(QTreeWidgetItem* item, std::vector<int>& out) const
{
    if (const QVariant v = item->data(0, Qt::UserRole); v.isValid())
        out.push_back(v.toInt());
    for (int i = 0; i < item->childCount(); ++i)
        collectParts(item->child(i), out);
}

void ModelView::updateCounts()
{
    if (!m_mesh) {
        m_info->clear();
        return;
    }
    const QLocale locale;
    const auto lod = static_cast<std::size_t>(std::max(0, m_lod->currentIndex()));
    std::size_t shown = 0;
    m_updatingTree = true;
    for (std::size_t i = 0; i < m_partItems.size(); ++i) {
        if (!m_partItems[i])
            continue;
        const auto& lods = m_mesh->parts[i].lods;
        const std::uint32_t triangles = lod < lods.size() ? lods[lod].indexCount / 3 : 0;
        m_partItems[i]->setText(1, triangles ? locale.toString(triangles) : QStringLiteral("—"));
        m_partItems[i]->setToolTip(1, triangles ? QString() : tr("Not drawn at this level of detail"));
        if (m_partItems[i]->checkState(0) == Qt::Checked)
            shown += triangles;
    }
    // Folders: the total of the parts under them.
    std::function<std::size_t(QTreeWidgetItem*)> total = [&](QTreeWidgetItem* item) -> std::size_t {
        std::size_t sum = 0;
        if (const QVariant v = item->data(0, Qt::UserRole); v.isValid()) {
            const auto& lods = m_mesh->parts[static_cast<std::size_t>(v.toInt())].lods;
            sum += lod < lods.size() ? lods[lod].indexCount / 3 : 0;
        }
        for (int c = 0; c < item->childCount(); ++c)
            sum += total(item->child(c));
        if (item->childCount()) {
            item->setText(1, locale.toString(static_cast<qulonglong>(sum)));
            item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        }
        return sum;
    };
    for (int f = 0; f < m_parts->topLevelItemCount(); ++f)
        total(m_parts->topLevelItem(f));
    m_updatingTree = false;
    m_info->setText(tr("%1 vertices  ·  %2 triangles shown  ·  %n part(s)", nullptr,
                       static_cast<int>(m_mesh->parts.size()))
                        .arg(locale.toString(static_cast<qulonglong>(m_mesh->vertexCount())),
                             locale.toString(static_cast<qulonglong>(shown))));
}

void ModelView::applyVisibility()
{
    std::vector<bool> visible(m_partItems.size());
    for (std::size_t i = 0; i < m_partItems.size(); ++i)
        visible[i] = m_partItems[i] && m_partItems[i]->checkState(0) == Qt::Checked;
    m_canvas->setVisibleParts(std::move(visible));
    updateCounts();
}

void ModelView::setAllParts(bool on, bool includeHelpers)
{
    m_updatingTree = true;
    for (std::size_t i = 0; i < m_partItems.size(); ++i)
        if (m_partItems[i])
            m_partItems[i]->setCheckState(0, on && (includeHelpers || !m_outline->isHelper[i])
                                                 ? Qt::Checked
                                                 : Qt::Unchecked);
    m_updatingTree = false;
    applyVisibility();
}

void ModelView::setCollisionShown(bool on)
{
    if (!m_mesh)
        return;
    m_updatingTree = true;
    for (std::size_t i = 0; i < m_partItems.size(); ++i)
        if (m_partItems[i] && m_mesh->parts[i].collision && m_outline->isHelper[i])
            m_partItems[i]->setCheckState(0, on ? Qt::Checked : Qt::Unchecked);
    m_updatingTree = false;
    applyVisibility();
}

Reflections ModelView::chosenReflections()
{
    return QSettings().value(kReflectionsKey).toString();
}

void ModelView::showSurroundings(const Reflections& which)
{
    const auto around = loadReflections(which);
    m_canvas->setSurroundings(around ? *around : loadReflections({}).value()); // (a picture that is gone since the last time isn't worth a word)
}

void ModelView::updateOptions()
{
    const auto has = [this](auto&& what) { return m_mesh && std::ranges::any_of(m_mesh->parts, what); };
    m_collision->setEnabled(has([this](const Mesh::Part& part) { return part.collision && m_mesh->isHelper(part); }));
    // Looks and paint are for what the game draws with its effects, the others also for what brings its own numbers or pictures.
    const bool effects = has([](const Mesh::Part& part) { return !part.shader.empty(); });
    const bool materials = effects || has([](const Mesh::Part& part) { return part.surface.has_value() || !part.textures.empty(); });
    m_materials->setEnabled(materials);
    m_paint->setEnabled(effects && m_materials->isChecked());
    m_reflections->setEnabled(materials && m_materials->isChecked());
    m_surroundings->setEnabled(m_reflections->isEnabled() && m_reflections->isChecked());
}

void ModelView::updatePaintButton()
{
    const QColor color = QSettings().value("preview/model/paint", QColor(140, 18, 16)).value<QColor>();
    QPixmap swatch(16, 16);
    swatch.fill(color);
    m_paint->setIcon(QIcon(swatch));
}

void ModelView::showPartsMenu(const QPoint& pos)
{
    if (!m_mesh)
        return;
    QMenu menu(this);
    const QList<QTreeWidgetItem*> selected = m_parts->selectedItems();
    if (!selected.isEmpty()) {
        menu.addAction(tr("Show &Only Selected"), this, [this, selected] {
            std::vector<int> parts;
            for (QTreeWidgetItem* item : selected)
                collectParts(item, parts);
            const std::set<int> keep(parts.begin(), parts.end());
            m_updatingTree = true;
            for (std::size_t i = 0; i < m_partItems.size(); ++i)
                if (m_partItems[i])
                    m_partItems[i]->setCheckState(0, keep.contains(static_cast<int>(i)) ? Qt::Checked : Qt::Unchecked);
            m_updatingTree = false;
            applyVisibility();
        });
        menu.addSeparator();
    }
    menu.addAction(tr("Show &All Parts"), this, [this] { setAllParts(true, false); });
    menu.addAction(tr("Show All Including &Shadow Hulls and Collision"), this, [this] { setAllParts(true, true); });
    menu.addAction(tr("&Hide All"), this, [this] { setAllParts(false, true); });
    menu.addSeparator();
    menu.addAction(tr("&Expand All"), m_parts, &QTreeWidget::expandAll);
    menu.addAction(tr("&Collapse All"), m_parts, &QTreeWidget::collapseAll);
    menu.exec(m_parts->viewport()->mapToGlobal(pos));
}

} // namespace viewer::app
