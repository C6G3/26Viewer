#include "TestUtil.hpp"

#include "McpServer.hpp"
#include "ModelTools.hpp"
#include "viewer/core/Image.hpp"
#include "viewer/core/Json.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <filesystem>
#include <format>
#include <limits>
#include <optional>
#include <random>
#include <ranges>
#include <set>
#include <sstream>
#include <string>

using namespace viewer;
namespace fs = std::filesystem;

TEST_CASE("JSON: read and written back")
{
    auto v = json::parse(R"( {"a": [1, 2.5, -3e2, true, false, null], "b": "x\"y\\z\né🚗", "c": {}} )");
    REQUIRE(v);
    CHECK(v->isObject());
    CHECK((*v)["a"].asArray().size() == 6);
    CHECK((*v)["a"].asArray()[1].asNumber() == 2.5);
    CHECK((*v)["a"].asArray()[2].asNumber() == -300);
    CHECK((*v)["a"].asArray()[5].isNull());
    CHECK((*v)["b"].asString() == "x\"y\\z\n\xC3\xA9\xF0\x9F\x9A\x97");
    CHECK((*v)["missing"].isNull());
    CHECK(json::write(*v) == R"({"a":[1,2.5,-300,true,false,null],"b":"x\"y\\z\n)"
                             "\xC3\xA9\xF0\x9F\x9A\x97"
                             R"(","c":{}})");
    for (const char* bad : {"", "{", "[1,]", "{\"a\" 1}", "\"open", "01x", "[1] 2", "{\"a\":\"\x01\"}"}) {
        INFO(bad);
        CHECK_FALSE(json::parse(bad));
    }
    json::Value o;
    o.set("id", 7);
    o.set("id", 8); // replaced, not added
    CHECK(json::write(o) == R"({"id":8})");
    // Names in game files can be anything; what isn't UTF-8 is marked.
    CHECK(json::write(json::Value("caf\xE9 \xC3\xA9 \xC3")) == "\"caf\xEF\xBF\xBD \xC3\xA9 \xEF\xBF\xBD\"");
}

namespace {

/// A folder with a text file and a nested one, removed afterwards.
struct Folder {
    fs::path path = fs::temp_directory_path() / std::format("26viewer_test_mcp_{}", std::random_device{}());
    Folder()
    {
        fs::remove_all(path);
        fs::create_directories(path / "data" / "deep");
        (void)writeFile(path / "data" / "notes.txt", asBytes(std::string_view("first line\nthe Viper ACR\nlast\n")));
        (void)writeFile(path / "data" / "deep" / "more.ini", asBytes(std::string_view("[car]\nname=Viper\n")));
    }
    ~Folder() { fs::remove_all(path); }
};

json::Value call(mcp::Server& server, int id, std::string_view method, json::Value params = {})
{
    json::Value request;
    request.set("jsonrpc", "2.0");
    request.set("id", id);
    request.set("method", method);
    if (!params.isNull())
        request.set("params", std::move(params));
    const auto reply = server.handle(json::write(request));
    REQUIRE(reply);
    CHECK(reply->find('\n') == std::string::npos); // one message per line
    auto parsed = json::parse(*reply);
    REQUIRE(parsed);
    CHECK((*parsed)["id"].asNumber() == id);
    return *parsed;
}

/// A tool's text, and whether it is an error.
std::pair<std::string, bool> tool(mcp::Server& server, std::string_view name, json::Value arguments = json::Object{})
{
    json::Value params;
    params.set("name", name);
    params.set("arguments", std::move(arguments));
    const json::Value r = call(server, 9, "tools/call", std::move(params));
    const json::Value& result = r["result"];
    return {result["content"].asArray().at(0)["text"].asString(), result["isError"].asBool()};
}

} // namespace

TEST_CASE("MCP server: handshake, tools and reading files")
{
    Folder folder;
    mcp::Server server({folder.path, false, "1.2.3"});

    json::Value init;
    init.set("protocolVersion", "2025-03-26");
    const json::Value hello = call(server, 1, "initialize", init);
    CHECK(hello["result"]["protocolVersion"].asString() == "2025-03-26");
    CHECK(hello["result"]["serverInfo"]["version"].asString() == "1.2.3");
    CHECK(hello["result"]["capabilities"]["tools"].isObject());
    init.set("protocolVersion", "1999-01-01"); // unknown: the newest one offered
    CHECK(call(server, 1, "initialize", init)["result"]["protocolVersion"].asString() == "2025-06-18");
    CHECK_FALSE(server.handle(R"({"jsonrpc":"2.0","method":"notifications/initialized"})"));
    CHECK(call(server, 2, "ping")["result"].isObject());
    CHECK(call(server, 3, "no/such")["error"]["code"].asNumber() == -32601);
    CHECK(json::parse(*server.handle("{oops")).value()["error"]["code"].asNumber() == -32700);

    // Read-only: no tool that writes is offered.
    std::vector<std::string> names;
    for (const json::Value& t : call(server, 4, "tools/list")["result"]["tools"].asArray()) {
        names.push_back(t["name"].asString());
        CHECK(t["inputSchema"]["type"].asString() == "object");
        CHECK(t["annotations"]["readOnlyHint"].asBool());
    }
    CHECK(std::ranges::find(names, "read_file") != names.end());
    CHECK(std::ranges::find(names, "edit_text") == names.end());

    auto [listing, listError] = tool(server, "list_files", json::Object{{"filter", ".txt"}});
    CHECK_FALSE(listError);
    CHECK(listing.find("data/notes.txt") != std::string::npos);
    CHECK(listing.find("more.ini") == std::string::npos);
    CHECK(tool(server, "list_files", json::Object{{"filter", "deep*.INI"}}).first.starts_with("1 file(s)"));
    CHECK(tool(server, "list_files", json::Object{{"filter", "*.ini*deep"}}).first.starts_with("0 file(s)"));
    // The end of a folder's path is enough as well.
    CHECK(tool(server, "list_files", json::Object{{"folder", "deep"}}).first.starts_with("1 file(s)"));
    CHECK(tool(server, "list_files", json::Object{{"folder", "nowhere"}}).first.starts_with("no file or folder"));

    auto [text, readError] = tool(server, "read_file", json::Object{{"path", "notes.txt"}, {"start_line", 2}});
    CHECK_FALSE(readError);
    CHECK(text.find("     2| the Viper ACR") != std::string::npos);
    CHECK(text.find("first line") == std::string::npos);

    auto [found, searchError] = tool(server, "search_text", json::Object{{"query", "viper"}});
    CHECK_FALSE(searchError);
    CHECK(found.find("data/notes.txt:2: the Viper ACR") != std::string::npos);
    CHECK(found.find("data/deep/more.ini:2: name=Viper") != std::string::npos);

    auto [missing, missingError] = tool(server, "read_file", json::Object{{"path", "nothing.txt"}});
    CHECK(missingError);
    CHECK(missing.find("no file") != std::string::npos);
    CHECK(call(server, 5, "tools/call", json::Object{{"name", "edit_text"}})["error"]["code"].asNumber() == -32602);
}

TEST_CASE("MCP server: a long file comes in pieces that follow on from each other")
{
    Folder folder;
    std::string lines;
    for (int i = 1; i <= 3000; ++i)
        lines += std::format("value {} = {}\n", i, std::string(60, 'x'));
    (void)writeFile(folder.path / "long.txt", asBytes(lines));
    mcp::Server server({folder.path, false, "1"});

    std::size_t next = 1;
    int answers = 0;
    while (next != 0 && answers < 20) {
        const auto [text, isError] = tool(
            server, "read_file", json::Object{{"path", "long.txt"}, {"start_line", next}, {"max_lines", 2000}});
        REQUIRE_FALSE(isError);
        ++answers;
        CHECK(text.find("cut short") == std::string::npos);
        // The heading names the lines that are really there, and where to go on.
        const std::size_t last = std::stoul(text.substr(text.find(std::format("lines {}-", next)) + 7 + std::to_string(next).size()));
        CHECK(text.find(std::format("\n{:>6}| value {} =", next, next)) != std::string::npos);
        CHECK(text.find(std::format("\n{:>6}| {}", last, last <= 3000 ? std::format("value {} =", last) : "")) != std::string::npos);
        CHECK(text.find(std::format("\n{:>6}| ", last + 1)) == std::string::npos);
        const std::size_t more = text.find("go on with start_line ");
        next = more == std::string::npos ? 0 : std::stoul(text.substr(more + 22));
        CHECK((next == 0 || next == last + 1));
    }
    CHECK(answers == 5); // about 245,000 characters, at most 59,000 at a time

    const auto [beyond, beyondError] = tool(server, "read_file", json::Object{{"path", "long.txt"}, {"start_line", 9999}});
    CHECK(beyondError);
    CHECK(beyond.find("only 3001 lines") != std::string::npos);
}

TEST_CASE("MCP server: says what is wrong with a call instead of ignoring it")
{
    Folder folder;
    mcp::Server server({folder.path, false, "1"});
    const auto problem = [&](std::string_view name, json::Object arguments) {
        const auto [text, isError] = tool(server, name, std::move(arguments));
        return isError ? text : "no error: " + text;
    };
    CHECK(problem("read_file", {{"path", "notes.txt"}, {"line", 2}})
          == "there is no argument 'line' here; there are: path, start_line, max_lines, other_folder");
    CHECK(problem("read_file", {{"path", "notes.txt"}, {"start_line", "2"}})
          == "start_line: a number (without quotes) was expected");
    CHECK(problem("read_file", {}) == "path is missing");
    CHECK(problem("read_file", {{"path", json::Array{"notes.txt"}}}) == "path: a text was expected");
    CHECK_FALSE(tool(server, "read_file", json::Object{{"path", "notes.txt"}, {"start_line", nullptr}}).second);

    // A list may be given as one text; it must not be taken for "everything".
    const fs::path out = folder.path / "out";
    const std::string outDir(reinterpret_cast<const char*>(out.u8string().c_str()));
    CHECK(tool(server, "extract", json::Object{{"out_dir", outDir}, {"paths", "data/notes.txt"}})
              .first.starts_with("extracted 1 file(s)"));
    CHECK(fs::exists(out / "data" / "notes.txt"));
    CHECK_FALSE(fs::exists(out / "data" / "deep"));
    CHECK(problem("extract", {{"out_dir", outDir}, {"paths", 3}}) == "paths: a list [ … ] was expected");
    const json::Array twice{"data/notes.txt", "data/deep/more.ini", "data/notes.txt"};
    CHECK(tool(server, "extract", json::Object{{"out_dir", outDir}, {"paths", twice}, {"flat", true}})
              .first.starts_with("extracted 2 file(s)"));
    CHECK(fs::exists(out / "more.ini"));
}

TEST_CASE("MCP server: an edit says when there is no backup, and never makes one")
{
    Folder folder;
    mcp::Server server({folder.path, true, "1"});
    const fs::path file = folder.path / "data" / "notes.txt";

    auto [done, doneError] = tool(server, "edit_text", json::Object{{"path", "data/notes.txt"}, {"find", "Viper ACR"}, {"replace", "My Car"}});
    INFO(done);
    CHECK_FALSE(doneError);
    CHECK(done.find("line 2") != std::string::npos);
    CHECK(done.contains("note: notes.txt has no backup"));
    CHECK(findBackup(file, folder.path).empty());
    const ByteBuffer now = readFile(file).value();
    CHECK(std::string(reinterpret_cast<const char*>(now.data()), now.size()) == "first line\nthe My Car\nlast\n");

    auto [folderOnly, folderError] = tool(server, "backup", json::Object{{"path", "data"}});
    CHECK(folderError);
    CHECK(folderOnly.find("'data' is a folder") != std::string::npos);
    CHECK_FALSE(tool(server, "backup", json::Object{{"path", "data/notes.txt"}}).second);
    CHECK(fs::exists(findBackup(file, folder.path)));
    CHECK_FALSE(tool(server, "edit_text", json::Object{{"path", "data/notes.txt"}, {"find", "My Car"}, {"replace", "Your Car"}}).first.contains("no backup"));

    // Text that occurs twice must be pinned down (or `all`).
    auto [twice, twiceError] =
        tool(server, "edit_text", json::Object{{"path", "data/notes.txt"}, {"find", "l"}, {"replace", "L"}});
    CHECK(twiceError);
    CHECK(twice.find("places") != std::string::npos);
}

TEST_CASE("MCP server: changes several values of one record in one go")
{
    Folder folder;
    const fs::path file = folder.path / "cars.txt";
    const std::string cars = "car A {\n  mass = 1000\n  gears = 5\n}\ncar B {\n  mass = 1000\n  gears = 6\n}\n";
    (void)writeFile(file, asBytes(cars));
    mcp::Server server({folder.path, true, "1"});
    REQUIRE_FALSE(tool(server, "backup", json::Object{{"path", "cars.txt"}}).second);
    const auto textNow = [&] {
        const ByteBuffer now = readFile(file).value();
        return std::string(reinterpret_cast<const char*>(now.data()), now.size());
    };
    const auto change = [](std::string_view find, std::string_view replace) {
        return json::Value(json::Object{{"find", find}, {"replace", replace}});
    };

    // The same line is in both records: refused, with the lines it is on.
    auto [twice, twiceError] =
        tool(server, "edit_text", json::Object{{"path", "cars.txt"}, {"find", "mass = 1000"}, {"replace", "mass = 1500"}});
    CHECK(twiceError);
    CHECK(twice.find("(lines 2 6)") != std::string::npos);

    // One change that doesn't fit: none is made.
    const json::Value half(json::Array{change("mass = 1000", "mass = 1500"), change("gears = 9", "gears = 7")});
    CHECK(tool(server, "edit_text", json::Object{{"path", "cars.txt"}, {"edits", half}, {"first_line", 5}}).second);
    CHECK(textNow() == cars);

    const json::Value both(json::Array{change("gears = 6", "gears = 7"), change("mass = 1000", "mass = 1500")});
    auto [done, doneError] = tool(
        server, "edit_text", json::Object{{"path", "cars.txt"}, {"edits", both}, {"first_line", 5}, {"last_line", 8}});
    INFO(done);
    CHECK_FALSE(doneError);
    CHECK(done.find("changed 2 place(s):\n  line 6: mass = 1500\n  line 7: gears = 7") != std::string::npos);
    CHECK(textNow() == "car A {\n  mass = 1000\n  gears = 5\n}\ncar B {\n  mass = 1500\n  gears = 7\n}\n");

    // Several lines at once: all of them are shown as they read now.
    auto [block, blockError] = tool(server, "edit_text",
                                    json::Object{{"path", "cars.txt"},
                                                 {"find", "  mass = 1500\n  gears = 7\n}"},
                                                 {"replace", "  mass = 1600\n  gears = 8\n}"}});
    CHECK_FALSE(blockError);
    CHECK(block.ends_with("changed 1 place(s):\n  line 6: mass = 1600\n  line 7: gears = 8\n  line 8: }"));

    // Two changes to the same text, lines beyond the end, and nothing to find.
    const json::Value clash(json::Array{change("car A", "car C"), change("A {", "D {")});
    CHECK(tool(server, "edit_text", json::Object{{"path", "cars.txt"}, {"edits", clash}}).second);
    CHECK(tool(server, "edit_text",
               json::Object{{"path", "cars.txt"}, {"find", "car A"}, {"replace", "x"}, {"first_line", 99}})
              .second);
    CHECK(tool(server, "edit_text", json::Object{{"path", "cars.txt"}}).second);
    CHECK_FALSE(tool(server, "edit_text",
                     json::Object{{"path", "cars.txt"}, {"find", "car "}, {"replace", "bus "}, {"all", true}})
                    .second);
    CHECK(textNow().starts_with("bus A {"));
}

TEST_CASE("MCP server: puts one file back from the backup")
{
    Folder folder;
    mcp::Server server({folder.path, true, "1"});
    const json::Value notes{json::Object{{"path", "data/notes.txt"}}};
    CHECK(tool(server, "restore_file", notes).second); // no backup yet
    CHECK_FALSE(tool(server, "backup", notes).second);
    CHECK(tool(server, "restore_file", notes).first.find("no change") != std::string::npos);
    CHECK_FALSE(tool(server, "edit_text", json::Object{{"path", "notes.txt"}, {"find", "ACR"}, {"replace", "GTS"}}).second);
    CHECK(tool(server, "read_file", notes).first.find("Viper GTS") != std::string::npos);
    CHECK_FALSE(tool(server, "restore_file", notes).second);
    CHECK(tool(server, "read_file", notes).first.find("Viper ACR") != std::string::npos);
}

TEST_CASE("MCP server: lists, exports and replaces the pictures in a file")
{
    Folder folder;
    const auto textOf = [](const fs::path& path) { return std::string(reinterpret_cast<const char*>(path.u8string().c_str())); };
    // A menu pack with two pictures of one name (blue, green, red, alpha per pixel) and a grey one.
    const ByteBuffer solidGrey(4 * 4 * 4, std::byte{0xFF});
    const ByteBuffer pack = test::uiPack({
        {"man_one", 6, 2, 4, 4, ByteBuffer(4 * 4 * 4 + 2 * 2 * 4, std::byte{0xFF})},
        {"other", 7, 1, 4, 4, ByteBuffer(16, std::byte{5})},
        {"man_one", 6, 1, 4, 4, solidGrey},
    });
    (void)writeFile(folder.path / "menu.bpr", pack);
    mcp::Server server({folder.path, true, "1"});
    const auto ask = [&](std::string_view name, json::Object arguments) {
        arguments.emplace_back("path", "menu.bpr");
        return tool(server, name, std::move(arguments));
    };

    CHECK(ask("pictures", {}).first
          == "menu.bpr: 3 picture(s)\n  man_one  4x4 A8R8G8B8, 2 level(s)\n  other  4x4 L8, 1 level(s)\n"
             "  man_one  4x4 A8R8G8B8, 1 level(s)\n");
    CHECK(ask("pictures", {{"filter", "OTH*r"}}).first.starts_with("menu.bpr: 3 picture(s), 1 with 'OTH*r' in the name\n  other"));
    CHECK(tool(server, "pictures", json::Object{{"path", "notes.txt"}}).first == "notes.txt holds no pictures that can be read");
    CHECK(ask("read_file", {}).first.find("Use pictures") != std::string::npos);

    const fs::path out = folder.path / "out";
    CHECK(ask("pictures", {{"out_dir", textOf(out)}}).first.starts_with("wrote 3 picture(s) of menu.bpr\n"));
    CHECK(fs::exists(out / "man_one.png"));
    CHECK(fs::exists(out / "man_one_2.png"));
    CHECK(ask("pictures", {{"out_dir", textOf(out)}, {"filter", "nothing"}}).second);

    // Twice as big, each 2x2 of one colour, one of them see-through. Packs are written anew, so it stays as large as it is.
    Image big{8, 8, {}, "", 1, 1};
    for (std::uint32_t y = 0; y < 8; ++y)
        for (std::uint32_t x = 0; x < 8; ++x)
            for (const std::uint32_t value : {x / 2 * 60, y / 2 * 60, 200u, x < 2 && y < 2 ? 40u : 255u})
                big.rgba.push_back(static_cast<std::uint8_t>(value));
    const fs::path source = folder.path / "new badge.png";
    (void)writeFile(source, image::encodePng(big).value());
    const json::Object badge{{"name", "MAN_one"}, {"source", textOf(source)}};
    REQUIRE_FALSE(ask("backup", {}).second);
    auto [done, doneError] = ask("replace_picture", badge);
    INFO(done);
    CHECK_FALSE(doneError);
    CHECK(done.starts_with("man_one is now new badge.png (8x8 A8R8G8B8, 2 level(s); in 2 places)\nnote: it was 4x4 A8R8G8B8\n"
                           "note: the new picture is see-through in places; the old one was solid everywhere\nwrote menu.bpr"));
    REQUIRE_FALSE(ask("pictures", {{"out_dir", textOf(out)}}).second);
    for (const char* name : {"man_one.png", "man_one_2.png"}) {
        const Image now = image::decodePng(readFile(out / name).value()).value();
        CHECK(now.rgba == big.rgba);
    }
    CHECK(image::decodePng(readFile(out / "other.png").value()).value().rgba[0] == 5); // the rest is as it was

    // What doesn't fit is refused, with what would.
    const auto problem = [&](json::Object arguments) {
        const auto [text, isError] = ask("replace_picture", std::move(arguments));
        return isError ? text : "no error: " + text;
    };
    CHECK(problem({{"name", "one"}, {"source", textOf(source)}})
          == "menu.bpr has no picture called 'one'; there are 3, such as: man_one, man_one");
    CHECK(problem({{"source", textOf(source)}}).find("such as: man_one, other, man_one") != std::string::npos);
    CHECK(problem({{"name", "other"}, {"source", textOf(folder.path / "data" / "notes.txt")}})
          == "a .png or .dds picture is needed (.txt given)");
    big.height = 6;
    (void)writeFile(source, image::encodePng(big).value());
    CHECK(problem(badge)
          == "man_one: a picture of 8x6 can't become a texture: its sides must be multiples of 4 (best 256, 512, 1024, 2048)");

    REQUIRE_FALSE(ask("restore_file", {}).second);
    CHECK(readFile(folder.path / "menu.bpr").value() == pack);

    // A file that is one picture: no name is needed. It keeps its size.
    big.height = 8;
    (void)writeFile(source, image::encodePng(big).value());
    const auto black = image::encodeSurfaces(Image{4, 4, std::vector<std::uint8_t>(64, 0), "", 1, 1}, image::PixelFormat::A8R8G8B8, 2);
    (void)writeFile(folder.path / "one.dds", image::writeDds(black.value()).value());
    mcp::Server again({folder.path, true, "1"}); // the folder is listed at the start
    CHECK(tool(again, "pictures", json::Object{{"path", "one.dds"}}).first
          == "one.dds: 1 picture(s)\n  one  4x4 A8R8G8B8, 2 level(s)\n");
    REQUIRE_FALSE(tool(again, "backup", json::Object{{"path", "one.dds"}}).second);
    CHECK(tool(again, "replace_picture", json::Object{{"path", "one.dds"}, {"source", textOf(source)}})
              .first.starts_with("one is now new badge.png (4x4 A8R8G8B8, 2 level(s))\nnote: shrunk from 8x8\n"));
    CHECK(image::decodeDds(readFile(folder.path / "one.dds").value())->rgba == image::halfSize(big).rgba);
    big.height = 6;
    (void)writeFile(source, image::encodePng(big).value());
    CHECK(tool(again, "replace_picture", json::Object{{"path", "one.dds"}, {"source", textOf(source)}}).first
          == "one: the new picture is 8x6; it has to be 4x4, or 2, 4, 8… times as big both ways");
}

TEST_CASE("MCP server: reads from another folder, but never writes there")
{
    Folder folder;
    const fs::path other = folder.path / "other mod";
    (void)writeFile(other / "readme.txt", asBytes(std::string_view("a car from elsewhere\n")));
    mcp::Server server({folder.path / "data", true, "1"});
    const json::Value where(reinterpret_cast<const char*>(other.u8string().c_str()));

    CHECK(tool(server, "read_file", json::Object{{"path", "readme.txt"}}).second);
    auto [text, readError] = tool(server, "read_file", json::Object{{"path", "readme.txt"}, {"other_folder", where}});
    CHECK_FALSE(readError);
    CHECK(text.find("a car from elsewhere") != std::string::npos);
    CHECK(tool(server, "list_files", json::Object{{"other_folder", where}}).first.starts_with("1 file(s)"));
    CHECK(tool(server, "search_text", json::Object{{"query", "elsewhere"}, {"other_folder", where}})
              .first.starts_with("1 match(es)"));
    auto [about, aboutError] = tool(server, "overview", json::Object{{"other_folder", where}});
    CHECK_FALSE(aboutError);
    CHECK(about.find("Edits: never here") != std::string::npos);
    // A file put there after the folder was opened is found as well.
    (void)writeFile(other / "late.txt", asBytes(std::string_view("just made\n")));
    CHECK_FALSE(tool(server, "read_file", json::Object{{"path", "late.txt"}, {"other_folder", where}}).second);

    // The tools that write don't take the other folder.
    CHECK(tool(server, "edit_text",
               json::Object{{"path", "readme.txt"}, {"find", "car"}, {"replace", "bus"}, {"other_folder", where}})
              .second);
    CHECK(tool(server, "overview", json::Object{{"other_folder", "nowhere/at/all"}}).second);
    const std::string drive = folder.path.root_path().string();
    CHECK(tool(server, "overview", json::Object{{"other_folder", drive}}).second);
}

TEST_CASE("MCP server: the guides say what the files of a game are")
{
    Folder folder;
    mcp::Server without({folder.path, false, "1"});
    CHECK(call(without, 1, "tools/call", json::Object{{"name", "guide"}})["error"].isObject()); // no game, no guides

    (void)writeFile(folder.path / "Blur.exe", asBytes("MZ"));
    (void)writeFile(folder.path / "cache/root.pak", asBytes("no archive"));
    mcp::Server server({folder.path, false, "1"});
    CHECK(tool(server, "overview").first.contains("Guides: files, data, cars"));
    json::Value init;
    init.set("protocolVersion", "2025-06-18");
    CHECK(call(server, 2, "initialize", init)["result"]["instructions"].asString().contains("guide(name=\"files\")"));
    const std::string list = tool(server, "guide").first;
    INFO(list);
    CHECK(list.contains("files of Blur"));
    CHECK(list.contains("\nsounds: "));
    for (const char* name : {"sounds", "Blur/Sounds.md", "blur\\sounds"})
        CHECK(tool(server, "guide", json::Object{{"name", name}}).first.starts_with("# Blur: sounds\n"));
    const auto [others, isWrong] = tool(server, "guide", json::Object{{"name", "no such"}});
    CHECK(isWrong);
    CHECK(others.contains("files, data, cars"));

    // A row of a table comes with the head of the table, and a paragraph as a whole.
    const std::string wheels = tool(server, "guide", json::Object{{"find", "Wheelmodel rim"}}).first;
    INFO(wheels);
    CHECK(wheels.contains("In the guide cars:\n\n| Field | Leads to |\n| `wheelModel` | "));
    CHECK(tool(server, "guide", json::Object{{"find", "xyzzy"}}).second);
    CHECK(tool(server, "guide", json::Object{{"find", " "}}).second);

    // Every guide that one of them names is there.
    for (const std::string& line : {list}) {
        for (const auto part : std::views::split(line, '\n')) {
            const std::string_view entry(part.begin(), part.end());
            const std::size_t colon = entry.find(": ");
            if (colon == std::string_view::npos || entry.contains(". "))
                continue;
            const std::string text = tool(server, "guide", json::Object{{"name", std::string(entry.substr(0, colon))}}).first;
            CHECK(text.starts_with("# "));
            for (std::size_t at = 0; (at = text.find("guide `", at)) != std::string::npos; ++at) {
                const std::string named = text.substr(at + 7, text.find('`', at + 7) - at - 7);
                INFO(named);
                CHECK(list.contains("\n" + named + ": "));
            }
        }
    }
}

TEST_CASE("MCP server: what can't be done isn't spoken of")
{
    Folder folder;
    (void)writeFile(folder.path / "Blur.exe", asBytes("MZ"));
    (void)writeFile(folder.path / "cache/root.pak", asBytes("no archive"));
    for (const bool allowsEdits : {false, true}) {
        mcp::Server server({folder.path, allowsEdits, "1"});
        const json::Value tools = call(server, 3, "tools/list")["result"]["tools"];
        std::string texts = tool(server, "overview").first;
        std::set<std::string> offered;
        for (const json::Value& one : tools.asArray()) {
            offered.insert(one["name"].asString());
            texts += json::write(one);
        }
        CHECK(offered.contains("edit_text") == allowsEdits);
        CHECK(offered.contains("make_addon") == allowsEdits);
        CHECK_FALSE(offered.contains("copy_to_mods")); // Blur has no such folder
        CHECK_FALSE(offered.contains("make_archive")); // and no archive that can be made
        for (const char* name : {"edit_text", "replace_file", "replace_picture", "add_files", "new_in_archive", "copy_to_mods", "restore_file", "make_addon", "pack_addon",
                                 "take_addon_picture", "make_addon_sound", "make_archive"}) {
            INFO(name << ", edits " << allowsEdits);
            CHECK((offered.contains(name) || !texts.contains(name)));
        }
    }
}

TEST_CASE("MCP server: files are taken out as they are, or for other programs")
{
    Folder folder;
    mcp::Server server({folder.path, false, "1"});
    const fs::path out = fs::temp_directory_path() / std::format("26viewer_test_out_{}", std::random_device{}());
    const auto take = [&](json::Object arguments) {
        arguments.emplace_back("out_dir", out.string());
        return tool(server, "extract", std::move(arguments));
    };
    CHECK(take({}).second);                                                                         // nothing would mean everything
    CHECK(take({{"paths", json::Array{"data/notes.txt"}}, {"folder", "data"}}).second); // one of the two
    CHECK_FALSE(fs::exists(out));
    CHECK(take({{"paths", json::Array{"data/notes.txt"}}}).first.starts_with("extracted 1 file(s)"));
    CHECK(fs::exists(out / "data/notes.txt"));
    CHECK(take({{"folder", "data"}, {"filter", ".ini"}, {"flat", true}}).first.starts_with("extracted 1 file(s)"));
    CHECK(fs::exists(out / "more.ini"));
    fs::remove_all(out);

    const char* install = std::getenv("BLUR_DIR");
    if (!install)
        return;
    mcp::Server game({install, false, "1"});
    const std::string bank = tool(game, "read_file", json::Object{{"path", "cache/root.pak/audio/dodge_v10.baf"}}).first;
    INFO(bank);
    CHECK(bank.contains(" 25 sound(s)"));
    CHECK(bank.contains("\nViper_Engine_792 | "));
    const auto [said, isError] = tool(game, "extract", json::Object{{"out_dir", out.string()}, {"paths", json::Array{"cache/root.pak/audio/dodge_v10.baf"}}, {"convert", true}});
    INFO(said);
    CHECK_FALSE(isError);
    CHECK(fs::exists(out / "cache/root.pak/audio/dodge_v10/Viper_Engine_792.wav"));
    fs::remove_all(out);
}

namespace {

/// Adds a box's corners and triangles; returns where its triangles are.
Mesh::Range addBox(Mesh& mesh, std::array<float, 3> low, std::array<float, 3> high)
{
    const auto first = static_cast<std::uint32_t>(mesh.vertexCount());
    for (int corner = 0; corner < 8; ++corner)
        for (std::size_t axis = 0; axis < 3; ++axis)
            mesh.positions.push_back((corner >> axis) & 1 ? high[axis] : low[axis]);
    const auto start = static_cast<std::uint32_t>(mesh.indices.size());
    for (const std::uint32_t i : {0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 1, 5, 4,
                                  2, 6, 3, 3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 3, 7, 5})
        mesh.indices.push_back(first + i);
    return {start, 36};
}

/// Adds a part on a node, with a second detail level of its first few triangles.
Mesh::Part& addPart(Mesh& mesh, int node, std::string shader, Mesh::Range range)
{
    Mesh::Part part;
    part.node = node;
    part.name = mesh.nodes[static_cast<std::size_t>(node)].name;
    part.shader = std::move(shader);
    part.lods = {range, {range.firstIndex, 12}};
    return mesh.parts.emplace_back(std::move(part));
}

/// A left-handed "car": a box-shaped body and a door, with a collision shape
/// around the body and a shadow hull. `size` stretches the body along z.
Mesh smallCar(float size = 1.0f)
{
    Mesh mesh;
    mesh.leftHanded = true;
    mesh.nodes.push_back({"e_body", -1, {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}});
    mesh.nodes.push_back({"e_door_left", 0, {1, 0, 0, 0, 1, 0, 0, 0, 1, -0.9f, 0, 0.5f}});
    mesh.nodes.push_back({"m_Collision", 0, {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}});
    const Mesh::Range body = addBox(mesh, {-1, 0, -2 * size}, {1, 1, 2 * size});
    addPart(mesh, 0, "veh_Paint_a_b_c.fx", body).textures = {{"g_DentTexture", 0}};
    addPart(mesh, 1, "veh_Paint_a_b_c.fx", addBox(mesh, {-1, 0, -0.5f}, {-0.8f, 0.7f, 0.5f}));
    addPart(mesh, 2, "", addBox(mesh, {-1, 0.1f, -2}, {1, 1, 2})).collision = true;
    addPart(mesh, 0, "veh_Shadow.fx", addBox(mesh, {-1, 0, -2}, {1, 1, 2})).shadow = true;
    mesh.textures.push_back({"paintdent", {4, 4, std::vector<std::uint8_t>(64, 200), "DXT1", 1, 1}, {}});
    return mesh;
}

} // namespace

TEST_CASE("Models are described with their size, elements and places")
{
    const std::string text = mcp::describeModel(smallCar(), "cars/small.model");
    INFO(text);
    CHECK(text.starts_with("cars/small.model: 32 vertices, 4 part(s), 1 texture(s)"));
    CHECK(text.find("Size: 2.00 wide, 1.00 high, 4.00 long") != std::string::npos);
    CHECK(text.find("Triangles at each detail level: 24, 8") != std::string::npos);
    CHECK(text.find("  e_body\n    e_door_left (-0.90, 0.00, 0.50)\n") != std::string::npos);
    CHECK(text.find("e_door_left — veh_Paint_a_b_c.fx — 12 — x -1.00..-0.80, y 0.00..0.70, z -0.50..0.50")
          != std::string::npos);
    CHECK(text.find("(shadow hull)") != std::string::npos);
    CHECK(text.find("paintdent 4x4 DXT1") != std::string::npos);
    CHECK(text.find("drawn within") == std::string::npos);
    Mesh small = smallCar();
    small.parts[1].drawnWithin = 20.0f;
    CHECK(mcp::describeModel(small, "a").find("z -0.50..0.50 — drawn within 20 m\n") != std::string::npos);
    // Other games have x to the left; places are given to the right all the same.
    Mesh mirrored = smallCar();
    mirrored.leftHanded = false;
    CHECK(mcp::describeModel(mirrored, "a").find("e_door_left (0.90, 0.00, 0.50)") != std::string::npos);
}

TEST_CASE("Models are exported as .glb with their textures")
{
    Folder folder;
    const auto done = mcp::exportModel(smallCar(), folder.path / "out", "small", false);
    REQUIRE(done);
    INFO(*done);
    CHECK(done->find("24 triangles") != std::string::npos);
    CHECK(readFile(folder.path / "out" / "small.glb").value().size() > 1000);
    CHECK(readFile(folder.path / "out" / "small_textures" / "paintdent.png").value().size() > 50);
    CHECK_FALSE(mcp::exportModel(Mesh{}, folder.path / "out", "empty", false));
}

TEST_CASE("A new model is compared with the one it replaces")
{
    const Mesh original = smallCar();
    const auto compare = [&](const Mesh& made) { return mcp::compareModels({made, 2048}, {original, 1024}); };
    const std::string same = compare(original);
    INFO(same);
    CHECK(same.ends_with("Result: no problems found.\n"));
    CHECK(same.find("Triangles, level 1    8             8\n") != std::string::npos);

    // A longer body: its collision shape and shadow hull no longer reach the ends.
    const std::string longer = compare(smallCar(1.2f));
    INFO(longer);
    CHECK(longer.find("it is 4.80 m long, the original 4.00") != std::string::npos);
    CHECK(longer.find("the collision shape of m_Collision doesn't fit the body as the original's did: back 0.40 m short, "
                      "front 0.40 m short") != std::string::npos);
    CHECK(longer.find("the shadow hull doesn't fit") != std::string::npos);
    CHECK(longer.find("Problems") == std::string::npos);

    // A moving part's shape goes with all that hangs on it (a door and its window), and one with
    // nothing drawn on it (a plate the car doesn't have) only has to stay inside.
    const auto shaped = [](float windowTop, float shapeTop, float plateFront) {
        Mesh car = smallCar();
        car.nodes.push_back({"e_window_left", 1, {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}});
        car.nodes.push_back({"e_plate", 0, {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}});
        addPart(car, 3, "veh_Glass_a_c_h.fx", addBox(car, {-0.9f, 0.7f, -0.4f}, {-0.8f, windowTop, 0.4f}));
        addPart(car, 1, "", addBox(car, {-1, 0, -0.5f}, {-0.8f, shapeTop, 0.5f})).collision = true;
        addPart(car, 4, "", addBox(car, {-0.2f, 0.2f, plateFront - 0.1f}, {0.2f, 0.3f, plateFront})).collision = true;
        return car;
    };
    const Mesh stock = shaped(1.0f, 1.0f, 2.0f);
    const auto compareShapes = [&](const Mesh& made) { return mcp::compareModels({made, 2048}, {stock, 1024}); };
    CHECK(compareShapes(shaped(1.0f, 1.0f, 1.2f)).ends_with("Result: no problems found.\n"));
    CHECK(compareShapes(shaped(0.8f, 0.8f, 2.0f)).ends_with("Result: no problems found.\n"));
    const std::string low = compareShapes(shaped(1.0f, 0.8f, 2.3f));
    INFO(low);
    CHECK(low.find("the collision shape of e_door_left doesn't fit what is drawn there as the original's did: top 0.20 m "
                   "short") != std::string::npos);
    CHECK(low.find("the collision shape of e_plate doesn't fit the body as the original's did: front 0.30 m too far")
          != std::string::npos);

    // The file's own box of each element goes with what is on it, and the points a panel bends at
    // aren't taken for parts.
    const auto boxed = [](float doorHeight, float saidHeight, float point) {
        Mesh car = smallCar();
        car.nodes[0].reach = {-1, 0, -2, 1, 1, 2};
        car.nodes[1].reach = {-0.1f, 0, -1, 0.1f, saidHeight, 0};
        car.nodes.push_back({"m_Door_Bone0X", -1, {1, 0, 0, 0, 1, 0, 0, 0, 1, -1, point, 0}});
        car.parts[1].lods = {doorHeight > 0 ? addBox(car, {-1, 0, -0.5f}, {-0.8f, doorHeight, 0.5f}) : Mesh::Range{}};
        return car;
    };
    const Mesh boxedStock = boxed(0.7f, 0.7f, 0.3f);
    const auto compareBoxes = [&](const Mesh& made) { return mcp::compareModels({made, 2048}, {boxedStock, 1024}); };
    CHECK(compareBoxes(boxedStock).ends_with("Result: no problems found.\n"));
    CHECK(compareBoxes(boxed(0.9f, 0.9f, 0.3f)).ends_with("Result: no problems found.\n"));
    const std::string old = compareBoxes(boxed(0.9f, 0.7f, 0.5f));
    INFO(old);
    CHECK(old.find("1 of them don't fit what is there now: e_door_left 0.20 m.") != std::string::npos);
    CHECK(old.find("1 element(s) with nothing on them sit somewhere else: m_Door_Bone0X.") != std::string::npos);
    CHECK(old.find("Values in the game's data") == std::string::npos);
    CHECK(compareBoxes(boxed(0, 0.7f, 0.3f)).find("e_door_left (nothing is on it any more)") != std::string::npos);
    CHECK(compareBoxes(boxed(0, 0.1f, 0.3f)).find("of them don't fit") == std::string::npos);

    // Something new on the door that is drawn from nearby only, while the door itself always is.
    const auto trimmed = [](std::optional<float> within, float bottom) {
        Mesh car = smallCar();
        addPart(car, 1, "veh_default_a_b_c_h.fx", addBox(car, {-1, bottom, -0.4f}, {-0.9f, 0.2f, 0.4f}))
            .drawnWithin = within;
        return car;
    };
    const Mesh plain = trimmed(std::nullopt, 0.1f), handle = trimmed(10.0f, 0.1f);
    const auto distances = [](const Mesh& made, const Mesh& from) {
        return mcp::compareModels({made, 2048}, {from, 1024});
    };
    CHECK(distances(handle, handle).ends_with("Result: no problems found.\n")); // (the original's own)
    CHECK(distances(plain, handle).ends_with("Result: no problems found.\n"));
    const std::string vanishing = distances(trimmed(10.0f, 0.0f), handle);
    INFO(vanishing);
    CHECK(vanishing.find("1 new or changed part(s) are drawn only when the camera is near") != std::string::npos);
    CHECK(vanishing.find("e_door_left (x -1.00..-0.90, y 0.00..0.20, z -0.40..0.40) within 10 m")
          != std::string::npos);

    // Buffers with nothing in them: nothing looks wrong, yet the game can't load the file.
    Mesh hollow = smallCar();
    hollow.emptyBuffers = 3;
    const std::string refused = compare(hollow);
    INFO(refused);
    CHECK(refused.find("Problems") != std::string::npos);
    CHECK(refused.find("3 vertex or index buffer(s) in it have nothing in them") != std::string::npos);
    CHECK(refused.ends_with("Result: 1 problem(s).\n"));

    Mesh broken = smallCar(3.0f);
    broken.nodes[1].name = "door";
    broken.parts[0].shader = "veh_Neon.fx";
    broken.parts[2].collision = false; // …and drawn now
    broken.parts[3].lods.clear();
    broken.textures[0].image.width = 5;
    broken.positions[4] = std::numeric_limits<float>::quiet_NaN();
    const std::string bad = compare(broken);
    INFO(bad);
    for (const char* expected :
         {"elements that are gone: e_door_left", "elements the original doesn't have: door",
          "nothing is drawn on these any more: e_door_left", "effects the original doesn't use: veh_Neon.fx",
          "aren't powers of two (256, 512, 1024…): paintdent (5x4)", "the scale is wrong",
          "elements without the collision shape they had: m_Collision", "the shadow hull is gone",
          "aren't numbers"}) {
        INFO(expected);
        CHECK(bad.find(expected) != std::string::npos);
    }
    CHECK(bad.find("no problems") == std::string::npos);
}

TEST_CASE("MCP server: a car's skins in one file are read as a whole, and file by file")
{
    Folder folder;
    const ByteBuffer picture = image::encodePng(Image{1, 1, {9, 8, 7, 255}, "", 1, 1}).value();
    const std::string_view about = R"({"car": "Ford_MustangGTR_Stock", "pictures": {"paint": {"on": true}}})";
    const ByteSpan bytes = asBytes(about);
    REQUIRE(writeFile(folder.path / "Night.blurskin",
                      test::zipFile({{"skins.json", {bytes.begin(), bytes.end()}}, {"pictures/paint.png", picture}})));
    mcp::Server server({folder.path, false, "1.2.3"});
    const auto [list, failed] = tool(server, "list_files");
    CHECK_FALSE(failed);
    CHECK(list.contains("Night.blurskin  ("));
    CHECK(list.contains("Night.blurskin/pictures/paint.png  ("));

    json::Value path;
    path.set("path", "night.blurskin");
    const std::string whole = tool(server, "read_file", path).first;
    CHECK(whole.contains("Name: Ford Mustang GTR"));
    CHECK(whole.contains("Use pictures"));
    CHECK(tool(server, "pictures", path).first.contains("paint  1x1"));
    CHECK(tool(server, "structure", path).first.contains("car: Ford_MustangGTR_Stock"));
    path.set("path", "Night.blurskin/skins.json");
    CHECK(tool(server, "read_file", path).first.contains("Ford_MustangGTR_Stock"));
}

TEST_CASE("MCP server: add-ons, for games that have them")
{
    Folder folder;
    mcp::Server plain({folder.path, true, "1.0"});
    for (const json::Value& t : call(plain, 1, "tools/list")["result"]["tools"].asArray())
        CHECK_FALSE(t["name"].asString().contains("addon"));

    const char* blur = std::getenv("BLUR_DIR");
    if (!blur)
        SKIP("BLUR_DIR isn't set");
    // Its own add-ons are only looked at, and what is made goes elsewhere.
    mcp::Server reading({blur, false, "1.0"});
    const auto bases = tool(reading, "list_addons", json::Object{{"bases", true}, {"filter", "viper*acr"}});
    CHECK_FALSE(bases.second);
    CHECK(bases.first.contains("Dodge_ViperACR_Stock  |  Dodge Viper ACR  |  Class B"));
    CHECK(tool(reading, "list_addons").first.starts_with("In "));
    CHECK(call(reading, 2, "tools/call", json::Object{{"name", "make_addon"}})["error"]["code"].asNumber() == -32602);

    mcp::Server writing({blur, true, "1.0"});
    const auto made = tool(writing, "make_addon", json::Object{{"from", "Dodge_ViperACR_Stock"}, {"name", "My Car"}, {"out_dir", (folder.path / "new").string()}, {"packed", true}});
    CHECK_FALSE(made.second);
    CHECK(std::filesystem::exists(folder.path / "new/My Car.pak"));
    CHECK(tool(writing, "make_addon", json::Object{{"from", "Dodge_ViperACR_Stock"}, {"out_dir", (folder.path / "new").string()}}).second); // it has no name
    CHECK(tool(writing, "make_addon", json::Object{{"from", "Trabant"}, {"name", "Other"}, {"out_dir", (folder.path / "new").string()}}).second);
    CHECK(tool(writing, "make_addon", json::Object{{"from", "Dodge_ViperACR_Stock"}, {"name", "My Car"}, {"out_dir", "new"}}).second); // not a whole path
}
