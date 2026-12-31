#include "History.hpp"

namespace viewer::app {

void History::enter(const QString& folder)
{
    constexpr std::size_t kMost = 200;
    if (!m_places.empty() && m_places[m_at].folder == folder)
        return;
    if (!m_places.empty())
        m_places.resize(m_at + 1);
    m_places.push_back({folder, {}});
    if (m_places.size() > kMost)
        m_places.erase(m_places.begin());
    m_at = m_places.size() - 1;
}

void History::setSelected(const QString& place)
{
    if (!m_places.empty())
        m_places[m_at].selected = place;
}

std::optional<std::size_t> History::find(Way way, const IsThere& isThere) const
{
    if (m_places.empty())
        return std::nullopt;
    // One that is open already is passed over, too: what lay between may be gone.
    const auto isGood = [&](std::size_t i) { return m_places[i].folder != m_places[m_at].folder && isThere(m_places[i].folder); };
    if (way == Way::Back) {
        for (std::size_t i = m_at; i-- > 0;)
            if (isGood(i))
                return i;
    } else {
        for (std::size_t i = m_at + 1; i < m_places.size(); ++i)
            if (isGood(i))
                return i;
    }
    return std::nullopt;
}

std::optional<History::Place> History::next(Way way, const IsThere& isThere) const
{
    const auto found = find(way, isThere);
    return found ? std::optional(m_places[*found]) : std::nullopt;
}

std::optional<History::Place> History::go(Way way, const IsThere& isThere)
{
    const auto found = find(way, isThere);
    if (!found)
        return std::nullopt;
    m_at = *found;
    return m_places[m_at];
}

void History::clear()
{
    m_places.clear();
    m_at = 0;
}

} // namespace viewer::app
