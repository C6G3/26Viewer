#pragma once

#include "viewer/core/Error.hpp"

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace viewer::mcp {

/// One call of the tool "team". A job that is too much for one assistant is shared out: one leads, the others each
/// do one piece of work, at the same time where they can. How far it is follows from files in the job's folder, so
/// it doesn't get lost with any of them:
///
///     job.md              what is wanted and decided, in the leader's words
///     notes/<member>.md   what a member hands over; its first line is "done" or "stopped: why"
///     notes/times.txt     when work was given out and begun
///
/// Who can be in the team, what each waits for and has to deliver stands in the table "<game>/team"; a job of
/// another kind brings a team.csv of its own.
struct TeamCall {
    std::filesystem::path job{};    ///< The job's folder.
    std::string plan{};             ///< From the leader: what goes into job.md.
    std::vector<std::string> again{}; ///< From the leader: members that are to do their work once more.
    std::size_t most = 5;           ///< From the leader: how many can be at work at the same time.
    std::string member{};           ///< From a member: its name.
    std::string note{};             ///< From a member: what it hands over at the end.
};

/// The answer: for the leader what to start now and what is still open, for a member its task. `guides` is the
/// "agents" folder, `game` the short name of the game that is open ("gta5").
[[nodiscard]] Result<std::string> team(const std::filesystem::path& guides, std::string_view game,
                                       const TeamCall& call);

} // namespace viewer::mcp
