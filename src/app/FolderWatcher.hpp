#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

#include <filesystem>
#include <memory>
#include <set>
#include <vector>

namespace viewer::app {

/// Tells when some program changes files in a set of folders. It gathers what happens and speaks up once
/// nothing more did for a moment, so copying a thousand files is one change.
///
/// Windows does the watching: one request covers a folder with everything below it, however large. On other
/// systems nothing is ever reported, and View ▸ Refresh is the way.
class FolderWatcher : public QObject {
    Q_OBJECT
public:
    struct Folder {
        std::filesystem::path path;
        bool withSubfolders = true;
        bool operator==(const Folder&) const = default;
    };
    struct Changes {
        std::set<std::filesystem::path> folders; ///< Something right in them is new, gone or different.
        std::set<std::filesystem::path> lost;    ///< Watched folders where too much happened to keep track of.
    };

    explicit FolderWatcher(QObject* parent = nullptr);
    ~FolderWatcher() override;

    /// Watches these folders and no others.
    void watch(const std::vector<Folder>& folders);
    /// What happened since the last call.
    [[nodiscard]] Changes take();

signals:
    /// There is something to take().
    void changed();

private:
    struct Watch;
    void noteChange();

    std::vector<std::unique_ptr<Watch>> m_watches;
    Changes m_changes;
    QTimer m_quiet;        ///< Runs while more may follow.
    QElapsedTimer m_since; ///< Since the first change that wasn't reported yet.
};

} // namespace viewer::app
