#pragma once

#include "viewer/core/Bytes.hpp"
#include "viewer/core/Error.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/// How Blur's sound graphs name the sounds that they play.
///
/// A bank (.baf) is a shelf of sounds with names. They are played by the sound graphs (audio/dat/*.dat, see AudioEntity.hpp),
/// which name a bank and a sound in it, and audio/datbanklists.wbl says which banks each graph needs: exactly those it names.
/// Checked with the game's own files: all 3,720 names in its 365 graphs lead to a sound, and all 365 lines of the list are what
/// their graph names. Capitals make no difference. Players of mono sounds never have a stereo one, those of loops always a loop.
namespace viewer::games::blur {

/// A place in a graph that names a sound.
struct SoundPlayer {
    std::string name;       ///< Of the component: "InGameMusic00".
    std::string bank;       ///< "InGameMusic"
    std::string sound;      ///< "AtomicMoog"
    std::size_t bankAt = 0; ///< Where in the file these two stand…
    std::size_t soundAt = 0;
    std::size_t component = 0; ///< Its number in the graph.
    std::uint16_t channels = 0;
    bool isLooping = false;
};

/// All of a graph; a component with a table of sounds is there once for each.
Result<std::vector<SoundPlayer>> playersOf(ByteSpan graph);

/// Whether `written` in a graph (or, with ".baf", in the list) stands for the bank `bank`. Voices have a bank for each language:
/// "VoiceOverUI_[LNG]".
[[nodiscard]] bool isBankName(std::string_view written, std::string_view bank);
[[nodiscard]] bool isForAllLanguages(std::string_view written);

/// The graph with other names at some places (SoundPlayer::bankAt and soundAt).
Result<ByteBuffer> withNames(ByteSpan graph, const std::map<std::size_t, std::string>& names);
/// The graph without the texts that nothing in it names any more. (Those of the game name all of theirs.)
[[nodiscard]] ByteBuffer withoutUnusedNames(ByteSpan graph);

/// The list: "x.dat", in small letters -> the banks this graph needs, without ".baf".
[[nodiscard]] std::map<std::string, std::vector<std::string>> readBankList(ByteSpan list);

/// The list with the lines of these graphs ("X.dat" -> the graph, or nothing for one that is gone) as they should be. Nothing if
/// they are like that already.
std::optional<ByteBuffer> listFollowing(ByteSpan list, const std::map<std::string, std::optional<ByteBuffer>>& graphs);

/// The path of a file in an archive or an add-on ("audio/dat/x.dat"): is it a graph, or such a list?
[[nodiscard]] bool isGraphPath(std::string_view path);
[[nodiscard]] bool isListPath(std::string_view path);

} // namespace viewer::games::blur
