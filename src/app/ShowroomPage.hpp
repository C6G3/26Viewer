#pragma once

#include "PicturePanel.hpp"
#include "SoundPanel.hpp"

#include "viewer/core/AddOns.hpp"

#include <QWidget>

#include <filesystem>
#include <vector>

class QComboBox;

namespace viewer::app {

class BackupBanner;

/// Addon Tools > Showroom: what one sees and hears of an add-on when it is chosen in the game. The add-on is chosen once, and
/// everything on the page is about it.
class ShowroomPage : public QWidget {
    Q_OBJECT
public:
    explicit ShowroomPage(QWidget* parent = nullptr);

    /// The game whose add-ons these are, and where it is (empty: not known). What is open in 26Viewer is either that folder,
    /// and then its add-ons can be chosen from a list, or something else, which can be an add-on itself.
    void setGame(const AddOnTools* tools, const std::filesystem::path& install, const std::filesystem::path& opened);
    /// Reads the list again, for when something may have changed.
    void refreshList();
    /// Shows this one, wherever it is.
    void choose(const std::filesystem::path& place);
    [[nodiscard]] StyleField& style() const noexcept { return m_picture->style(); }

signals:
    /// The add-on at `path` has changed, as `what` says.
    void saved(const std::filesystem::path& path, const QString& what);
    /// There is a backup of the add-on now.
    void backedUp();

protected:
    void showEvent(QShowEvent* event) override;

private:
    void showList(const std::vector<AddOn>& own, const std::vector<AddOn>& elsewhere);
    int rowOf(const std::filesystem::path& place) const;
    void chooseFolder();
    void chooseFile();
    /// Says whether the add-on has a backup.
    void updateBanner();
    void backUp();

    const AddOnTools* m_tools = nullptr;
    std::filesystem::path m_install, m_place;
    bool m_isOpen = false;
    std::vector<std::filesystem::path> m_elsewhere; ///< Those from other places that were chosen here.
    int m_round = 0;                                ///< Counts how often the list is read.

    QComboBox* m_list;
    BackupBanner* m_banner;
    PicturePanel* m_picture;
    SoundPanel* m_sound;
};

} // namespace viewer::app
