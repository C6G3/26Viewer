#pragma once

#include <QString>

#include <functional>
#include <optional>
#include <vector>

namespace viewer::app {

/// The folders that were open one after the other, for Back and Forward. They are kept as places (MainWindow::locationOf), which
/// outlive a refresh of the tree; those that are gone when it comes to them are passed over.
class History {
public:
    struct Place {
        QString folder;
        QString selected; ///< In it, when it was left.
    };
    enum class Way { Back, Forward };
    using IsThere = std::function<bool(const QString& folder)>;

    /// Another folder is open: what was ahead is forgotten.
    void enter(const QString& folder);
    /// What is selected in the open one.
    void setSelected(const QString& place);
    /// The next folder that way; empty when there is none.
    [[nodiscard]] std::optional<Place> next(Way way, const IsThere& isThere) const;
    /// Goes there.
    std::optional<Place> go(Way way, const IsThere& isThere);
    void clear();

private:
    [[nodiscard]] std::optional<std::size_t> find(Way way, const IsThere& isThere) const;

    std::vector<Place> m_places;
    std::size_t m_at = 0; ///< The open one, if there is any.
};

} // namespace viewer::app
