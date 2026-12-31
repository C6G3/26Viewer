#include "AnimationView.hpp"

#include "../QtConvert.hpp"
#include "../Session.hpp"
#include "../Theme.hpp"

#include "viewer/core/FileTypes.hpp"

#include <QApplication>
#include <QClipboard>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace viewer::app {

namespace {

constexpr std::size_t kMostModels = 12; ///< In an add-on there is a car and its rims. A folder of the whole game has hundreds.

QString number(double value, int digits = 2)
{
    return QLocale().toString(value, 'f', digits);
}

/// The parts of a name in small letters, each with what stands around it: "e_wing" isn't in "e_wing_top".
bool hasName(const std::string& text, const std::string& name)
{
    const auto isLetter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; };
    for (std::size_t at = text.find(name); at != std::string::npos; at = text.find(name, at + 1))
        if ((at == 0 || !isLetter(text[at - 1])) && (at + name.size() >= text.size() || !isLetter(text[at + name.size()])))
            return true;
    return false;
}

/// The models an animation can be for: one of its name beside it, or those of the add-on it is in. No other file is opened to find out.
std::vector<const VfsNode*> modelsNear(const Session& session, const VfsNode& file)
{
    const auto isModel = [&](const VfsNode& node) { return node.isFile() && session.content.fileTypes().lookup(node.name()).category == FileCategory::Model; };
    const auto stemOf = [](const std::string& name) { return toLower(name.substr(0, name.rfind('.'))); };
    std::vector<const VfsNode*> models;
    if (!file.parent())
        return models;
    for (const auto& child : file.parent()->children())
        if (isModel(*child) && stemOf(child->name()) == stemOf(file.name()))
            models.push_back(child.get());
    for (const VfsNode* folder = file.parent(); folder && models.empty(); folder = folder->parent())
        if (const VfsNode* const all = folder->child("models")) {
            if (all->fileCount() <= kMostModels)
                for (const VfsNode* node : Vfs::collectFiles(*all))
                    if (isModel(*node))
                        models.push_back(node);
            break;
        }
    return models;
}

/// "0.42 m: 0.05 up, 0.41 back"
QString movement(const anim::PartMotion& motion, const std::array<std::string_view, 6>& directions)
{
    if (motion.metres == 0)
        return {};
    QStringList ways;
    for (int i = 0; i < 3; ++i)
        if (const float way = motion.way[i]; std::abs(way) >= 0.0015f)
            ways << QStringLiteral("%1 %2").arg(number(std::abs(way), 3), toQString(directions[2 * i + (way < 0 ? 1 : 0)]));
    return AnimationView::tr("%1 m: %2").arg(number(motion.metres, 3), ways.join(QStringLiteral(", ")));
}

/// The direction of the line that a part turns around: one of the three, or its numbers.
QString line(const anim::PartMotion& motion, const std::array<std::string_view, 6>& directions)
{
    if (motion.degrees == 0)
        return {};
    if (motion.axis == std::array<float, 3>{})
        return AnimationView::tr("several lines");
    for (int i = 0; i < 3; ++i)
        if (std::abs(motion.axis[i]) > 0.9995f)
            return AnimationView::tr("the line to: %1").arg(toQString(directions[2 * i + (motion.axis[i] < 0 ? 1 : 0)]));
    return QStringLiteral("%1  %2  %3").arg(number(motion.axis[0]), number(motion.axis[1]), number(motion.axis[2]));
}

} // namespace

std::shared_ptr<const AnimationReport> reportOn(Animation animation, const AnimationDecoder& decoder, const Session& session, const VfsNode& file)
{
    auto report = std::make_shared<AnimationReport>();
    report->parts = anim::motionsOf(animation);
    report->directions = decoder.directions();
    // Where the game or the add-on is stands in front, since an add-on can be all that was opened.
    report->uses = decoder.uses(session.source.filename().string() + "/" + file.virtualPath(), session.vfs.decompileContext(file));
    for (const VfsNode* model : modelsNear(session, file)) {
        const auto data = session.vfs.read(*model);
        if (!data)
            continue;
        const std::string text = toLower(std::string(reinterpret_cast<const char*>(data->data()), data->size()));
        AnimationReport::Fit fit{.model = toQString(model->name()), .missing = {}};
        for (const std::string& part : animation.bones)
            if (!hasName(text, toLower(part)))
                fit.missing << toQString(part);
        if (static_cast<std::size_t>(fit.missing.size()) < animation.bones.size()) // it has some of them at least
            report->models.push_back(std::move(fit));
    }
    report->animation = std::move(animation);
    return report;
}

AnimationView::AnimationView(QWidget* parent)
    : QWidget(parent), m_length(new QLabel(this)), m_facts(new QLabel(this)), m_parts(new QTreeWidget(this)), m_models(new QLabel(this))
{
    QFont large = m_length->font();
    large.setPointSizeF(large.pointSizeF() * 1.25);
    large.setWeight(QFont::DemiBold);
    m_length->setFont(large);
    for (QLabel* label : {m_length, m_facts, m_models}) {
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    }
    m_facts->setForegroundRole(QPalette::PlaceholderText);

    m_parts->setHeaderLabels({tr("Part"), tr("Turns"), tr("Around"), tr("Moves"), tr("Size"), tr("When")});
    m_parts->setRootIsDecorated(false);
    m_parts->setUniformRowHeights(true);
    m_parts->setAlternatingRowColors(true);
    m_parts->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_parts->header()->setStretchLastSection(true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 10, 12, 10);
    layout->setSpacing(6);
    layout->addWidget(m_length);
    layout->addWidget(m_facts);
    layout->addSpacing(4);
    layout->addWidget(m_parts, 1);
    layout->addWidget(m_models);
}

void AnimationView::clear()
{
    m_length->clear();
    m_facts->clear();
    m_parts->clear();
    m_models->clear();
    delete std::exchange(m_uses, nullptr);
}

void AnimationView::setAnimation(const std::shared_ptr<const AnimationReport>& report)
{
    clear();
    const Animation& animation = report->animation;
    const auto moving = std::ranges::count_if(report->parts, [](const anim::PartMotion& part) { return !part.isStill(); });
    m_length->setText(tr("%1 seconds").arg(number(animation.duration())));
    QStringList facts{tr("%n frame(s)", nullptr, static_cast<int>(animation.frameCount)), tr("%1 each second").arg(number(animation.fps, animation.fps == std::floor(animation.fps) ? 0 : 2)),
                      tr("%n part(s) that move", nullptr, static_cast<int>(moving))};
    if (moving > 0)
        facts << (std::ranges::all_of(report->parts, &anim::PartMotion::returns) ? tr("at its end all parts are where they started")
                                                                                 : tr("at its end the parts are in a different position"));
    m_facts->setText(facts.join(QStringLiteral("  ·  ")));

    const auto when = [](float from, float to) { return tr("%1 to %2 s").arg(number(from), number(to)); };
    for (const anim::PartMotion& part : report->parts) {
        auto* row = new QTreeWidgetItem(m_parts, {toQString(part.part)});
        if (part.isStill()) {
            row->setText(1, tr("does not move"));
            for (int column = 0; column < m_parts->columnCount(); ++column)
                row->setForeground(column, palette().placeholderText());
            continue;
        }
        if (part.degrees > 0)
            row->setText(1, QStringLiteral("%1°").arg(number(part.degrees, part.degrees < 10 ? 1 : 0)));
        row->setText(2, line(part, report->directions));
        row->setText(3, movement(part, report->directions));
        if (part.scale != std::array<float, 3>{1, 1, 1})
            row->setText(4, QStringLiteral("× %1  %2  %3").arg(number(part.scale[0]), number(part.scale[1]), number(part.scale[2])));
        row->setText(5, when(part.from, part.to));
        if (part.hinge)
            row->setToolTip(2, tr("The line goes through this point, seen from what the part is attached to: %1  %2  %3")
                                   .arg(number((*part.hinge)[0], 3), number((*part.hinge)[1], 3), number((*part.hinge)[2], 3)));
    }
    for (const Animation::Value& value : animation.values) { // the zoom of a camera, the colour of a material
        const auto text = [&](const std::array<float, 4>& numbers) {
            QStringList all;
            for (int i = 0; i < value.size; ++i)
                all << number(numbers[i]);
            return all.join(QStringLiteral("  "));
        };
        const bool isStill = std::ranges::all_of(value.values, [&](const auto& one) { return one == value.values.front(); });
        auto* row = new QTreeWidgetItem(m_parts, {toQString(value.bone)});
        row->setText(3, isStill ? tr("value: %1").arg(text(value.values.front())) : tr("value: %1 to %2").arg(text(value.values.front()), text(value.values.back())));
        if (!isStill)
            row->setText(5, when(value.frames.front() / animation.fps, value.frames.back() / animation.fps));
    }

    QStringList models;
    for (const AnimationReport::Fit& fit : report->models)
        models << (fit.missing.isEmpty() ? tr("%1 has all of these parts.").arg(fit.model)
                                         : tr("%1 does not have these parts: %2.").arg(fit.model, fit.missing.join(QStringLiteral(", "))));
    m_models->setText(models.join(QLatin1Char('\n')));
    m_models->setVisible(!models.isEmpty());
    showUses(report->uses);
}

void AnimationView::showUses(const std::vector<UseLine>& uses)
{
    if (uses.empty())
        return;
    m_uses = new QWidget(this);
    auto* form = new QFormLayout(m_uses);
    form->setContentsMargins(0, 6, 0, 0);
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    for (const UseLine& use : uses) {
        if (use.text.empty()) { // nothing to copy, only something to know
            auto* what = new QLabel(toQString(use.what), m_uses);
            what->setWordWrap(true);
            form->addRow(what);
            continue;
        }
        auto* text = new QLineEdit(toQString(use.text), m_uses);
        text->setReadOnly(true);
        text->setFont(monospaceFont());
        text->setCursorPosition(0);
        text->setAccessibleName(toQString(use.what));
        auto* copy = new QPushButton(tr("Copy"), m_uses);
        copy->setAccessibleName(tr("Copy: %1").arg(toQString(use.text)));
        connect(copy, &QPushButton::clicked, this, [text, copy] {
            QApplication::clipboard()->setText(text->text());
            copy->setText(AnimationView::tr("Copied"));
            QTimer::singleShot(1500, copy, [copy] { copy->setText(AnimationView::tr("Copy")); });
        });
        auto* both = new QHBoxLayout;
        both->addWidget(text, 1);
        both->addWidget(copy);
        form->addRow(tr("%1:").arg(toQString(use.what)), both);
    }
    layout()->addWidget(m_uses);
}

} // namespace viewer::app
