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
/// the scripts that start and stop it. Another song needs all of them. Two kinds are known: the game's own graph, which draws
/// every song by lot, and the one of Blur Map Builder, which goes through them in an order. docs/formats/blur.md has more.
class MusicList {
public:
    /// The list in `graph` whose songs lie in `bank`; nothing when it has none, or one that is made in another way.
    [[nodiscard]] static std::optional<MusicList> read(ByteSpan graph, std::string_view bank);

    /// The names of the songs, in the order that the scripts count them.
    [[nodiscard]] const std::vector<std::string>& songs() const noexcept { return m_songs; }
    /// The graph with one more song at the end.
    [[nodiscard]] Result<ByteBuffer> withSong(std::string_view sound) const;

private:
    ByteBuffer m_graph;
    std::string m_bank;
    std::vector<std::string> m_songs;
    std::vector<std::size_t> m_components; ///< Those that play them.
};

/// One line of the table in amax/plugins/musicctl/musicctl.lua. With this plugin of Blur Map Builder the game shows a song's
/// title, and goes on to the next one when the time in this table is over.
struct MusicTrack {
    std::uint32_t title = 0; ///< The number of a text in hud.loc.
    double seconds = 0;
    std::string more;        ///< Numbers of further lines of text, as they stand there: ", 186519999".
};
[[nodiscard]] std::optional<std::vector<MusicTrack>> readTracks(std::string_view plugin);
/// The plugin with another table in it.
[[nodiscard]] std::string withTracks(std::string_view plugin, std::span<const MusicTrack> tracks);

} // namespace viewer::games::blur
