#pragma once

#include "viewer/core/Environment.hpp"
#include "viewer/core/Error.hpp"

#include <QString>
#include <QWidget>

#include <memory>
#include <optional>

class QPushButton;

namespace viewer::app {

/// What shiny things mirror, as the settings keep it: nothing for outdoors, ":studio" for the studio, or the path of a picture.
using Reflections = QString;
/// In a picture of a car they can also mirror nothing at all (PortraitStyle::isMatt). In the 3D view a check box does that.
inline constexpr QLatin1StringView kNoReflections(":none");

/// Loads it. (The last picture is kept: every model that is opened asks for the same one.) Any thread may ask.
[[nodiscard]] Result<std::shared_ptr<const Environment>> loadReflections(const Reflections& which);
/// "Outdoors", "Studio", "None", or the name of the picture.
[[nodiscard]] QString nameOf(const Reflections& which);
/// Lets the user choose, in a menu below `button`. With `canBeNone` that is one of the choices. Nothing comes back when he made none,
/// or took a picture that can't be used and was told why.
[[nodiscard]] std::optional<Reflections> chooseReflections(QWidget* button, const Reflections& current, bool canBeNone = false);

/// A field of a form for it. It starts with the last choice.
class ReflectionsField : public QWidget {
    Q_OBJECT
public:
    explicit ReflectionsField(QWidget* parent = nullptr);

    [[nodiscard]] const Reflections& reflections() const noexcept { return m_which; }
    void setReflections(const Reflections& which);

signals:
    void changed();

private:
    Reflections m_which;
    QPushButton* m_choose;
};

} // namespace viewer::app
