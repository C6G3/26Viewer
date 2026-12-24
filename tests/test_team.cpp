// The tool "team": who can start when, what a member is told, and what is asked of it at the end.

#include "TestUtil.hpp"

#include "Guides.hpp"
#include "Tables.hpp"
#include "Team.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <ranges>
#include <sstream>
#include <string>
#include <vector>

using namespace viewer;
using mcp::TeamCall;
namespace fs = std::filesystem;

namespace {

/// Guides with a team of six, and an empty folder for a job.
struct Workshop {
    test::TempDir folder{"team"};
    fs::path guides = folder.path / "agents";
    fs::path job = folder.path / "jobs" / "mycar";

    Workshop()
    {
        put(guides / "member.md", "---\nname: member\ndescription: How a member works.\n---\nHOW YOU WORK\n");
        put(guides / "gta5/reference/team.csv",
            "member,does,place,needs,guides,tables,delivers,tells,effort,leave_out\n"
            "donor,Chooses the vehicle to build on.,files,,\"gta5/donor, gta5/reference\",gta5/vehicles,stock\\vehicles.meta,"
            "which one and why,low,\n"
            "survey,Looks at the model.,blender,,gta5/optimise,,survey\\*.csv,,,\n"
            "thin,Thins it out.,blender,survey,,,,,,unless it has over 350000 triangles\n"
            "handling,Writes how it drives.,files,donor,,,pack\\data\\handling.meta,,,when the user wrote one\n"
            "shape,Cuts it into parts.,blender,\"donor, survey, thin\",,,out\\<name>.yft,,,\n"
            "install,Puts it into the game.,game,\"shape, handling, user\",,,,,,\n");
    }
    static void put(const fs::path& file, std::string_view text) { REQUIRE(writeFile(file, asBytes(text))); }
    /// Writes a file of the job and hands over.
    std::string deliver(const std::string& member, const std::string& file, const std::string& note)
    {
        if (!file.empty())
            put(job / file, "x");
        return say({.job = job, .member = member, .note = note});
    }
    std::string say(TeamCall call) const
    {
        const auto answer = mcp::team(guides, "gta5", call);
        return answer ? *answer : "ERROR: " + answer.error().message;
    }
    std::string plan(std::string text, std::vector<std::string> again = {}) const
    {
        return say({.job = job, .plan = std::move(text), .again = std::move(again)});
    }
    std::string lead() const { return say({.job = job}); }
};

bool has(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }

/// Makes a file older, as if it had been written a while ago.
void makeOlder(const fs::path& file, std::chrono::minutes by)
{
    fs::last_write_time(file, fs::last_write_time(file) - by);
}

/// The same for all that happened in a job so far.
void makeOlder(const Workshop& shop)
{
    for (const auto& note : fs::directory_iterator(shop.job / "notes"))
        if (note.path().extension() == ".md")
            makeOlder(note.path(), std::chrono::minutes(10));
    const fs::path times = shop.job / "notes" / "times.txt";
    const auto data = readFile(times);
    REQUIRE(data);
    std::istringstream lines(std::string(reinterpret_cast<const char*>(data->data()), data->size()));
    std::string shifted, line;
    while (std::getline(lines, line)) {
        const std::size_t blank = line.find(' ');
        shifted += std::to_string(std::stoll(line.substr(0, blank)) - 600) + line.substr(blank) + "\n";
    }
    Workshop::put(times, shifted);
}

} // namespace

TEST_CASE("Team: work is handed out side by side, and Blender to one at a time")
{
    Workshop shop;
    const std::string about = shop.say({});
    INFO(about);
    CHECK(has(about, "1. donor, survey (Blender)\n"));
    CHECK(has(about, "2. thin (Blender), handling\n"));
    CHECK(has(about, "Left out unless it has over 350000 triangles."));
    CHECK(has(shop.lead(), "ERROR: ")); // a job begins with a plan

    const std::string first = shop.plan("Name: mycar\nWish: a fast one\n");
    INFO(first);
    CHECK(has(first, "START NOW, all 2 at the same time"));
    CHECK(has(first, "- donor (files, effort low): Chooses the vehicle to build on.\n"));
    CHECK(has(first, "- survey (Blender): Looks at the model.\n"));
    CHECK(has(first, "Not in this team: thin, unless it has over 350000 triangles. If so, write \"With: thin\" into the plan\n"));
    CHECK(has(first, "Waiting for: handling (donor), shape (donor, survey), install (shape, handling, the user's yes)"));
    CHECK(fs::exists(shop.job / "job.md"));

    // The same question again gives nothing out twice.
    const std::string second = shop.lead();
    INFO(second);
    CHECK_FALSE(has(second, "START NOW"));
    CHECK(has(second, "At work: donor (given out, hasn't begun, under a minute), survey ("));
    CHECK(has(second, "Nobody to start now."));

    // The donor is chosen: handling can begin, shape still waits for the look at the model.
    CHECK(shop.deliver("donor", "stock/vehicles.meta", "done\nBuilt on: baller\nAsk: May the roof open?\nGuess: weighs 2100 kg")
              .starts_with("Noted."));
    const std::string third = shop.lead();
    INFO(third);
    CHECK(has(third, "START NOW. Each is"));
    CHECK(has(third, "- handling (files): "));
    CHECK(has(third, "Done: donor ("));
    CHECK(has(third, "- donor: May the roof open?\n"));
    CHECK_FALSE(has(third, "shape (files"));

    // An answer to the question ends it: the plan is newer than the note.
    makeOlder(shop.job / "notes/donor.md", std::chrono::minutes(5));
    CHECK_FALSE(has(shop.plan("Name: mycar\nWish: a fast one\nRoof: opens\n"), "FOR THE USER"));

    // No more at once than the leader can start.
    Workshop small;
    const std::string one = small.say({.job = small.job, .plan = "Name: a\n", .most = 1});
    CHECK(has(one, "START NOW. Each is"));
    CHECK(has(one, "survey (enough at work)"));
}

TEST_CASE("Team: a member gets its task with what the others found out, and has to deliver")
{
    Workshop shop;
    shop.plan("Name: mycar\nWish: a fast one\n");
    const std::string task = shop.say({.job = shop.job, .member = "Donor"});
    INFO(task);
    CHECK(has(task, "You are \"donor\" in a team"));
    CHECK(has(task, "guide(name=\"gta5/donor\") guide(name=\"gta5/reference\")"));
    CHECK(has(task, "stay out of it"));
    CHECK(has(task, "Your note must tell: which one and why"));
    CHECK(has(task, "Wish: a fast one"));
    CHECK(has(task, "HOW YOU WORK"));
    CHECK(has(shop.lead(), ", donor (under a minute)\n"));

    CHECK(has(shop.say({.job = shop.job, .member = "handling"}), "ERROR: handling can't begin yet, it waits for: donor"));
    CHECK(has(shop.say({.job = shop.job, .member = "nobody"}), "ERROR: 'nobody' isn't in this team: donor, survey"));

    // The end: a first line that says how it went, and the files.
    CHECK(has(shop.deliver("donor", "", "I took the baller"), "ERROR: the note's first line must be \"done\""));
    CHECK(has(shop.deliver("donor", "", "done\nBuilt on: baller"), "ERROR: not done yet, this isn't in the job's folder: stock"));
    CHECK(has(shop.deliver("donor", "", "done\n" + std::string(7000, 'x')), "ERROR: the note has 7005 characters"));
    CHECK(shop.deliver("donor", "stock/vehicles.meta", "done\nBuilt on: baller").starts_with("Noted."));
    CHECK(has(shop.deliver("survey", "", "done"), "ERROR: not done yet")); // survey\*.csv: any one will do
    CHECK(shop.deliver("survey", "survey/objects.csv", "# done\nSeven objects").starts_with("Noted."));

    const std::string shape = shop.say({.job = shop.job, .member = "shape"});
    INFO(shape);
    CHECK(has(shape, "It is yours alone until you hand over."));
    CHECK(has(shape, "--- donor\ndone\nBuilt on: baller"));
    CHECK(has(shape, "--- survey\n# done\nSeven objects"));
    CHECK(has(shape, "Deliver into the job's folder: out\\mycar.yft"));
}

TEST_CASE("Team: work that stopped, was done again or needs the user's yes")
{
    Workshop shop;
    shop.plan("Name: mycar\n");
    CHECK(shop.deliver("donor", "", "stopped: no vehicle with six doors\nAsk: May it have four?").starts_with("Noted."));
    const std::string stopped = shop.lead();
    INFO(stopped);
    CHECK(has(stopped, "STOPPED."));
    CHECK(has(stopped, "- donor: no vehicle with six doors\n"));
    CHECK(has(stopped, "handling (donor)"));

    // Again, with the answer in the plan: it sees what it wrote before.
    const std::string again = shop.plan("Name: mycar\nDoors: four\n", {"donor"});
    INFO(again);
    CHECK(has(again, "- donor (files, effort low)"));
    CHECK(has(shop.say({.job = shop.job, .member = "donor"}), "YOUR EARLIER NOTE"));
    CHECK(fs::exists(shop.job / "notes/earlier/job 1.md"));

    shop.deliver("donor", "stock/vehicles.meta", "done");
    shop.deliver("survey", "survey/objects.csv", "done");
    shop.lead();
    shop.say({.job = shop.job, .member = "handling"});
    shop.deliver("handling", "pack/data/handling.meta", "done");
    shop.say({.job = shop.job, .member = "shape"});
    shop.deliver("shape", "out/mycar.yft", "done");

    const std::string yes = shop.lead();
    INFO(yes);
    CHECK(has(yes, "Waiting for: install (the user's yes)"));
    CHECK(has(shop.say({.job = shop.job, .member = "install"}), "ERROR: install can't begin yet, it waits for: the user's yes"));
    CHECK(has(shop.plan("Name: mycar\nDoors: four\nYes: install (said so on Monday)\n"), "- install (the game's folder)"));
    CHECK(shop.deliver("install", "", "done\nMissing: nothing\nGuess: starts with the next restart").starts_with("Noted."));
    const std::string all = shop.lead();
    CHECK(has(all, "ALL DONE."));
    CHECK(has(all, "- install: starts with the next restart\n"));
    CHECK_FALSE(has(all, "What the guides and tables lacked")); // nothing

    // The donor is chosen anew: what was built on it is out of date, unless the plan says it doesn't matter.
    makeOlder(shop);
    shop.say({.job = shop.job, .again = {"donor"}});
    shop.deliver("donor", "", "done\nBuilt on: granger");
    const std::string old = shop.lead();
    INFO(old);
    CHECK(has(old, "OUT OF DATE"));
    CHECK(has(old, "- handling (built on an older donor)\n"));
    CHECK_FALSE(has(old, "ALL DONE"));
    CHECK(has(shop.plan("Name: mycar\nYes: install\nKeep: handling, shape, install\n"), "ALL DONE."));
}

TEST_CASE("Team: the plan chooses who takes part, and a job can bring a team of its own")
{
    Workshop shop;
    const std::string with = shop.plan("Name: mycar\nWith: thin\nLeft out: handling\n");
    INFO(with);
    CHECK(has(with, "thin (survey)"));
    CHECK(has(with, "Left out: handling"));
    CHECK(has(with, "install (shape, the user's yes)")); // it doesn't wait for one who isn't there
    CHECK_FALSE(has(with, "Not in this team"));
    CHECK(has(shop.plan("Team: donor, handling\n"), "Waiting for: handling (donor)"));
    CHECK(has(shop.plan("Team: donor, painter\n"), "ERROR: the plan (job.md) names 'painter', who isn't in the team. There are: donor"));

    Workshop own;
    own.put(own.job / "team.csv", "member,does,place,needs\nmap,Draws the map.,files,\nroads,Lays the roads.,files,map\n"
                                  "donor,Chooses a map.,files,\n");
    const std::string mixed = own.plan("Team: map, roads, donor\n");
    INFO(mixed);
    CHECK(has(mixed, "- map (files): Draws the map.\n"));
    CHECK(has(mixed, "- donor (files): Chooses a map.\n"));

    // A game we have no table for.
    CHECK(has(mcp::team(own.guides, "chess", {.job = own.folder.path / "jobs/other", .plan = "Name: x"}).error().message,
              "there is no team for chess"));
    own.put(own.folder.path / "jobs/bad/team.csv", "who,does\na,b\n");
    CHECK(has(mcp::team(own.guides, "chess", {.job = own.folder.path / "jobs/bad", .plan = "Name: x"}).error().message,
              "its columns must begin with member"));
}

TEST_CASE("The teams in the folder agents fit together")
{
    if (!fs::exists(VIEWER_AGENTS_DIR))
        SKIP("the folder agents isn't here");
    // Everybody can get their turn: nobody waits for himself or for each other, and nobody needs somebody unknown.
    for (const char* game : {"blur", "gta5"}) {
        const auto about = mcp::team(VIEWER_AGENTS_DIR, game, {});
        REQUIRE(about);
        INFO(*about);
        CHECK(has(*about, "side by side"));
        CHECK_FALSE(has(*about, "the table is wrong"));

        // The guides and tables they are sent to exist.
        const fs::path file = fs::path(VIEWER_AGENTS_DIR) / game / "reference/team.csv";
        const auto data = readFile(file);
        REQUIRE(data);
        const auto table = mcp::parseTable(game, std::string(reinterpret_cast<const char*>(data->data()), data->size()));
        REQUIRE(table);
        const auto namesIn = [&](const std::vector<std::string>& row, std::string_view column) {
            const auto at = std::ranges::find(table->columns, column) - table->columns.begin();
            std::vector<std::string> names;
            for (const auto part : std::views::split(row[static_cast<std::size_t>(at)], ','))
                if (std::string name(std::from_range, part | std::views::filter([](char c) { return c != ' '; })); !name.empty())
                    names.push_back(name);
            return names;
        };
        for (const auto& row : table->rows) {
            INFO(row.front());
            for (const std::string& guide : namesIn(row, "guides")) {
                INFO(guide);
                CHECK(mcp::guideText(VIEWER_AGENTS_DIR, guide));
            }
            for (const std::string& name : namesIn(row, "tables")) {
                INFO(name);
                CHECK(mcp::tableText(VIEWER_AGENTS_DIR, name, "", {}));
            }
        }
    }
}
