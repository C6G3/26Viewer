#pragma once

#include "Session.hpp"
#include "ShowroomPage.hpp"
#include "ToolWindow.hpp"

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

class BusyOverlay;
class FileList;

/// Turns the add-on at `place` into its other form (see changeForm) while a small window shows how it goes. Before another one
/// of its name goes into the Recycle Bin, the user is asked. Nothing: it didn't work, and he has been told why.
[[nodiscard]] std::optional<AddOnResult> changeAddOn(QWidget* parent, const AddOnTools& tools, const std::filesystem::path& install,
                                                     const std::filesystem::path& place);

/// Tools > Addon Tools: the add-ons of the open game, packed and unpacked with a click, new ones made of files for other
/// tools, and new ones made of the game's own things. One window, kept by the main window. Games without add-ons have none.
/// It also works with a file of such a game that is open on its own. Then the user says where the game is, which new add-ons
/// are made with, and where they go.
class AddOnWindow : public ToolWindow {
    Q_OBJECT
public:
    explicit AddOnWindow(const GameRegistry& games, QWidget* parent = nullptr);

    /// The game whose add-ons one can work on in this session, or null.
    [[nodiscard]] static const Game* gameOf(const GameRegistry& games, const Session* session);

    void setSession(std::shared_ptr<Session> session);
    /// Goes to the page that converts files, with these too: files, and folders with such files.
    void convert(const std::vector<std::filesystem::path>& places);
    /// Goes to a page: 0 the add-ons, 1 converting, 2 a new one, 3 the showroom.
    void showPage(int page);
    /// Shows this add-on in the showroom, in this colour (empty: its own).
    void showInShowroom(const std::filesystem::path& place, const QString& paint, const Reflections& reflections, PortraitKind kind);

signals:
    /// There is a new add-on at `path`. What it was made from may be gone.
    void changed(const std::filesystem::path& path, const std::filesystem::path& from);
    /// The user wants to see it in the main window.
    void showRequested(const std::filesystem::path& path);
    /// One of them has a backup now.
    void backedUp();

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
    /// `asFile`: a single file is the usual one of the two.
    [[nodiscard]] Form addForm(QWidget* page, QFormLayout* layout, bool asFile);
    [[nodiscard]] QWidget* buildInstall();
    /// Takes what is in the field as the game's folder, if it is one.
    void readInstall();

    void refreshList();
    void showList(const std::vector<AddOn>& addOns);
    void change(const std::filesystem::path& place);
    void chooseFolder();
    void chooseFile();
    void chooseConvertible();
    void removeConvertible();
    [[nodiscard]] bool isConvertible(const std::filesystem::path& file) const;
    /// What a new one can start as. It is read from the game when the page is first shown.
    void loadStarts();
    /// Puts an add-on that lies anywhere among them, and chooses it.
    void addStart(const std::filesystem::path& place);
    /// The line of one in the list. There is one of it afterwards.
    QTreeWidgetItem* addStartItem(const AddOnStart& start);
    [[nodiscard]] QString aboutStart(const QTreeWidgetItem* item) const;
    void chooseStart(QTreeWidgetItem* item);
    void chooseStartFolder();
    void chooseStartFile();
    void filterStarts(const QString& words);
    void updateButtons();
    /// What `form` says. Nothing: it can't be, and the user has been told.
    [[nodiscard]] std::optional<AddOnTarget> targetOf(const Form& form);
    /// Converts all files on the list. Those that are done leave it.
    void convertFiles();
    void create();
    /// What the buttons beside the result are for. Empty: nothing.
    void setMade(const std::filesystem::path& place);
    void showResult(const AddOnResult& result, const std::filesystem::path& from);
    void showResults(const std::vector<AddOnResult>& made, int failed);
    /// The add-on at `path` has another picture or sound (`what`).
    void showSaved(const std::filesystem::path& path, const QString& what);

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
    BusyOverlay* m_listBusy = nullptr;
    int m_listRound = 0; ///< Counts how often it is read: only the last one is shown.
    QLabel* m_aboutConverting = nullptr;
    FileList* m_files = nullptr;
    QPushButton* m_remove = nullptr;
    StyleField* m_style = nullptr;
    Form m_convertedForm;
    QPushButton* m_convert = nullptr;
    QLineEdit* m_name = nullptr;
    QLineEdit* m_search = nullptr;
    QTreeWidget* m_starts = nullptr;
    QLineEdit* m_startShown = nullptr; ///< Which one is chosen, and where that is.
    std::vector<AddOnStart> m_ownStarts; ///< Those of addStart(), which stay when the game is read again.
    QVariant m_chosenStart;              ///< Which one was chosen before that.
    Form m_newForm;
    StyleField* m_newStyle = nullptr;
    QPushButton* m_create = nullptr;
    ShowroomPage* m_showroom;
    QLabel* m_result;
    QPushButton* m_show;
    QPushButton* m_reveal;
};

} // namespace viewer::app
