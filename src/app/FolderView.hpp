#pragma once

#include "viewer/core/Vfs.hpp"

#include <QList>
#include <QWidget>

#include <vector>

class QAction;
class QHBoxLayout;
class QLabel;
class QStackedWidget;
class QTreeView;

namespace viewer::app {

class BackupBanner;
class VfsFilterModel;
class VfsModel;

/// The right-hand folder list: shows what is
/// inside the folder or archive selected in the navigation tree. Double-click
/// (or Enter) emits `activated` — folders are entered, files previewed.
///
/// While a search filter is set, the list shows every matching file below the
/// current folder, grouped by subfolder.
class FolderView : public QWidget {
    Q_OBJECT
public:
    FolderView(VfsModel* model, QWidget* parent = nullptr);

    /// Shows the contents of `folder` (a container node, or null for nothing).
    void setFolder(const VfsNode* folder);
    [[nodiscard]] const VfsNode* folder() const noexcept { return m_folder; }
    /// Something in the open folder may have come, gone or changed: brings the header and an empty list up to date
    /// (the rows follow the model). The selection and the place in the list stay.
    void refresh();
    /// Puts buttons for these before the folder's name: back, forward and up.
    void addNavigation(const QList<QAction*>& actions);
    /// Puts a button for `action` into the corner next to the folder's name. It is there while the action is visible.
    void addHeaderButton(QAction* action, bool withText = false);
    /// Shown above the list while no folder is set.
    void setPlaceholder(const QString& title, const QString& text);

    void setFilterText(const QString& text);

    [[nodiscard]] std::vector<const VfsNode*> selectedNodes() const;
    [[nodiscard]] const VfsNode* nodeAt(const QPoint& viewportPos) const;
    /// Selects (and scrolls to) a node shown in the list.
    void selectNode(const VfsNode* node);
    void clearSelection();

    [[nodiscard]] QTreeView* view() const noexcept { return m_list; }
    [[nodiscard]] BackupBanner* banner() const noexcept { return m_banner; }

    [[nodiscard]] QByteArray saveHeaderState() const;
    void restoreHeaderState(const QByteArray& state);

signals:
    /// Double-click / Enter on an item.
    void activated(const VfsNode* node);
    /// The user picked a place in the path bar.
    void navigateRequested(const VfsNode* folder);
    void selectionChanged();
    void contextMenuRequested(const QPoint& globalPos);

private:
    void updateRoot();
    /// The tree has changed: what is searched for is looked up in it again.
    void searchAgain();
    void updateHeader();
    void showHeaderMenu(const QPoint& pos);
    [[nodiscard]] const VfsNode* nodeFromProxy(const QModelIndex& index) const;

    VfsModel* m_model;
    VfsFilterModel* m_proxy;
    const VfsNode* m_folder = nullptr;
    std::vector<const VfsNode*> m_crumbs; ///< Path-bar targets (link "N" → m_crumbs[N]).
    QString m_placeholderTitle;
    QString m_placeholderText;
    QByteArray m_headerState; ///< Column layout carried across model resets.

    QHBoxLayout* m_titleRow;
    QHBoxLayout* m_navigation;
    QLabel* m_title;
    QLabel* m_path;
    BackupBanner* m_banner;
    QStackedWidget* m_stack;
    QTreeView* m_list;
    QLabel* m_empty;
};

} // namespace viewer::app
