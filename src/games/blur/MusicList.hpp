#pragma once

#include "viewer/core/Bytes.hpp"
#include "viewer/core/Error.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace viewer::games::blur {

/// The songs that a race plays: audio/dat/music_controller.dat, a sound graph like the others (AudioEntity.hpp).
///
/// Every song has a component that plays it, a place in the draw that picks the next one, a channel in the mixer, and its lines in
/// the scripts that start and stop it. Another song needs all of them, and one that goes leaves all of them. Two kinds are known: a
/// graph that draws every song by lot, as the game's own does, and one that goes through them in an order.
class MusicList {
public:
    /// The list in `graph` whose songs lie in `bank`; nothing when it has none, or one that is made in another way.
    [[nodiscard]] static std::optional<MusicList> read(ByteSpan graph, std::string_view bank);

    /// The names of the songs, in the order that the scripts count them.
    [[nodiscard]] const std::vector<std::string>& songs() const noexcept { return m_songs; }
    /// The numbers of the components that play them, in the same order.
    [[nodiscard]] const std::vector<std::size_t>& components() const noexcept { return m_components; }
    /// The graph with one more song at the end.
    [[nodiscard]] Result<ByteBuffer> withSong(std::string_view sound) const;
    /// The opposite: the graph without song `place`. Those behind it move up. A song that was put in and is taken out again leaves
    /// nothing behind.
    [[nodiscard]] Result<ByteBuffer> withoutSong(std::size_t place) const;

    /// With fewer it can't be told any more that these are the songs of a list.
    static constexpr std::size_t kFewest = 3;

private:
    ByteBuffer m_graph;
    std::string m_bank;
    std::vector<std::string> m_songs;
    std::vector<std::size_t> m_components;
};

} // namespace viewer::games::blur
