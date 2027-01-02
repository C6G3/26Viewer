#include "Reflections.hpp"

#include "Background.hpp"
#include "QtConvert.hpp"

#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>

#include <mutex>

namespace viewer::app {

namespace {

const Reflections kStudio = QStringLiteral(":studio");
constexpr const char* kLastInForms = "addons/reflections";

} // namespace

Result<std::shared_ptr<const Environment>> loadReflections(const Reflections& which)
{
    if (which.isEmpty() || which == kNoReflections || which == kStudio)
        return Environment::named(which == kStudio ? "studio" : "outdoors");
    static std::mutex busy;
    static Reflections lastOne;
    static std::shared_ptr<const Environment> last;
    const std::scoped_lock lock(busy);
    if (!last || lastOne != which) {
        auto made = Environment::named(toPath(which));
        if (!made)
            return made;
        lastOne = which;
        last = std::move(*made);
    }
    return last;
}

QString nameOf(const Reflections& which)
{
    return which.isEmpty()           ? ReflectionsField::tr("Outdoors")
           : which == kStudio        ? ReflectionsField::tr("Studio")
           : which == kNoReflections ? ReflectionsField::tr("None")
                                     : QFileInfo(which).fileName().replace(QLatin1Char('&'), QStringLiteral("&&")); // (for a button or a menu)
}

std::optional<Reflections> chooseReflections(QWidget* button, const Reflections& current, bool canBeNone)
{
    QMenu menu(button);
    QStringList offered{Reflections(), kStudio};
    if (canBeNone)
        offered << kNoReflections;
    if (!offered.contains(current))
        offered << current;
    for (const Reflections& one : offered) {
        QAction* action = menu.addAction(nameOf(one));
        action->setData(one);
        action->setCheckable(true);
        action->setChecked(one == current);
    }
    menu.addSeparator();
    const QAction* const picture = menu.addAction(ReflectionsField::tr("Choose a Picture…"));
    const QAction* const chosen = menu.exec(button->mapToGlobal(QPoint(0, button->height())));
    if (!chosen)
        return std::nullopt;
    // They take a moment to become reflections, and a large picture seconds.
    const auto load = [button](const Reflections& one) {
        return runBusy<Result<std::shared_ptr<const Environment>>>(button->window(), ReflectionsField::tr("Loading the reflections…"), [one] { return loadReflections(one); });
    };
    if (chosen != picture) {
        const Reflections known = chosen->data().toString();
        static_cast<void>(load(known));
        return known;
    }
    const QString file = QFileDialog::getOpenFileName(button->window(), ReflectionsField::tr("What the Model Mirrors"), QFileInfo(current).path(),
                                                      ReflectionsField::tr("Panoramas and mirror balls (*.hdr *.png *.jpg *.jpeg *.dds)"));
    if (file.isEmpty())
        return std::nullopt;
    if (const auto loaded = load(file); !loaded) {
        QMessageBox::warning(button->window(), ReflectionsField::tr("Reflections"),
                             ReflectionsField::tr("“%1” can't be used: %2").arg(QFileInfo(file).fileName(), toQString(loaded.error().message)));
        return std::nullopt;
    }
    return file;
}

ReflectionsField::ReflectionsField(QWidget* parent) : QWidget(parent), m_choose(new QPushButton(this))
{
    m_choose->setAccessibleName(tr("Reflections"));
    m_choose->setToolTip(tr("What the car mirrors in its preview picture"));
    connect(m_choose, &QPushButton::clicked, this, [this] {
        if (const auto chosen = chooseReflections(m_choose, m_which, /*canBeNone=*/true)) {
            QSettings().setValue(kLastInForms, *chosen);
            setReflections(*chosen);
        }
    });
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_choose);
    setFocusProxy(m_choose);
    m_which = QSettings().value(kLastInForms).toString();
    m_choose->setText(nameOf(m_which));
}

void ReflectionsField::setReflections(const Reflections& which)
{
    if (which == m_which)
        return;
    m_which = which;
    m_choose->setText(nameOf(which));
    emit changed();
}

} // namespace viewer::app
