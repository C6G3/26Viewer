#pragma once

#include "Reflections.hpp"

#include "viewer/core/AddOns.hpp"

#include <QWidget>

#include <filesystem>
#include <functional>
#include <memory>

class QComboBox;
class QLabel;
class QPushButton;
class QToolButton;

namespace viewer::app {

/// The title of a part of a page.
[[nodiscard]] QLabel* sectionTitle(const QString& text, QWidget* parent);

/// The colour of a car in its picture: its own one, until somebody chooses another.
class PaintField : public QWidget {
    Q_OBJECT
public:
    explicit PaintField(QWidget* parent = nullptr);

    [[nodiscard]] AddOnPaint paint() const noexcept { return m_paint; }
    void setPaint(AddOnPaint paint);
    /// What is shown while none is chosen. Nothing: it isn't known.
    void setOwn(AddOnPaint own);

signals:
    void changed();

private:
    void choose();
    void show(AddOnPaint paint, const QString& text);
    void refresh();

    AddOnPaint m_paint, m_own;
    QPushButton* m_choose;
    QToolButton* m_reset;
};

/// Everything that one can choose about the picture of a car: which kind it is, in a row of its own (`kind`), and what paint and
/// reflections it has, in this one.
class StyleField : public QWidget {
    Q_OBJECT
public:
    StyleField(const QString& aboutReflections, QWidget* parent);

    [[nodiscard]] QComboBox& kind() const noexcept { return *m_kind; }
    [[nodiscard]] PaintField& paint() const noexcept { return *m_paint; }
    [[nodiscard]] ReflectionsField& reflections() const noexcept { return *m_reflections; }
    /// What is chosen now. The function is for a worker thread: it may have to read a picture.
    [[nodiscard]] std::function<PortraitStyle()> style() const;
    /// Whether there is a picture to take at all.
    void setUsable(bool isUsable);

signals:
    void changed();

private:
    void updateEnabled();

    bool m_isUsable = true;
    QComboBox* m_kind;
    PaintField* m_paint;
    ReflectionsField* m_reflections;
};

/// Addon Tools > Showroom: takes the picture that the game's menus show of an add-on again, in any paint.
class PicturePanel : public QWidget {
    Q_OBJECT
public:
    explicit PicturePanel(QWidget* parent = nullptr);

    /// Shows the picture of the add-on at `place`, and takes a new one. Without a place, there is none.
    void open(const AddOnTools* tools, const std::filesystem::path& install, const std::filesystem::path& place);
    [[nodiscard]] StyleField& style() const noexcept { return *m_style; }

signals:
    /// The add-on has the new one.
    void saved();

private:
    void take();
    void save();
    void show(QLabel* frame, const Image& picture) const;
    void say(const QString& text);

    std::shared_ptr<AddOnPortrait> m_portrait;
    Image m_new;
    int m_round = 0; ///< What an older job brings doesn't count.
    bool m_isBusy = false;

    StyleField* m_style;
    QLabel* m_nowFrame;
    QLabel* m_newFrame;
    QLabel* m_state;
    QPushButton* m_recapture;
};

} // namespace viewer::app
