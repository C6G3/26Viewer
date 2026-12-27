#pragma once

#include "AddOnPicturePage.hpp"
#include "Session.hpp"

#include <QDialog>
#include <QVariant>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QRadioButton;
class QTabWidget;
class QTreeWidget;
class QTreeWidgetItem;

namespace viewer::app {

/// Turns the add-on at `place` into its other form (see changeForm) while a small window shows how it goes. Before another one
/// of its name goes into the Recycle Bin, the user is asked. Nothing: it didn't work, and he has been told why.
[[nodiscard]] std::optional<AddOnResult> changeAddOn(QWidget* parent, const AddOnTools& tools, const std::filesystem::path& install,
                                                     const std::filesystem::path& place);

/// Tools > Addon Tools: the add-ons of the open game, packed and unpacked with a click, new ones made of files for other
/// tools, and new ones made of the game's own things. One window, kept by the main window. Games without add-ons have none.
/// It also works with a file of such a game that is open on its own. Then the user says where the game is, which new add-ons
/// are made with, and where they go.
class AddOnWindow : public QDialog {
    Q_OBJECT
public:
    explicit AddOnWindow(const GameRegistry& games, QWidget* parent = nullptr);

    /// The game whose add-ons one can work on in this session, or null.
    [[nodiscard]] static const Game* gameOf(const GameRegistry& games, const Session* session);

    void setSession(std::shared_ptr<Session> session);
    /// Goes to the page that converts files, with this one.
    void convert(const std::filesystem::path& file);
    /// Goes to a page: 0 the add-ons, 1 converting, 2 a new one, 3 pictures.
    void showPage(int page);
    /// Has a new picture of this add-on shown on the page for them, in this colour (empty: its own).
    void takePicture(const std::filesystem::path& place, const QString& paint);

signals:
    /// There is a new add-on at `path`. What it was made from may be gone.
    void changed(const std::filesystem::path& path, const std::filesystem::path& from);
    /// The user wants to see it in the main window.
    void showRequested(const std::filesystem::path& path);

protected:
    void changeEvent(QEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    /// Where a new add-on goes, and which of the two forms it gets.
    struct Form {
        QLineEdit* destination = nullptr;
        QRadioButton* folder = nullptr;
        QRadioButton* file = nullptr;
    };

    QWidget* buildList();
    QWidget* buildConverter();
    QWidget* buildNew();
    [[nodiscard]] Form addForm(QWidget* page, QFormLayout* layout);
    [[nodiscard]] QWidget* buildInstall();
    /// Takes what is in the field as the game's folder, if it is one.
    void readInstall();

    void refreshList();
    void change(const std::filesystem::path& place);
    void chooseFolder();
    void chooseFile();
    void chooseConvertible();
    /// What a new one can start as. It is read from the game when the page is first shown.
    void loadStarts();
    /// Puts an add-on that lies anywhere among them, and chooses it.
    void addStart(const std::filesystem::path& place);
    /// The line of one in the list. There is one of it afterwards.
    QTreeWidgetItem* addStartItem(const AddOnStart& start);
    void chooseStart(QTreeWidgetItem* item);
    void chooseStartFolder();
    void chooseStartFile();
    void filterStarts(const QString& words);
    void updateButtons();
    void convertFile();
    void create();
    /// Runs `job` with the target that `form` says, asks when there is one of that name, and shows what came of it.
    void make(const QString& title, const Form& form,
              std::function<Result<AddOnResult>(const AddOnTarget& to, const AddOnTools::Progress& progress)> job);
    void showResult(const AddOnResult& result, const std::filesystem::path& from);
    /// The add-on at `path` has another picture. The file with the first one is at `kept`.
    void showSaved(const std::filesystem::path& path, const std::filesystem::path& kept);

    const GameRegistry& m_games;
    std::shared_ptr<Session> m_session;
    const Game* m_game = nullptr;
    const AddOnTools* m_tools = nullptr;
    bool m_isOpen = false;           ///< The folder of the game is.
    std::filesystem::path m_install; ///< Where the game is. Empty: not known.
    std::filesystem::path m_made; ///< The last one.
    bool m_hasStarts = false;

    QWidget* m_installRow = nullptr;
    QLineEdit* m_installLine = nullptr;
    QTabWidget* m_pages;
    QLabel* m_where = nullptr;
    QPushButton* m_openFolder = nullptr;
    QTreeWidget* m_list = nullptr;
    QLabel* m_aboutConverting = nullptr;
    QLineEdit* m_file = nullptr;
    PaintField* m_paint = nullptr;
    Form m_convertedForm;
    QPushButton* m_convert = nullptr;
    QLineEdit* m_name = nullptr;
    QLineEdit* m_search = nullptr;
    QTreeWidget* m_starts = nullptr;
    std::vector<AddOnStart> m_ownStarts; ///< Those of addStart(), which stay when the game is read again.
    QVariant m_chosenStart;              ///< Which one was chosen before that.
    Form m_newForm;
    QPushButton* m_create = nullptr;
    AddOnPicturePage* m_pictures;
    QLabel* m_result;
    QPushButton* m_show;
    QPushButton* m_reveal;
};

} // namespace viewer::app
