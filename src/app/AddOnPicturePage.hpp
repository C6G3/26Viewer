#pragma once

#include "Reflections.hpp"

#include "viewer/core/AddOns.hpp"

#include <QWidget>

#include <filesystem>
#include <functional>
#include <memory>
#include <vector>

class QComboBox;
class QLabel;
class QPushButton;
class QTimer;
class QToolButton;

namespace viewer::app {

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

/// Everything that one can choose about the picture of a car, in a row.
class StyleField : public QWidget {
    Q_OBJECT
public:
    explicit StyleField(QWidget* parent = nullptr);

    [[nodiscard]] PaintField& paint() const noexcept { return *m_paint; }
    [[nodiscard]] ReflectionsField& reflections() const noexcept { return *m_reflections; }
    /// What is chosen now. The function is for a worker thread: it may have to read a picture.
    [[nodiscard]] std::function<PortraitStyle()> style() const;

signals:
    void changed();

private:
    PaintField* m_paint;
    ReflectionsField* m_reflections;
};

/// Addon Tools > Preview Picture: takes the picture that the game's menus show of an add-on again, in any paint.
class AddOnPicturePage : public QWidget {
    Q_OBJECT
public:
    explicit AddOnPicturePage(QWidget* parent = nullptr);

    /// The game whose add-ons these are, and where it is (empty: not known). What is open in 26Viewer is either that folder,
    /// and then its add-ons can be chosen from a list, or something else, which can be an add-on itself.
    void setGame(const AddOnTools* tools, const std::filesystem::path& install, const std::filesystem::path& opened);
    /// Reads the list again, for when something may have changed.
    void refreshList();
    /// Takes the picture of this one, wherever it is.
    void choose(const std::filesystem::path& place);
    [[nodiscard]] StyleField& style() const noexcept { return *m_style; }

signals:
    /// There is a new picture in the add-on at `path`. The file with the first one is at `kept`.
    void saved(const std::filesystem::path& path, const std::filesystem::path& kept);

protected:
    void showEvent(QShowEvent* event) override;

private:
    void chooseFolder();
    void chooseFile();
    void open();
    void take();
    void save();
    void show(QLabel* frame, const Image& picture) const;
    void say(const QString& text);

    const AddOnTools* m_tools = nullptr;
    std::filesystem::path m_install, m_place;
    bool m_isOpen = false;
    std::vector<std::filesystem::path> m_elsewhere; ///< Those from other places that were chosen here.
    std::shared_ptr<AddOnPortrait> m_portrait;
    Image m_new;
    int m_round = 0; ///< What an older job brings doesn't count.
    bool m_isBusy = false;

    QComboBox* m_list;
    StyleField* m_style;
    QLabel* m_nowFrame;
    QLabel* m_newFrame;
    QLabel* m_state;
    QPushButton* m_recapture;
};

} // namespace viewer::app
