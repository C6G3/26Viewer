#pragma once

#include "viewer/core/Animation.hpp"

#include <QStringList>
#include <QWidget>

#include <array>
#include <memory>
#include <string_view>
#include <vector>

class QFormLayout;
class QLabel;
class QTreeWidget;

namespace viewer {
class VfsNode;
}

namespace viewer::app {

struct Session;

/// What somebody has to know of an animation who wants to use it. Made in the background.
struct AnimationReport {
    /// A 3D model that it can move.
    struct Fit {
        QString model;
        QStringList missing; ///< Parts of the animation that this model hasn't got.
    };

    Animation animation;
    std::vector<anim::PartMotion> parts;
    std::array<std::string_view, 6> directions;
    std::vector<UseLine> uses;
    std::vector<Fit> models;
};
[[nodiscard]] std::shared_ptr<const AnimationReport> reportOn(Animation animation, const AnimationDecoder& decoder, const Session& session, const VfsNode& file);

/// An animation: how long it is, which parts it moves and how, and the lines with which it is used.
class AnimationView : public QWidget {
    Q_OBJECT
public:
    explicit AnimationView(QWidget* parent = nullptr);
    void setAnimation(const std::shared_ptr<const AnimationReport>& report);
    void clear();

private:
    void showUses(const std::vector<UseLine>& uses);

    QLabel* m_length;
    QLabel* m_facts;
    QTreeWidget* m_parts;
    QLabel* m_models;
    QWidget* m_uses = nullptr; ///< Made anew for each file.
};

} // namespace viewer::app
