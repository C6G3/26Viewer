#pragma once

#include "viewer/core/GameRegistry.hpp"

#include <QDialog>

#include <filesystem>

class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;

namespace viewer::app {

/// Where the game was last time, else the first of its usual places that has it; empty if there is none.
[[nodiscard]] QString knownFolder(const Game& game);
/// Keeps `folder` as the one where it is installed.
void rememberFolder(const Game& game, const QString& folder);

/// Startup dialog: pick which game to browse and where it is installed.
/// Remembers the last game and each game's folder between runs. A game whose
/// folder is right shows its own .exe icon.
class GamePickerDialog : public QDialog {
    Q_OBJECT
public:
    explicit GamePickerDialog(const GameRegistry& games, QWidget* parent = nullptr);

    [[nodiscard]] const Game* selectedGame() const;
    [[nodiscard]] std::filesystem::path installPath() const;
    /// True if the user chose "Open archive file…" instead of a game.
    [[nodiscard]] bool wantsArchive() const noexcept { return m_wantsArchive; }

    void accept() override;

private:
    void onGameChanged();
    void validate();
    /// Keeps `folder` as the game's and gives its row the matching icon. True if the game is there.
    static bool setFolder(QListWidgetItem& row, const Game& game, const QString& folder);
    void browse();

    const GameRegistry& m_games;
    QListWidget* m_list;
    QLineEdit* m_path;
    QLabel* m_status;
    QPushButton* m_open;
    bool m_wantsArchive = false;
};

} // namespace viewer::app
