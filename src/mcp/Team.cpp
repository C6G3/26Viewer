// The tool "team": shares a job out among several assistants. It says what can be started now, gives each member
// its task, and lets nobody start before the files they need are there.

#include "Team.hpp"

#include "Guides.hpp"
#include "Place.hpp"
#include "Tables.hpp"

#include "viewer/core/FileTypes.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <format>
#include <fstream>
#include <map>
#include <optional>
#include <ranges>

namespace viewer::mcp {

namespace fs = std::filesystem;

namespace {

constexpr std::size_t kLongestNote = 6000; ///< Characters: every member that builds on it reads the whole note.
constexpr std::string_view kUser = "user"; ///< Among what a member needs: the user's yes.
constexpr std::string_view kSpace = " \t\r";

struct Member {
    std::string name, does, place, delivers, tells, effort;
    std::string leaveOut; ///< "when he tunes nothing", or "unless …" for one that only some jobs have.
    std::vector<std::string> needs, guides, tables;

    [[nodiscard]] bool onlySome() const { return toLower(leaveOut).starts_with("unless"); }
};

enum class State { Waiting, GivenOut, Working, Done, OutOfDate, Stopped };

struct Progress {
    State state = State::Waiting;
    std::time_t begun = 0, ended = 0;
    std::string why; ///< Why it stopped, or whose newer work it doesn't know yet.
};

struct Job {
    fs::path folder;
    std::string text;                                   ///< job.md
    std::string game, name;                             ///< Its lines "Game:" and "Name:".
    std::vector<std::string> only, with, without, yes, keep; ///< "Team:", "With:", "Left out:", "Yes:", "Keep:".
    std::vector<Member> members;                              ///< Those who take part, in the table's order.
    std::vector<Member> others;                               ///< Those only some jobs have, and this one hasn't.
};

std::string trimmed(std::string_view text)
{
    const std::size_t first = text.find_first_not_of(kSpace);
    if (first == std::string_view::npos)
        return {};
    return std::string(text.substr(first, text.find_last_not_of(kSpace) - first + 1));
}

/// "donor, parts" as its words, in small letters. What stands in brackets is a remark.
std::vector<std::string> namesOf(std::string_view list)
{
    std::vector<std::string> names;
    std::string word;
    int inside = 0;
    for (const char c : std::string(list) + ",") {
        inside += c == '(' ? 1 : 0;
        if (inside == 0 && (c == ',' || c == ';' || c == ' ')) {
            if (!word.empty())
                names.push_back(toLower(word));
            word.clear();
        } else if (inside == 0) {
            word += c;
        }
        inside -= c == ')' && inside > 0 ? 1 : 0;
    }
    return names;
}

bool isIn(const std::vector<std::string>& names, std::string_view name)
{
    return std::ranges::contains(names, name);
}

std::vector<std::string> linesOf(std::string_view text)
{
    std::vector<std::string> lines;
    for (const auto part : std::views::split(text, '\n'))
        lines.push_back(trimmed(std::string_view(part.begin(), part.end())));
    return lines;
}

/// The first line of a note that says something, without the marks of a heading in front of it.
std::string firstLine(std::string_view note)
{
    for (const std::string& line : linesOf(note))
        if (std::string text = trimmed(line.substr(std::min(line.find_first_not_of("#* "), line.size()))); !text.empty())
            return text;
    return {};
}

std::string textIn(const fs::path& file)
{
    const auto data = readFile(file);
    return data ? std::string(reinterpret_cast<const char*>(data->data()), data->size()) : std::string{};
}

std::time_t now() { return std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()); }

std::time_t writtenAt(const fs::path& file)
{
    std::error_code ec;
    const auto time = fs::last_write_time(file, ec);
    return ec ? 0 : std::chrono::system_clock::to_time_t(std::chrono::clock_cast<std::chrono::system_clock>(time));
}

std::string minutes(std::time_t seconds)
{
    return seconds < 60 ? std::string("under a minute") : std::format("{} min", (seconds + 30) / 60);
}

// ---- the files of a job ------------------------------------------------------------------------------------

fs::path noteFile(const Job& job, std::string_view member) { return job.folder / "notes" / (std::string(member) + ".md"); }

/// Moves a file that is about to be replaced to notes/earlier, so that nothing anybody wrote gets lost.
void setAside(const Job& job, const fs::path& file)
{
    std::error_code ec;
    if (!fs::exists(file, ec))
        return;
    const fs::path earlier = job.folder / "notes" / "earlier";
    fs::create_directories(earlier, ec);
    for (int number = 1; number < 1000; ++number) {
        const fs::path to = earlier / std::format("{} {}.md", utf8(file.stem()), number);
        if (fs::exists(to, ec))
            continue;
        static_cast<void>(moveTo(file, to));
        return;
    }
}

/// The newest note a member wrote before its work was given out again.
std::string earlierNote(const Job& job, std::string_view member)
{
    std::error_code ec;
    std::string text;
    for (int number = 1; number < 1000; ++number) {
        const fs::path file = job.folder / "notes" / "earlier" / std::format("{} {}.md", member, number);
        if (!fs::exists(file, ec))
            break;
        text = textIn(file);
    }
    return text;
}

/// Adds a line to notes/times.txt: "1798070400 handling begun (2026-12-24 02:40)".
void remember(const Job& job, std::string_view member, std::string_view what)
{
    const std::time_t time = now();
    char readable[32] = "";
    if (const std::tm* local = std::localtime(&time))
        std::strftime(readable, sizeof readable, "%Y-%m-%d %H:%M", local);
    std::error_code ec;
    fs::create_directories(job.folder / "notes", ec);
    std::ofstream(job.folder / "notes" / "times.txt", std::ios::app | std::ios::binary)
        << std::format("{} {} {} ({})\n", static_cast<long long>(time), member, what, readable);
}

/// When a member's work was last given out and begun; 0 = not since it was last given out again.
struct Times {
    std::time_t given = 0, begun = 0;
};
std::map<std::string, Times> timesOf(const Job& job)
{
    std::map<std::string, Times> times;
    for (const std::string& line : linesOf(textIn(job.folder / "notes" / "times.txt"))) {
        const auto words = namesOf(line);
        if (words.size() < 3)
            continue;
        Times& member = times[words[1]];
        const auto when = static_cast<std::time_t>(std::strtoll(words[0].c_str(), nullptr, 10));
        if (words[2] == "again")
            member = {};
        else
            (words[2] == "given" ? member.given : member.begun) = when;
    }
    return times;
}

// ---- who is in the team ------------------------------------------------------------------------------------

/// The rows of a team table as members; those that are known already are replaced.
Result<void> addMembers(std::vector<Member>& members, const std::string& name, const fs::path& file)
{
    const auto table = parseTable(name, textIn(file));
    if (!table)
        return std::unexpected(table.error());
    const auto column = [&](const std::vector<std::string>& row, std::string_view wanted) {
        const auto at = std::ranges::find(table->columns, wanted);
        return at == table->columns.end() ? std::string{} : row[static_cast<std::size_t>(at - table->columns.begin())];
    };
    if (table->columns.front() != "member" || !std::ranges::contains(table->columns, "does"))
        return fail(ErrorCode::InvalidFormat, "{}: its columns must begin with member and hold does (and as wanted "
                                              "place, needs, guides, tables, delivers, tells, effort, leave_out)",
                    name);
    for (const auto& row : table->rows) {
        Member member{toLower(row.front()), column(row, "does"), toLower(column(row, "place")), column(row, "delivers"),
                      column(row, "tells"), column(row, "effort"), column(row, "leave_out"),
                      namesOf(column(row, "needs")), namesOf(column(row, "guides")), namesOf(column(row, "tables"))};
        const auto known = std::ranges::find(members, member.name, &Member::name);
        if (known != members.end())
            *known = std::move(member);
        else
            members.push_back(std::move(member));
    }
    return {};
}

/// Reads the lines of job.md that mean something here.
void understand(Job& job)
{
    for (std::string line : linesOf(job.text)) {
        line.erase(0, std::min(line.find_first_not_of("-*# "), line.size()));
        const std::size_t colon = line.find(':');
        if (colon == std::string::npos)
            continue;
        const std::string word = toLower(trimmed(std::string_view(line).substr(0, colon)));
        const std::string value = trimmed(std::string_view(line).substr(colon + 1));
        const auto add = [&](std::vector<std::string>& to) { to.append_range(namesOf(value)); };
        if (word == "game")
            job.game = toLower(value);
        else if (word == "name")
            job.name = value.substr(0, value.find_first_of(" ,("));
        else if (word == "team")
            add(job.only);
        else if (word == "with")
            add(job.with);
        else if (word == "left out")
            add(job.without);
        else if (word == "yes")
            add(job.yes);
        else if (word == "keep")
            add(job.keep);
    }
}

Result<std::vector<Member>> everybody(const fs::path& guides, std::string_view game, const fs::path& job)
{
    std::vector<Member> members;
    std::error_code ec;
    if (const fs::path file = guides / pathOf(game) / "reference" / "team.csv"; !game.empty() && fs::exists(file, ec))
        if (auto ok = addMembers(members, std::string(game) + "/team", file); !ok)
            return std::unexpected(ok.error());
    if (const fs::path own = job / "team.csv"; !job.empty() && fs::exists(own, ec))
        if (auto ok = addMembers(members, "team.csv", own); !ok)
            return std::unexpected(ok.error());
    return members;
}

std::string joined(const std::vector<std::string>& names)
{
    std::string text;
    for (const std::string& name : names)
        text += (text.empty() ? "" : ", ") + name;
    return text;
}

std::string namesOf(const std::vector<Member>& members)
{
    std::string text;
    for (const Member& member : members)
        text += (text.empty() ? "" : ", ") + member.name;
    return text;
}

Result<Job> openJob(const fs::path& guides, std::string_view game, const fs::path& folder)
{
    Job job;
    job.folder = folder;
    job.text = textIn(folder / "job.md");
    understand(job);
    std::error_code ec;
    if (!fs::exists(guides / pathOf(job.game) / "reference" / "team.csv", ec))
        job.game.clear(); // the game was named in other words than ours: the opened one is meant
    auto members = everybody(guides, job.game.empty() ? game : std::string_view(job.game), folder);
    if (!members)
        return std::unexpected(members.error());
    if (members->empty())
        return fail(ErrorCode::NotFound,
                    "there is no team for {}. Write one: team.csv in the job's folder, with the columns member, does, "
                    "place, needs, guides, tables, delivers, tells (guide \"team\")",
                    job.game.empty() ? (game.empty() ? "a folder that is no known game" : std::string(game)) : job.game);
    for (const auto* list : {&job.only, &job.with, &job.without, &job.yes, &job.keep})
        for (const std::string& name : *list)
            if (!std::ranges::contains(*members, name, &Member::name))
                return fail(ErrorCode::NotFound, "the plan (job.md) names '{}', who isn't in the team. There are: {}", name,
                            namesOf(*members));
    for (Member& member : *members) {
        const bool wanted = isIn(job.with, member.name)
                            || (job.only.empty() ? !member.onlySome() : isIn(job.only, member.name));
        if (wanted && !isIn(job.without, member.name))
            job.members.push_back(std::move(member));
        else if (!wanted && member.onlySome())
            job.others.push_back(std::move(member));
    }
    return job;
}

// ---- how far it is -----------------------------------------------------------------------------------------

/// Everybody's progress. Done counts only as long as what it was built on is done too, and not newer.
class Progresses {
public:
    explicit Progresses(const Job& job) : m_job(job), m_times(timesOf(job)) {}

    const Progress& of(const std::string& name)
    {
        if (const auto known = m_known.find(name); known != m_known.end())
            return known->second;
        const Member& member = *std::ranges::find(m_job.members, name, &Member::name);
        Progress& progress = m_known[name]; // there from here on: members that wait for each other end here
        const Times times = m_times[name];
        progress.begun = times.begun ? times.begun : times.given;
        const fs::path file = noteFile(m_job, name);
        const std::string first = firstLine(textIn(file));
        if (toLower(first).starts_with("done")) {
            Progress found{State::Done, progress.begun, writtenAt(file), {}};
            for (const std::string& need : needsOf(member)) {
                const Progress& other = of(need);
                if (isIn(m_job.keep, name))
                    break;
                if (other.state != State::Done || other.ended > (found.begun ? found.begun : found.ended)) {
                    found.state = State::OutOfDate;
                    found.why = need;
                    break;
                }
            }
            m_known[name] = found;
        } else if (toLower(first).starts_with("stopped")) {
            progress.state = State::Stopped;
            progress.ended = writtenAt(file);
            progress.why = trimmed(std::string_view(first).substr(std::min(first.find_first_of(":-") + 1, first.size())));
        } else if (times.begun || !first.empty()) {
            progress.state = State::Working;
        } else if (times.given) {
            progress.state = State::GivenOut;
        }
        return m_known[name];
    }

    /// What a member still waits for.
    std::vector<std::string> open(const Member& member)
    {
        std::vector<std::string> waiting;
        for (const std::string& need : needsOf(member))
            if (of(need).state != State::Done)
                waiting.push_back(need);
        if (isIn(member.needs, kUser) && !isIn(m_job.yes, member.name))
            waiting.push_back("the user's yes");
        return waiting;
    }

private:
    /// Those it needs who take part in this job.
    std::vector<std::string> needsOf(const Member& member) const
    {
        std::vector<std::string> needs;
        for (const std::string& need : member.needs)
            if (std::ranges::contains(m_job.members, need, &Member::name))
                needs.push_back(need);
        return needs;
    }

    const Job& m_job;
    std::map<std::string, Times> m_times;
    std::map<std::string, Progress> m_known;
};

/// Only one member at a time can be in there: they would undo each other's work.
bool onlyOne(std::string_view place) { return place == "blender" || place == "game"; }

std::string placeWords(std::string_view place)
{
    if (place == "blender")
        return "Blender";
    if (place == "game")
        return "the game's folder";
    return place == "web" ? "the web" : "files";
}

/// Lines of the notes that begin with a word such as "Ask:", with who wrote them, unless they say that there is
/// nothing. Only of notes written after `since`.
std::string linesWith(const Job& job, std::string_view word, std::time_t since = 0)
{
    std::string out;
    for (const Member& member : job.members) {
        const fs::path file = noteFile(job, member.name);
        if (writtenAt(file) < since)
            continue;
        for (std::string line : linesOf(textIn(file))) {
            line.erase(0, std::min(line.find_first_not_of("-*# "), line.size()));
            if (!toLower(line).starts_with(word))
                continue;
            const std::string says = trimmed(std::string_view(line).substr(word.size()));
            if (const std::string small = toLower(says); !small.empty() && !small.starts_with("nothing") && !small.starts_with("none"))
                out += std::format("- {}: {}\n", member.name, says);
        }
    }
    return out;
}

// ---- what the leader is told -------------------------------------------------------------------------------

/// The members in the order they can work: first those who wait for nobody, then those who wait for them…
std::string inTurns(const std::vector<Member>& members)
{
    std::string out;
    std::vector<std::string> done;
    while (done.size() < members.size()) {
        std::vector<std::string> next;
        std::string line;
        for (const Member& member : members) {
            const bool ready = std::ranges::all_of(member.needs, [&](const std::string& need) {
                return isIn(done, need) || !std::ranges::contains(members, need, &Member::name);
            });
            if (!ready || isIn(done, member.name))
                continue;
            next.push_back(member.name);
            line += std::format("{}{}{}", line.empty() ? "" : ", ", member.name, onlyOne(member.place) ? std::format(" ({})", placeWords(member.place)) : "");
        }
        if (next.empty())
            return out + "  (the others wait for each other: the table is wrong)\n";
        out += std::format("  {}. {}\n", std::ranges::count(out, '\n') + 1, line);
        done.append_range(next);
    }
    return out;
}

Result<std::string> about(const fs::path& guides, std::string_view game)
{
    auto members = everybody(guides, game, {});
    if (!members)
        return std::unexpected(members.error());
    std::string out = "A modding job is done by a team: you lead and talk to the user, other assistants do the work, as "
                      "many as possible at the same time. The guide \"team\" says how to lead.\n\n";
    if (!members->empty()) {
        out += std::format("The team for {} (table {}/team), in the order they can work. Members in one line work side by "
                           "side; in Blender one at a time:\n{}\n",
                           game, game, inTurns(*members));
        for (const Member& member : *members)
            out += std::format("- {}: {}{}\n", member.name, member.does,
                               member.leaveOut.empty() ? "" : " Left out " + member.leaveOut + ".");
        out += "\n";
    }
    return out + "Begin: team(job = \"<a new folder outside the game>\", plan = \"Name: mycar\\nWish: …\\nSource: "
                 "…\\nLeft out: …\"). The plan is kept there as job.md; the answer says whom to start.";
}

Result<std::string> forLeader(Job& job, const TeamCall& call)
{
    for (const std::string& name : call.again) {
        if (!std::ranges::contains(job.members, name, &Member::name))
            return fail(ErrorCode::NotFound, "'{}' isn't in this team: {}", name, namesOf(job.members));
        setAside(job, noteFile(job, name));
        remember(job, name, "again");
    }

    Progresses progresses(job);
    std::map<State, std::vector<const Member*>> in;
    for (const Member& member : job.members)
        in[progresses.of(member.name).state].push_back(&member);

    std::size_t busy = in[State::GivenOut].size() + in[State::Working].size();
    std::vector<std::string> taken; // places that only one can be in
    for (const State state : {State::GivenOut, State::Working})
        for (const Member* member : in[state])
            if (onlyOne(member->place))
                taken.push_back(member->place);
    std::string start, waiting;
    std::size_t given = 0;
    for (const Member* member : in[State::Waiting]) {
        const std::vector<std::string> open = progresses.open(*member);
        const bool noRoom = onlyOne(member->place) && isIn(taken, member->place);
        if (!open.empty() || noRoom || busy >= call.most) {
            waiting += std::format("{}{} ({})", waiting.empty() ? "" : ", ", member->name,
                                   !open.empty() ? joined(open)
                                   : noRoom      ? placeWords(member->place) + " is taken"
                                                 : "enough at work");
            continue;
        }
        if (onlyOne(member->place))
            taken.push_back(member->place);
        ++busy;
        ++given;
        remember(job, member->name, "given");
        start += std::format("- {} ({}{}): {}\n", member->name, placeWords(member->place),
                             member->effort.empty() ? "" : ", effort " + member->effort, member->does);
    }

    const std::time_t time = now();
    const std::string folder = utf8(job.folder);
    std::string out = std::format("The team for {}\n\n", folder);
    if (given > 0)
        out += std::format("START NOW{}. Each is a new assistant (a subagent) and gets only this, with its name put in:\n"
                           "  You are \"<name>\" in the team for {}. Call 26viewer's tool team with job \"{}\" and "
                           "member \"<name>\", then do what it says.\n{}\n",
                           given > 1 ? std::format(", all {} at the same time", given) : "", folder, folder, start);
    std::string atWork;
    for (const State state : {State::GivenOut, State::Working})
        for (const Member* member : in[state]) {
            const Progress& progress = progresses.of(member->name);
            atWork += std::format("{}{} ({}{})", atWork.empty() ? "" : ", ", member->name,
                                  state == State::GivenOut ? "given out, hasn't begun, " : "",
                                  progress.begun ? minutes(time - progress.begun) : "no time known");
        }
    if (!atWork.empty())
        out += std::format("At work: {}\n", atWork);
    if (!waiting.empty())
        out += std::format("Waiting for: {}\n", waiting);
    std::string finished;
    for (const Member* member : in[State::Done]) {
        const Progress& progress = progresses.of(member->name);
        finished += std::format("{}{}{}", finished.empty() ? "" : ", ", member->name,
                                progress.begun ? std::format(" ({})", minutes(progress.ended - progress.begun)) : "");
    }
    if (!finished.empty())
        out += std::format("Done: {}\n", finished);
    if (!job.without.empty())
        out += std::format("Left out: {}\n", joined(job.without));
    if (!call.plan.empty())
        for (const Member& member : job.others)
            out += std::format("Not in this team: {}, {}. If so, write \"With: {}\" into the plan\n", member.name,
                               member.leaveOut, member.name);
    if (!in[State::Stopped].empty()) {
        out += "\nSTOPPED. Clear up why, write it into the plan, then give the work out again (again = [\"<name>\"]):\n";
        for (const Member* member : in[State::Stopped])
            out += std::format("- {}: {}\n", member->name, progresses.of(member->name).why);
    }
    if (!in[State::OutOfDate].empty()) {
        out += "\nOUT OF DATE, because what they built on was done again later. Give them out again, or write \"Keep: "
               "<name>\" into the plan when it changes nothing for them:\n";
        for (const Member* member : in[State::OutOfDate])
            out += std::format("- {} (built on an older {})\n", member->name, progresses.of(member->name).why);
    }
    if (const std::string questions = linesWith(job, "ask:", writtenAt(job.folder / "job.md")); !questions.empty())
        out += "\nFOR THE USER. Ask all of it in one message; the others go on meanwhile. Put the answers into the "
               "plan:\n"
               + questions;

    if (in[State::Done].size() == job.members.size()) {
        out += "\nALL DONE. Tell the user what was made, what was checked and what only he can try.\n";
        if (const std::string guesses = linesWith(job, "guess:"); !guesses.empty())
            out += "Guesses that somebody should look at:\n" + guesses;
        if (const std::string missing = linesWith(job, "missing:"); !missing.empty())
            out += "What the guides and tables lacked. Offer the user to add it, the next job starts from them:\n" + missing;
    } else if (given == 0 && in[State::Stopped].empty() && in[State::OutOfDate].empty() && !atWork.empty()) {
        out += "\nNobody to start now. Wait until one of them reports, then call team again.\n";
    } else if (given > 0) {
        out += "\nThen wait. Call team again as soon as one of them reports, not only when all have.\n";
    }
    return out;
}

// ---- what a member is told ---------------------------------------------------------------------------------

/// The files a member has to deliver, with the mod's name put in.
std::vector<fs::path> deliveries(const Job& job, const Member& member)
{
    std::vector<fs::path> files;
    for (const auto part : std::views::split(member.delivers, ';')) {
        std::string file = trimmed(std::string_view(part.begin(), part.end()));
        for (std::size_t at = 0; (at = file.find("<name>", at)) != std::string::npos; at += job.name.size())
            file.replace(at, 6, job.name);
        if (!file.empty())
            files.push_back(pathOf(file).make_preferred());
    }
    return files;
}

/// Whether a file is there and holds something. A * in its name stands for anything.
bool isThere(const fs::path& file)
{
    std::error_code ec;
    if (!utf8(file.filename()).contains('*'))
        return fs::is_directory(file, ec) ? !fs::is_empty(file, ec) : fs::exists(file, ec) && fs::file_size(file, ec) > 0;
    for (fs::directory_iterator it(file.parent_path(), ec), end; !ec && it != end; it.increment(ec)) {
        const std::string pattern = utf8(file.filename()), name = utf8(it->path().filename());
        if (passes(name, pattern) && toLower(name).starts_with(toLower(pattern.substr(0, pattern.find('*')))))
            return true;
    }
    return false;
}

Result<std::string> handOver(const Job& job, const Member& member, const std::string& note)
{
    const std::string first = toLower(firstLine(note));
    const bool done = first.starts_with("done");
    if (!done && !first.starts_with("stopped"))
        return fail(ErrorCode::InvalidFormat, "the note's first line must be \"done\", or \"stopped: \" and why");
    if (note.size() > kLongestNote)
        return fail(ErrorCode::InvalidFormat, "the note has {} characters, {} at most: others have to read all of it. "
                                              "Put long lists into a file and name it",
                    note.size(), kLongestNote);
    if (done) {
        std::string missing;
        for (const fs::path& file : deliveries(job, member))
            if (!isThere(job.folder / file))
                missing += (missing.empty() ? "" : ", ") + utf8(file);
        if (!missing.empty())
            return fail(ErrorCode::NotFound, "not done yet, this isn't in the job's folder: {}. Deliver it, or hand over "
                                             "\"stopped: \" and why",
                        missing);
    }
    if (auto ok = writeFile(noteFile(job, member.name), asBytes(note)); !ok)
        return std::unexpected(ok.error());
    return std::string("Noted. Your work ends here. Tell the leader in at most five lines: done or stopped, and what he "
                       "has to know or decide.");
}

Result<std::string> forMember(const fs::path& guides, const Job& job, const Member& member)
{
    Progresses progresses(job);
    if (const std::vector<std::string> open = progresses.open(member); !open.empty())
        return fail(ErrorCode::Unsupported, "{} can't begin yet, it waits for: {}", member.name, joined(open));
    if (const Times times = timesOf(job)[member.name]; times.begun == 0)
        remember(job, member.name, "begun");

    std::string out = std::format("You are \"{}\" in a team of assistants that makes a mod. Another one leads and talks "
                                  "to the user; you do one piece of the work.\n\nYOUR WORK\n{}\n",
                                  member.name, member.does);
    if (member.place == "blender")
        out += "Where: the user's open Blender. It is yours alone until you hand over.\n";
    else
        out += std::format("Where: {}. Somebody else may be in Blender: stay out of it.\n", placeWords(member.place));
    if (!member.guides.empty()) {
        out += "Read first, in this order:";
        for (const std::string& name : member.guides)
            out += std::format(" guide(name=\"{}\")", name);
        out += "\n";
    }
    if (!member.tables.empty())
        out += std::format("Look up in the tables (reference): {}\n", joined(member.tables));
    std::string files;
    for (const fs::path& file : deliveries(job, member))
        files += (files.empty() ? "" : ", ") + utf8(file);
    if (!files.empty())
        out += std::format("Deliver into the job's folder: {}\n", files);
    if (!member.tells.empty())
        out += std::format("Your note must tell: {}\n", member.tells);
    out += std::format("\nTHE JOB, job.md in {}\n{}\n", utf8(job.folder), job.text);
    std::string others;
    for (const std::string& need : member.needs)
        if (std::ranges::contains(job.members, need, &Member::name))
            others += std::format("--- {}\n{}\n", need, textIn(noteFile(job, need)));
    if (!others.empty())
        out += "\nWHAT THE OTHERS HANDED OVER TO YOU\n" + others;
    if (const std::string earlier = earlierNote(job, member.name); !earlier.empty())
        out += "\nYOUR EARLIER NOTE: this work was done before and is to be done again, see the job for why\n" + earlier
               + "\n";
    if (const auto how = guideText(guides, "member"))
        out += "\n" + *how;
    return out;
}

} // namespace

Result<std::string> team(const fs::path& guides, std::string_view game, const TeamCall& call)
{
    if (call.job.empty())
        return about(guides, game);
    std::error_code ec;
    if (!call.plan.empty()) {
        Job old;
        old.folder = call.job;
        fs::create_directories(call.job / "notes", ec);
        if (textIn(call.job / "job.md") != call.plan) {
            setAside(old, call.job / "job.md");
            if (auto ok = writeFile(call.job / "job.md", asBytes(call.plan)); !ok)
                return std::unexpected(ok.error());
        }
    }
    if (!fs::exists(call.job / "job.md", ec))
        return fail(ErrorCode::NotFound,
                    "{} has no job.md yet. The leader begins with plan: a few lines that say what is wanted and decided, "
                    "for example \"Name: mycar\", \"Wish: …\", \"Source: …\", \"Left out: tuning\"",
                    utf8(call.job));
    auto job = openJob(guides, game, call.job);
    if (!job)
        return std::unexpected(job.error());
    if (call.member.empty())
        return forLeader(*job, call);
    const auto member = std::ranges::find(job->members, toLower(call.member), &Member::name);
    if (member == job->members.end())
        return fail(ErrorCode::NotFound, "'{}' isn't in this team: {}", call.member, namesOf(job->members));
    return call.note.empty() ? forMember(guides, *job, *member) : handOver(*job, *member, call.note);
}

} // namespace viewer::mcp
